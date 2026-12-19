// Body builds (Body.h). Our own stats are read once a frame before the game's processing: while another player's copy
// is processed this game's stats block holds that player's (Players.cpp), and a hit taken then must not count its fat.
// A teammate's are in the stats block its game sends (RemotePlayer::stats).
#include "features/body/Body.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>

#include "common/lib/log/Log.h"
#include "common/lib/util/Util.h"
#include "entities/player/Players.h"
#include "shared/api/net-session/Session.h"
#include "shared/config/Config.h"
#include "shared/game/Game.h"
#include "shared/lib/core/Core.h"
#include "shared/lib/memory/Memory.h"

namespace coop {
namespace {
using namespace game;

constexpr uintptr_t kStatsBlock = 0xB79000, kFloatStats = 0x380;  // CStats::StatTypesFloat, 0xB79380
constexpr int kFat = 21, kStamina = 22, kMuscle = 23;               // STAT_FAT, STAT_STAMINA, STAT_MUSCLE: 0..1000
constexpr float kHeavy = 0.20f, kSkin = 0.15f, kMuscleRevive = 0.25f, kMuscleBlow = 0.15f, kStaminaBleed = 0.5f;
constexpr float kNeverTired = 150.0f;  // CPlayerPedData::m_fTimeCanRun kept at least this: the sprint never ends
// A fat skin slows by half what fat costs CJ (measured, 19.12.2026: -22% running, -29% sprinting; a skin has no fat
// animations of its own and lost nothing): its run and sprint animations go this much slower at the top of fat.
constexpr float kFatRun = 0.11f, kFatSprint = 0.15f;
constexpr uint32_t kAnimRun = 1, kAnimSprint = 2;  // ANIM_ID_RUN, ANIM_ID_SPRINT
// The stamina half swims and climbs faster: its swimming strokes and the climb's pull-up up to this much quicker.
constexpr float kStaminaSwim = 0.20f, kStaminaClimb = 0.25f;
constexpr uint32_t kAnimClimb[] = {130, 131, 132};  // CLIMB_Pull, CLIMB_Stand, CLIMB_Stand_finish
// Heavy: the chance at the top of fat to stay up through a blow or a blast that would knock our player down.
constexpr float kHeavyStand = 0.5f;

float g_own[3] = {};  // fat, stamina, muscle: ours, as read before the frame's processing
bool g_notCj = false;

// 0 under half the stat, growing to 1 at its top
float Grade(float v) { return std::clamp((v / 1000.0f - 0.5f) / 0.5f, 0.0f, 1.0f); }

float PeerStat(uint8_t id, int stat) {
    if (id == Net().MyId()) return g_own[stat - kFat];
    const RemotePlayer* rp = Players::Instance().Get(id);
    size_t at = kFloatStats + (size_t)stat * 4;
    if (!rp || rp->stats.size() < at + 4) return 0.0f;
    float v;
    std::memcpy(&v, rp->stats.data() + at, 4);
    return std::isfinite(v) ? v : 0.0f;
}

bool PeerNotCj(uint8_t id) {
    if (id == Net().MyId()) return g_notCj;
    const RemotePlayer* rp = Players::Instance().Get(id);
    return rp && rp->ped && rp->ped->ModelIndex() != 0;
}

// A ped moves by its animations, so a slower animation is a slower ped. The game may set an animation's speed again
// (the sprint's, by the taps) or leave it: what is there and not ours is the game's, and ours is that times the factor.
// Each scaled animation (CAnimBlendAssociation) is kept by its address while it plays; one not seen in a frame is
// let go without being touched (it may be gone).
struct Scaled {
    void* as = nullptr;
    float written = 0.0f;  // the speed we last set
    float factor = 1.0f;   // what it was set with
    uint32_t frame = 0;
};
Scaled g_scaled[32];
uint32_t g_frame = 0;

void Scale(void* as, float factor) {
    if (!as) return;
    Scaled* e = nullptr;
    for (Scaled& s : g_scaled)
        if (s.as == as) e = &s;
    if (!e) {
        if (factor == 1.0f) return;
        for (Scaled& s : g_scaled)
            if (!s.as && !e) e = &s;
        if (!e) return;
        *e = {as};
    }
    float& speed = Field<float>(as, 0x24);  // CAnimBlendAssociation::m_fSpeed
    float base = speed == e->written ? speed / e->factor : speed;
    e->written = speed = base * factor;
    e->factor = factor, e->frame = g_frame;
}

void* AnimById(CPed* ped, uint32_t id) { return Call<0x4D68B0, void*>(ped->RwObject(), id); }  // RpAnimBlendClumpGetAssociation
void* AnimByName(CPed* ped, const char* name) { return Call<0x4D6870, void*>(ped->RwObject(), name); }

// One player's animations by its build: a fat skin runs and sprints slower, stamina swims and climbs faster.
void ScaleBody(CPed* ped, bool notCj, float fat, float stamina) {
    float slow = notCj ? Grade(fat) : 0.0f, quick = Grade(stamina);
    Scale(AnimById(ped, kAnimRun), 1.0f - kFatRun * slow);
    Scale(AnimById(ped, kAnimSprint), 1.0f - kFatSprint * slow);
    for (const char* name : {"Swim_Breast", "SWIM_crawl", "Swim_Under"}) Scale(AnimByName(ped, name), 1.0f + kStaminaSwim * quick);
    for (uint32_t id : kAnimClimb) Scale(AnimById(ped, id), 1.0f + kStaminaClimb * quick);
}

// Heavy stands some knockdowns: a blow or a blast that would throw our player down (CEventDamage::ComputeDamageAnim
// sets its fall flag, +0x25 bit 2, and a KO_skid/KO_spin by the side it came from) is, at the given chance, only a hit:
// the flag off, so the response plays no CTaskComplexFallAndGetUp, and the KO_ animation the same side's HIT_ one.
// Not in a vehicle (there the flag knocks a rider off) and not on a hit that kills.
using DamageAnimFn = void(__fastcall*)(void*, void*, CPed*, bool);
DamageAnimFn g_origDamageAnim = nullptr;
void __fastcall HookDamageAnim(void* ev, void* edx, CPed* ped, bool flag) {
    g_origDamageAnim(ev, edx, ped, flag);
    if (!Net().Online() || !Net().BodyBuilds() || !ped || ped != (CPed*)FindPlayerPed(0) || ped->InVehicle()) return;
    uint8_t& bits = Field<uint8_t>(ev, 0x25);
    if (!(bits & 2) || Field<uint8_t>(ev, 0x40) || Field<uint8_t>(ev, 0x41)) return;  // CPedDamageResponse: health zero, forced death
    static std::mt19937 rng{std::random_device{}()};
    float chance = kHeavyStand * Grade(g_own[0]);
    if (chance <= 0.0f || std::uniform_real_distribution<float>(0.0f, 1.0f)(rng) >= chance) return;
    bits &= ~2;
    int& anim = Field<int>(ev, 0x2C);
    if (Field<int>(ev, 0x28) == 0 && anim >= 24 && anim <= 27) anim = 32 + (anim - 24);  // KO_skid_front.. -> HIT_front..
    LOGI("Body: Heavy stood a knockdown (weapon %d, chance %.0f%%)", Field<int>(ev, 0x1C), chance * 100.0f);
}

class Body : public Module {
public:
    const char* Name() const override { return "Body"; }
    void OnInstallHooks() override {
        mem::HookFn(0x4B3FC0, &HookDamageAnim, &g_origDamageAnim, "CEventDamage::ComputeDamageAnim");
    }
    void OnPreProcess() override {
        if (!core::IsPlayerReady()) return;
        for (int i = 0; i < 3; ++i) g_own[i] = Ref<float>(kStatsBlock + kFloatStats + (kFat + i) * 4);
        CPlayerPed* me = FindPlayerPed(0);
        g_notCj = me && me->ModelIndex() != 0;
    }
    void OnPostProcess() override {
        if (!Net().Online() || !core::IsPlayerReady()) return;
        CPlayerPed* me = FindPlayerPed(0);
        if (!me) return;
        if (Net().BodyBuilds()) {
            ++g_frame;
            if (me->RwObject()) ScaleBody(me, g_notCj, g_own[0], g_own[1]);
            for (auto& [id, rp] : Players::Instance().All())
                if (rp.ped && rp.ped->RwObject())
                    ScaleBody(rp.ped, rp.ped->ModelIndex() != 0, PeerStat(id, kFat), PeerStat(id, kStamina));
            for (Scaled& e : g_scaled)
                if (e.as && e.frame != g_frame) e = {};
        }
        // a skin but CJ's never tires (the copies elsewhere sprint as long as their owner: SprintKeep.h)
        if (Net().BodyBuilds() && g_notCj && me->PlayerData()) {
            float& energy = Field<float>(me->PlayerData(), 0x18);  // CPlayerPedData::m_fTimeCanRun
            energy = std::max(energy, kNeverTired);
        }
    }
    static Body& Instance() {
        static Body m;
        return m;
    }
};

struct Reg {
    Reg() { core::RegisterModule(&Body::Instance()); }
} g_reg;
}  // namespace

namespace body {

float DamageReduction() {
    if (!Net().BodyBuilds()) return 0.0f;
    return kHeavy * Grade(g_own[0]) + (g_notCj ? kSkin : 0.0f);
}

float ReviveRate(uint8_t reviver) {
    if (!Net().BodyBuilds() || reviver == 0xFF) return 1.0f;
    return 1.0f + kMuscleRevive * Grade(PeerStat(reviver, kMuscle));
}

float MeleeFactor() { return Net().BodyBuilds() ? 1.0f + kMuscleBlow * Grade(g_own[2]) : 1.0f; }

float BleedRate() { return Net().BodyBuilds() ? 1.0f / (1.0f + kStaminaBleed * Grade(g_own[1])) : 1.0f; }

const char* Describe(uint8_t id, char* buf, int size) {
    buf[0] = 0;
    if (!Net().BodyBuilds()) return buf;
    int heavy = (int)std::lround(100 * Grade(PeerStat(id, kFat))), muscle = (int)std::lround(100 * Grade(PeerStat(id, kMuscle))),
        stamina = (int)std::lround(100 * Grade(PeerStat(id, kStamina)));
    std::string text;
    if (heavy) text = Format(TR("Тяжёлый %d%%", "Heavy %d%%"), heavy);
    else if (muscle || stamina) text = Format(TR("Атлет: мышцы %d%%, выносливость %d%%", "Athlete: muscle %d%%, stamina %d%%"), muscle, stamina);
    if (PeerNotCj(id)) text += text.empty() ? TR("Скин", "Skin") : TR(", скин", ", skin");
    std::snprintf(buf, size, "%s", text.c_str());
    return buf;
}

}  // namespace body
}  // namespace coop
