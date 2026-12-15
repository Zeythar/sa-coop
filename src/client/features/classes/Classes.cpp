// The players' classes (Classes.h). The server keeps each player's class by nickname (classes.txt in its data folder)
// and sends them all on joining and every change after (S_CLASS); this game only asks for a change (C_CLASS), outside a
// story mission. Several players may share a class. A player with no class yet has no specialty: every gun at gangster
// at most.
#include "features/classes/Classes.h"

#include <algorithm>

#include "common/api/protocol/Protocol.h"
#include "common/lib/log/Log.h"
#include "common/lib/util/Util.h"
#include "entities/mission/Mission.h"
#include "entities/player/Players.h"
#include "shared/api/net-session/Session.h"
#include "shared/config/Config.h"
#include "shared/game/Game.h"
#include "shared/lib/core/Core.h"
#include "shared/ui/chat/Chat.h"

namespace coop {

namespace {
using namespace game;
using namespace proto;

constexpr int kFirstSkilled = 22, kLastSkilled = 32;  // pistol .. Tec-9: the guns with skill levels
constexpr uint64_t kQuietMs = 3000;                   // the classes told on joining: no chat line each

uint64_t g_joinedMs = 0;

constexpr float kEnforcerTaken = 0.75f;          // 25 % less damage
constexpr float kEnforcerTakenReviving = 0.5f;   // 50 % less while reviving a teammate
constexpr float kEnforcerMelee = 1.5f;           // blows 50 % harder
constexpr float kDocReviveRate = 2.0f;           // revives twice as fast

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
        case CLASS_DOC: return TR("Поднимает напарников вдвое быстрее и с полным здоровьем.", "Revives twice as fast, teammates get up at full health.");
        case CLASS_TRIGGERMAN: return TR("Умение отмечать цели - скоро.", "Target marking: coming later.");
        case CLASS_WHEELMAN: return TR("Крепкая машина за рулём - скоро.", "A tougher car to drive: coming later.");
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

uint8_t Mine() { return Net().Classes() ? Net().ClassOf(Net().MyId()) : (uint8_t)CLASS_NONE; }

float DamageTakenFactor(bool reviving) {
    if (Mine() != CLASS_ENFORCER) return 1.0f;
    return reviving ? kEnforcerTakenReviving : kEnforcerTaken;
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
