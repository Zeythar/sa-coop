// Co-op weapon balance (the host's choice, Welcome::weaponBalance): the players' guns get their own values, the
// enemies' stay as the game has them (docs/weapon-balance-draft.md).
//
// The game has one weapon table (aWeaponInfo, data\weapon.dat: one row per gun and skill level) and reads it through
// CWeaponInfo::GetWeaponInfo (0x743C60, type, skill). Every value that differs between people (damage, accuracy, range,
// magazine, move speed, fire loop) is read with the skill of the ped holding the gun: the game asks that ped first
// (CPed::GetWeaponSkill, 0x5E3B60, also behind the no-argument one at 0x5E6580) and passes its answer straight on. So
// the lookup that follows a player's skill gets the players' copy of the row: our player, and the copies of the other
// players here (their shots at people here). The damage a player's bullet does to another player is decided in the
// shooter's game (Damage.cpp), with the same values there. Lookups with no ped behind them (the gun's model, slot, kind
// of fire) keep the game's row: those fields are the same in both.
//
// The players' rows are copies of the game's own, taken when the setting comes on, with the draft's changes on top:
// whatever weapon.dat the game loaded stays the base. A fire loop is given in frames; the table keeps it in its own unit,
// and the change is scaled by the vanilla frame count.
//
// Classes (features/classes) answer the same question first: with classes on, a player's skill with a gun is its
// class's (hitman for the class's weapons, gangster at most for the rest), whatever the stats say.
#include <windows.h>

#include <algorithm>
#include <cstring>

#include "common/lib/log/Log.h"
#include "entities/player/Players.h"
#include "features/classes/Classes.h"
#include "shared/api/net-session/Session.h"
#include "shared/game/Game.h"
#include "shared/lib/core/Core.h"
#include "shared/lib/memory/Memory.h"

namespace coop {

namespace {
using namespace game;

constexpr int kFirst = 22, kLast = 33;  // pistol .. country rifle
constexpr int kInfoSize = 0x70;
// CWeaponInfo
constexpr int kTargetRange = 0x04, kWeaponRange = 0x08, kClip = 0x20, kDamage = 0x22, kAccuracy = 0x38,
              kMoveSpeed = 0x3C, kLoopEnd = 0x44, kLoopFire = 0x48, kLoop2End = 0x50, kLoop2Fire = 0x54;

// One gun at one skill (0 poor, 1 gangster, 2 hitman); 0 keeps the game's value. loopFrom/loopTo: the fire loop's end
// in frames, vanilla and new (the crouched loop moves by as much).
struct Change {
    int type, skill;
    int clip, damage;
    float accuracy, move, range, lockOn;
    int loopFrom, loopTo;
};

// clang-format off
const Change kChanges[] = {
    // type skill clip dmg   acc   move  range lockOn loop
    {22, 0,  0, 30,  0.80f, 0,    0,    0,    0, 0},   // pistol
    {22, 1,  0, 30,  0,     1.1f, 0,    0,    0, 0},
    {22, 2,  0, 30,  0,     1.2f, 0,    0,    0, 0},
    {23, 0, 12,  0,  1.1f,  1.0f, 0,    0,    0, 0},   // silenced pistol
    {23, 1, 12,  0,  1.4f,  1.1f, 38,   0,    0, 0},
    {23, 2, 12,  0,  1.7f,  1.2f, 40,   0,    0, 0},
    {24, 1,  0, 120, 0.9f,  1.0f, 0,    0,   30, 32},  // Desert Eagle
    {24, 2,  0, 0,   1.0f,  1.1f, 40,   0,   28, 30},
    {25, 0,  0, 14,  1.1f,  0,    45,   0,    0, 0},   // shotgun (damage per pellet)
    {25, 1,  0, 14,  1.3f,  0,    50,   0,    0, 0},
    {25, 2,  0, 14,  1.5f,  0,    55,   0,    0, 0},
    {26, 0,  0, 14,  0.6f,  0,    15,   0,    0, 0},   // sawn-off
    {26, 1,  0, 14,  0.7f,  1.2f, 18,   0,    0, 0},
    {26, 2,  0, 14,  0.8f,  1.4f, 20,   0,    0, 0},
    {27, 0,  0, 11,  1.2f,  0,    35,   0,   18, 20},  // SPAS-12
    {27, 1,  0, 11,  1.4f,  0,    38,   0,   16, 18},
    {27, 2,  0, 11,  1.6f,  0,    0,    0,   16, 18},
    {28, 0,  0, 18,  0.7f,  1.1f, 25,   0,   10, 9},   // Micro Uzi
    {28, 1,  0, 18,  1.0f,  1.2f, 28,   0,   10, 9},
    {28, 2,  0, 18,  1.05f, 1.3f, 30,   0,   10, 9},
    {29, 0,  0, 0,   0.85f, 0,    45,   0,    0, 0},   // MP5
    {29, 1,  0, 0,   1.1f,  0,    50,   0,    0, 0},
    {29, 2,  0, 0,   1.35f, 0,    55,   0,    0, 0},
    {30, 0,  0, 40,  0,     0,    60,   0,   10, 11},  // AK-47
    {30, 1,  0, 40,  0,     0,    60,   0,   10, 11},
    {30, 2,  0, 40,  0,     0,    65,   0,   10, 11},
    {31, 0, 40, 27,  0.50f, 0,    0,    45,   0, 0},   // M4
    {31, 1, 40, 27,  0.70f, 0,    95,   50,   0, 0},
    {31, 2, 40, 27,  0.90f, 0,    100,  55,   0, 0},
    {32, 0,  0, 24,  0.7f,  0,    0,    0,    0, 0},   // Tec-9
    {32, 1,  0, 24,  0.95f, 0,    32,   0,    0, 0},
    {32, 2,  0, 24,  1.05f, 0,    0,    0,    0, 0},
    {33, 1,  0, 100, 0,     0,    0,    0,   17, 14},  // country rifle (one row: no skill levels)
};
// clang-format on

using GetInfoFn = uint8_t*(__cdecl*)(int, int);
using GetSkillFn = int8_t(__fastcall*)(CPed*, void*, int);
GetInfoFn g_origGetInfo = nullptr;
GetSkillFn g_origGetSkill = nullptr;

uint8_t g_rows[kLast - kFirst + 1][3][kInfoSize];
bool g_have[kLast - kFirst + 1][3] = {};
bool g_on = false;
DWORD g_gameThread = 0;

// the skill the game just read and for whom: the next lookup of that gun at that skill is that ped's
struct Asked {
    CPed* ped = nullptr;
    int type = -1, skill = -1;
} g_asked;

bool IsPlayer(CPed* ped) {
    return ped && (ped == (CPed*)FindPlayerPed(0) || Players::Instance().FindByPed(ped));
}

void Build() {
    std::memset(g_have, 0, sizeof(g_have));
    for (const Change& c : kChanges) {
        uint8_t* src = g_origGetInfo(c.type, c.skill);
        if (!mem::IsReadable(src, kInfoSize)) continue;
        uint8_t* row = g_rows[c.type - kFirst][c.skill];
        std::memcpy(row, src, kInfoSize);
        if (c.clip) Field<int16_t>(row, kClip) = (int16_t)c.clip;
        if (c.damage) Field<int16_t>(row, kDamage) = (int16_t)c.damage;
        if (c.accuracy) Field<float>(row, kAccuracy) = c.accuracy;
        if (c.move) Field<float>(row, kMoveSpeed) = c.move;
        if (c.range) Field<float>(row, kWeaponRange) = c.range;
        if (c.lockOn) Field<float>(row, kTargetRange) = c.lockOn;
        // locking on to someone the gun cannot reach (the sawn-off's short range) only wastes the shot
        Field<float>(row, kTargetRange) = std::min(Field<float>(row, kTargetRange), Field<float>(row, kWeaponRange));
        if (c.loopFrom > 0 && c.loopTo > 0) {
            float unit = Field<float>(row, kLoopEnd) / c.loopFrom;  // the table's unit per frame
            float delta = (c.loopTo - c.loopFrom) * unit;
            Field<float>(row, kLoopEnd) += delta;
            Field<float>(row, kLoop2End) += delta;
            Field<float>(row, kLoopFire) = std::min(Field<float>(row, kLoopFire), Field<float>(row, kLoopEnd));
            Field<float>(row, kLoop2Fire) = std::min(Field<float>(row, kLoop2Fire), Field<float>(row, kLoop2End));
        }
        g_have[c.type - kFirst][c.skill] = true;
    }
}

// our player's gun as the class rules make it, logged as it changes: the real skill, the one the game is given and
// whether that row lets the player walk aiming (flags 0x18: 0x10 MOVEAIM). A Wheelman could not walk aiming the MP5
// (18.12) with every rule in place here; the next log says which link broke.
void LogOurSkill(int type, int real, int given) {
    static int last = -1;
    int key = type * 16 + real * 4 + given;
    if (key == last || GetCurrentThreadId() != g_gameThread) return;
    last = key;
    uint8_t* row = g_origGetInfo(type, given);
    uint32_t flags = mem::IsReadable(row, kInfoSize) ? Field<uint32_t>(row, 0x18) : 0;
    LOGI("Weapons: our gun %d, skill %d in the stats, %d given (class %d, classes %s), aim and walk %s", type, real, given,
         (int)Net().ClassOf(Net().MyId()), Net().Classes() ? "on" : "off", flags & 0x10 ? "yes" : "no");
}

int8_t __fastcall HookGetSkill(CPed* ped, void* edx, int type) {
    int8_t real = g_origGetSkill(ped, edx, type);
    int8_t skill = (int8_t)classes::SkillFor(ped, (int16_t)type, real);
    if (ped == (CPed*)FindPlayerPed(0) && (int16_t)type >= kFirst && (int16_t)type <= kLast && real >= 0 && real <= 2)
        LogOurSkill((int16_t)type, real, skill);
    if (g_on) g_asked = {ped, (int16_t)type, skill};
    return skill;
}

uint8_t* __cdecl HookGetInfo(int type, int skillArg) {
    uint8_t* info = g_origGetInfo(type, skillArg);
    if (!g_on || g_asked.type < 0) return info;
    Asked asked = g_asked;
    g_asked = {};
    int t = (int16_t)type, skill = (int8_t)skillArg;
    if (t != asked.type || skill != asked.skill || t < kFirst || t > kLast || skill < 0 || skill > 2) return info;
    if (!g_have[t - kFirst][skill] || GetCurrentThreadId() != g_gameThread || !IsPlayer(asked.ped)) return info;
    return g_rows[t - kFirst][skill];
}

class Weapons : public Module {
public:
    const char* Name() const override { return "Weapons"; }
    void OnInstallHooks() override {
        mem::HookFn(0x743C60, &HookGetInfo, &g_origGetInfo, "CWeaponInfo::GetWeaponInfo");
        mem::HookFn(0x5E3B60, &HookGetSkill, &g_origGetSkill, "CPed::GetWeaponSkill");
    }
    void OnPreProcess() override {
        g_gameThread = GetCurrentThreadId();
        bool on = Net().Online() && Net().WeaponBalance() && g_origGetInfo && g_origGetSkill;
        if (on && !g_on) {
            g_gameThread = GetCurrentThreadId();
            Build();
            LOGI("Weapons: co-op balance on for the players' guns");
        }
        g_on = on;
        g_asked = {};
    }
    void OnSessionEnd() override { g_on = false, g_asked = {}; }

    static Weapons& Instance() {
        static Weapons m;
        return m;
    }
};

struct Reg {
    Reg() { core::RegisterModule(&Weapons::Instance()); }
} g_reg;
}  // namespace

}  // namespace coop
