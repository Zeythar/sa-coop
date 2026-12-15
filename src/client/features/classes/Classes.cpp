// The players' classes (Classes.h). The server keeps each player's class by nickname (classes.txt in its data folder)
// and sends them all on joining and every change after (S_CLASS); this game only asks for a change (C_CLASS), outside a
// story mission. Several players may share a class. A player with no class yet has no specialty: every gun at gangster
// at most.
#include "features/classes/Classes.h"

#include <windows.h>

#include <algorithm>
#include <map>

#include "common/api/protocol/Protocol.h"
#include "common/lib/log/Log.h"
#include "common/lib/util/Util.h"
#include "entities/mission/Mission.h"
#include "common/lib/buffer/Buffer.h"
#include "entities/ped/Peds.h"
#include "entities/player/Players.h"
#include "features/hard-mode/HardMode.h"
#include "shared/api/net-session/Session.h"
#include "shared/config/Config.h"
#include "shared/game/Game.h"
#include "shared/game/Script.h"
#include "shared/lib/core/Core.h"
#include "shared/ui/chat/Chat.h"
#include "shared/ui/renderer/Renderer.h"

namespace coop {

namespace {
using namespace game;
using namespace proto;
using game::script::Cmd;

constexpr int kFirstSkilled = 22, kLastSkilled = 32;  // pistol .. Tec-9: the guns with skill levels
constexpr uint64_t kQuietMs = 3000;                   // the classes told on joining: no chat line each

uint64_t g_joinedMs = 0;

constexpr float kEnforcerTaken = 0.75f;          // 25 % less damage
constexpr float kEnforcerTakenReviving = 0.5f;   // 50 % less while reviving a teammate
constexpr float kEnforcerMelee = 1.5f;           // blows 50 % harder
constexpr float kDocReviveRate = 2.0f;           // revives twice as fast
constexpr float kWheelmanKept = 0.4f;            // the car he drives: 40 % of each loss of health given back
constexpr float kHealRange = 4.0f;               // the Street Doc's heal: a teammate this near
constexpr int kHealPoints = 50;
constexpr uint64_t kHealCooldownMs = 60000;
constexpr uint64_t kMarkMs = 10000;              // a Triggerman's mark lasts
constexpr float kMarkedFactor = 1.25f;           // the others' hits on it

uint8_t Mine() { return Net().Classes() ? Net().ClassOf(Net().MyId()) : (uint8_t)CLASS_NONE; }

// ---- Wheelman: the car he drives loses less. Its health is this game's to keep while he drives it (the driver's game
// owns the car), so each frame gives back a share of what it lost, whatever took it (a crash, bullets, a blast, fire).
CVehicle* g_wheelCar = nullptr;
float g_wheelHealth = 0.0f;

void WheelmanUpdate(CPlayerPed* me) {
    CVehicle* car = Mine() == CLASS_WHEELMAN && me && me->InVehicle() && me->Vehicle() && me->Vehicle()->Driver() == (CPed*)me
                        ? me->Vehicle() : nullptr;
    if (!car) return void(g_wheelCar = nullptr);
    float h = car->Health();
    if (car == g_wheelCar && h < g_wheelHealth && h > 0.0f) car->Health() = h = h + (g_wheelHealth - h) * kWheelmanKept;
    g_wheelCar = car, g_wheelHealth = h;
}

// ---- the class ability key (the F9 window's keys; a gamepad's right stick click): edge of a press
// 0: not pressed now, 1: the key, 2: the gamepad (its button also looks behind: no chat line for a heal not given)
bool g_keyWas = false, g_padWas = false;
int AbilityPressed() {
    bool ready = game::IsForeground() && !ui::TheChat().IsOpen() && !game::MenuActive() && core::IsPlayerReady();
    bool key = ready && (GetAsyncKeyState(Cfg().abilityKey) & 0x8000), pad = ready && GetPad(0)->NewState.ShockButtonR;
    int pressed = key && !g_keyWas ? 1 : pad && !g_padWas ? 2 : 0;
    g_keyWas = key, g_padWas = pad;
    return pressed;
}

// ---- Street Doc: heals the nearest standing teammate, once a minute
uint64_t g_healedMs = 0;

void DocHeal(CPlayerPed* me, uint64_t now, bool quiet) {
    if (me->InVehicle() || me->Health() <= 0.0f || hard::LocalDowned()) return;
    if (g_healedMs && now - g_healedMs < kHealCooldownMs) {
        if (!quiet) ui::TheChat().AddSystem(Format(TR("Лечение будет готово через %d с.", "Heal ready in %d s."),
                                       (int)((kHealCooldownMs - (now - g_healedMs) + 999) / 1000)));
        return;
    }
    const RemotePlayer* best = nullptr;
    float bestD = kHealRange;
    for (auto& [id, rp] : Players::Instance().All()) {
        if (!rp.ped || rp.ped->AreaCode() != me->AreaCode() || rp.ped->Health() <= 0.0f || hard::PeerDowned(id)) continue;
        if (float d = (rp.ped->GetPosition() - me->GetPosition()).Length(); d < bestD) best = &rp, bestD = d;
    }
    if (!best) return quiet ? void() : ui::TheChat().AddSystem(TR("Рядом нет напарника, которого можно вылечить.", "No teammate near enough to heal."));
    Writer w(G_CLASS_HEAL);
    w.U8(best->id);
    w.U8((uint8_t)kHealPoints);
    Net().Send(CH_RELIABLE, w);
    g_healedMs = now;
    ui::TheChat().AddSystem(Format(TR("Вы лечите %s (+%d).", "You heal %s (+%d)."), Net().PeerName(best->id).c_str(), kHealPoints));
    LOGI("Classes: healing player %d", best->id);
}

void HandleHeal(uint8_t from, Reader& r) {
    uint8_t to = r.U8(), points = r.U8();
    if (to != Net().MyId() || !Net().Classes() || Net().ClassOf(from) != CLASS_DOC) return;
    CPlayerPed* me = FindPlayerPed(0);
    if (!me || me->Health() <= 0.0f || hard::LocalDowned()) return;
    float full = (float)PlayerInfos()[0].maxHealth;
    me->Health() = std::min(full, me->Health() + points);
    hard::HealthSet();
    ui::TheChat().AddSystem(Format(TR("%s лечит вас (+%d).", "%s heals you (+%d)."), Net().PeerName(from).c_str(), (int)points));
}

// ---- Triggerman: marks the ped under his crosshair (or locked on) for every game, one mark each
// netId: the ped as every game knows it (0: not shared, as when playing alone: peds are only announced to partners);
// handle: this game's own (the Triggerman's game marks by it, the others by netId)
struct Mark {
    uint16_t netId = 0;
    int handle = -1;
    uint64_t untilMs = 0;
    int blip = 0;
};
std::map<uint8_t, Mark> g_marks;  // by Triggerman

bool Active(const Mark& m) { return m.netId || m.handle >= 0; }

CPed* MarkedPed(const Mark& m) {
    int h = m.handle >= 0 ? m.handle : m.netId ? Peds::Instance().HandleOf(m.netId) : -1;
    CPed* p = h >= 0 ? GetPed(h) : nullptr;
    return p && p->Health() > 0.0f ? p : nullptr;
}

void Unmark(Mark& m) {
    if (m.blip) Cmd(0x0164).I(m.blip).Run();  // REMOVE_BLIP
    m = {};
}

void SetMark(uint8_t by, uint16_t netId, int handle = -1) {
    Mark& m = g_marks[by];
    Unmark(m);
    if (!netId && handle < 0) return;
    m.netId = netId, m.handle = handle, m.untilMs = NowMs() + kMarkMs;
    if (int h = handle >= 0 ? handle : Peds::Instance().HandleOf(netId); h >= 0) {
        Cmd(0x0187).I(h).Out(&m.blip).Run();  // ADD_BLIP_FOR_CHAR
        Cmd(0x0165).I(m.blip).I(4).Run();     // CHANGE_BLIP_COLOUR: yellow
        Cmd(0x018B).I(m.blip).I(2).Run();     // CHANGE_BLIP_DISPLAY: the radar only
    }
}

void TriggermanMark(CPlayerPed* me) {
    CEntity* t = me->TargetedObject();
    CPed* p = t && t->IsPed() ? (CPed*)t : Field<CPed*>(me, 0x79C);  // locked on, or under the free aim's crosshair
    if (!p || p->Health() <= 0.0f || p->IsPlayer() || Players::Instance().FindByPed(p) || p->PedType() == 8) {  // 8: Grove
        LOGI("Classes: no ped to mark (%p, locked on %p)", (void*)p, (void*)t);
        return;
    }
    NetPed* np = Peds::Instance().Find(p);
    uint16_t netId = np ? np->netId : 0;
    if (netId) {
        Writer w(G_CLASS_MARK);
        w.U16(netId);
        Net().Send(CH_RELIABLE, w);
    }
    SetMark(Net().MyId(), netId, GetPedRef(p));
    LOGI("Classes: marked ped %04X (handle %d)", netId, GetPedRef(p));
}

void HandleMark(uint8_t from, Reader& r) {
    uint16_t netId = r.U16();
    if (Net().Classes() && Net().ClassOf(from) == CLASS_TRIGGERMAN) SetMark(from, netId);
}

void MarksUpdate(uint64_t now) {
    for (auto& [by, m] : g_marks)
        if (Active(m) && (now > m.untilMs || !MarkedPed(m) || !Net().Classes() || Net().ClassOf(by) != CLASS_TRIGGERMAN)) Unmark(m);
}

// a yellow arrow over each marked ped's head, as the name tags are drawn
void DrawMarks() {
    CPlayerPed* me = FindPlayerPed(0);
    if (!me || core::InterfaceHidden() || cam::WideScreenOn()) return;
    auto& g = ui::Gfx();
    float s = g.Scale();
    for (auto& [by, m] : g_marks) {
        CPed* p = Active(m) ? MarkedPed(m) : nullptr;
        if (!p || p->AreaCode() != me->AreaCode()) continue;
        CVector head = p->GetPosition() + CVector{0, 0, 1.2f};
        float sx, sy, depth;
        if ((head - cam::Source()).Length() > 150.0f || !WorldToScreen(head, sx, sy, depth)) continue;
        sx *= g.Width() / (float)std::max(1, ScreenWidth());
        sy *= g.Height() / (float)std::max(1, ScreenHeight());
        constexpr int kRows = 7;
        float row = 2 * s, half = 1.5f * s;
        for (int i = 0; i < kRows; ++i) {
            float w = (kRows - i) * half;
            g.Rect(sx - w - s, sy - kRows * row + i * row - s, 2 * w + 2 * s, row + 2 * s, 0xC0000000);
        }
        for (int i = 0; i < kRows; ++i) {
            float w = (kRows - i) * half;
            g.Rect(sx - w, sy - kRows * row + i * row, 2 * w, row, 0xFFFFD000);
        }
    }
}

void OnClass(uint8_t id, uint8_t cls, uint8_t was) {
    LOGI("Classes: player %d is now %d (was %d)", id, cls, was);
    if (!Net().Classes() || cls == was || NowMs() - g_joinedMs < kQuietMs) return;
    if (id == Net().MyId())
        ui::TheChat().AddSystem(Format(TR("Ваш класс: %s. %s %s", "Your class: %s. %s %s"), classes::Name(cls), classes::Weapons(cls),
                                       classes::Perk(cls)));
    else
        ui::TheChat().AddSystem(Format(TR("%s теперь %s.", "%s is now %s."), Net().PeerName(id).c_str(), classes::Name(cls)));
}

class Classes : public Module {
public:
    const char* Name() const override { return "Classes"; }
    void OnInstallHooks() override { Net().onClass = OnClass; }
    void OnSessionStart() override {
        g_joinedMs = NowMs();
        Net().SetHandler(G_CLASS_HEAL, &HandleHeal);
        Net().SetHandler(G_CLASS_MARK, &HandleMark);
    }
    void OnSessionEnd() override { ClearMarks(); }
    void OnGameShutdown() override { ClearMarks(), g_wheelCar = nullptr, g_healedMs = 0; }
    void OnPeerLeave(uint8_t id) override {
        if (auto it = g_marks.find(id); it != g_marks.end()) Unmark(it->second);
    }
    void OnPostProcess() override {
        if (!Net().Online() || !core::IsPlayerReady()) return;
        CPlayerPed* me = FindPlayerPed(0);
        uint64_t now = NowMs();
        WheelmanUpdate(me);
        MarksUpdate(now);
        int pressed = AbilityPressed();
        if (!pressed || !me) return;
        if (Mine() == CLASS_DOC) DocHeal(me, now, pressed == 2);
        else if (Mine() == CLASS_TRIGGERMAN) TriggermanMark(me);
    }
    void OnRender() override {
        if (Net().Online()) DrawMarks();
    }
    static void ClearMarks() {
        for (auto& [by, m] : g_marks) Unmark(m);
        g_marks.clear();
    }
    static Classes& Instance() {
        static Classes m;
        return m;
    }
};

struct Reg {
    Reg() { core::RegisterModule(&Classes::Instance()); }
} g_reg;
}  // namespace

namespace classes {
using namespace proto;
using game::script::Cmd;
using game::CPed;

const char* Name(uint8_t cls) {
    switch (cls) {
        case CLASS_ENFORCER: return TR("Вышибала", "Enforcer");
        case CLASS_TRIGGERMAN: return TR("Стрелок", "Triggerman");
        case CLASS_WHEELMAN: return TR("Водила", "Wheelman");
        case CLASS_DOC: return TR("Уличный лекарь", "Street Doc");
        default: return TR("без класса", "no class");
    }
}

const char* Weapons(uint8_t cls) {
    switch (cls) {
        case CLASS_ENFORCER: return TR("Мастер дробовиков и АК-47.", "Hitman with shotguns and the AK-47.");
        case CLASS_TRIGGERMAN:
            return TR("Мастер M4, снайперской и охотничьей винтовок, пистолета с глушителем.",
                      "Hitman with the M4, sniper and country rifles and the silenced pistol.");
        case CLASS_WHEELMAN: return TR("Мастер Micro Uzi, Tec-9 и MP5: по два в руках.", "Hitman with the Micro Uzi, Tec-9 and MP5: dual SMGs.");
        case CLASS_DOC: return TR("Мастер пистолета (по два в руках) и Desert Eagle.", "Hitman with pistols (dual) and the Desert Eagle.");
        default: return TR("Всё оружие не выше уровня бандита.", "Every gun at gangster at most.");
    }
}

const char* Perk(uint8_t cls) {
    switch (cls) {
        case CLASS_ENFORCER:
            return TR("На 25% меньше урона (на 50%, пока поднимает напарника), рукопашная на 50% сильнее.",
                      "Takes 25% less damage (50% less while reviving), hits 50% harder in melee.");
        case CLASS_DOC:
            return TR("Поднимает вдвое быстрее, с полным здоровьем. Клавиша умения: +50 здоровья напарнику (раз в минуту).",
                      "Revives 2x faster, at full health. Ability key: +50 health to a teammate (once a minute).");
        case CLASS_TRIGGERMAN:
            return TR("Прицел + клавиша умения: метка на врага (10 с), остальные бьют его на 25% сильнее.",
                      "Aim + ability key: marks an enemy for 10 s, the others do 25% more to it.");
        case CLASS_WHEELMAN: return TR("Машина, которую он ведёт, получает на 40% меньше урона.", "The car he drives takes 40% less damage.");
        default: return "";
    }
}

uint32_t Colour(uint8_t cls) {
    switch (cls) {
        case CLASS_ENFORCER: return 0xFFE0904A;
        case CLASS_TRIGGERMAN: return 0xFF6FB6FF;
        case CLASS_WHEELMAN: return 0xFFF2D04A;
        case CLASS_DOC: return 0xFF7AD48C;
        default: return 0xFF9AA4B0;
    }
}

bool ClassWeapon(uint8_t cls, int type) {
    switch (cls) {
        case CLASS_ENFORCER: return type == 25 || type == 26 || type == 27 || type == 30;  // shotguns, AK-47
        case CLASS_TRIGGERMAN: return type == 23 || type == 31 || type == 33 || type == 34;  // silenced, M4, rifles
        case CLASS_WHEELMAN: return type == 28 || type == 29 || type == 32;                  // Uzi, MP5, Tec-9
        case CLASS_DOC: return type == 22 || type == 24;                                      // pistol, Desert Eagle
        default: return false;
    }
}

int SkillFor(CPed* ped, int type, int skill) {
    if (!Net().Classes() || !ped || type < kFirstSkilled || type > kLastSkilled || skill < 0 || skill > 2) return skill;
    uint8_t id;
    if (ped == (CPed*)FindPlayerPed(0)) id = Net().MyId();
    else if (RemotePlayer* rp = Players::Instance().FindByPed(ped)) id = rp->id;
    else return skill;  // not a player
    uint8_t cls = Net().ClassOf(id);
    return ClassWeapon(cls, type) ? 2 : std::min(skill, 1);
}

float DamageTakenFactor(bool reviving) {
    if (Mine() != CLASS_ENFORCER) return 1.0f;
    return reviving ? kEnforcerTakenReviving : kEnforcerTaken;
}

float MarkedFactor(CPed* victim) {
    if (!Net().Classes() || !victim || g_marks.empty()) return 1.0f;
    NetPed* np = Peds::Instance().Find(victim);
    if (!np) return 1.0f;
    for (auto& [by, m] : g_marks)
        if (by != Net().MyId() && m.netId == np->netId && NowMs() <= m.untilMs) return kMarkedFactor;
    return 1.0f;
}

float MeleeFactor() { return Mine() == CLASS_ENFORCER ? kEnforcerMelee : 1.0f; }

float ReviveRate(uint8_t reviver) {
    return Net().Classes() && reviver != 0xFF && Net().ClassOf(reviver) == CLASS_DOC ? kDocReviveRate : 1.0f;
}

float ReviveHealth(uint8_t reviver, float usual) {
    return Net().Classes() && reviver != 0xFF && Net().ClassOf(reviver) == CLASS_DOC ? 1.0f : usual;
}

bool CanSwitch() {
    if (!Net().Online()) return false;
    if (Net().IsHost()) {
        void* s = RunningMission();
        return !(s && StoryMission(s));
    }
    return !HostMissionRecent(0);
}

bool Choose(uint8_t cls) {
    if (cls >= CLASS_COUNT || !CanSwitch()) return false;
    if (cls != Net().ClassOf(Net().MyId())) Net().SendClass(cls);
    return true;
}

}  // namespace classes

}  // namespace coop
