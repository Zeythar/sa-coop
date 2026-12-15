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

void OnClass(uint8_t id, uint8_t cls, uint8_t was) {
    LOGI("Classes: player %d is now %d (was %d)", id, cls, was);
    if (!Net().Classes() || cls == was || NowMs() - g_joinedMs < kQuietMs) return;
    if (id == Net().MyId())
        ui::TheChat().AddSystem(Format(TR("Ваш класс: %s. %s", "Your class: %s. %s"), classes::Name(cls), classes::Weapons(cls)));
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
