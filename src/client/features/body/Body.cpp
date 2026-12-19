// Body builds (Body.h). Our own stats are read once a frame before the game's processing: while another player's copy
// is processed this game's stats block holds that player's (Players.cpp), and a hit taken then must not count its fat.
// A teammate's are in the stats block its game sends (RemotePlayer::stats).
#include "features/body/Body.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "common/lib/log/Log.h"
#include "common/lib/util/Util.h"
#include "entities/player/Players.h"
#include "shared/api/net-session/Session.h"
#include "shared/config/Config.h"
#include "shared/game/Game.h"
#include "shared/lib/core/Core.h"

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

// The speeds the numbers are to be set by (the test session): each sprint's and run's top speed on the ground, with the
// model and the body's stats. One line a burst, when it ends.
struct Burst {
    int state = 0;
    float top = 0.0f;
    uint64_t sinceMs = 0;
    int taps = 0;
} g_burst;

void LogSpeed(CPlayerPed* me, uint64_t now) {
    int state = me->InVehicle() ? 0 : me->MoveState();  // 6 run, 7 sprint
    bool counted = state == 6 || state == 7;
    CPad* pad = GetPad(0);
    bool pressed = pad->NewState.ButtonCross > 0 && pad->OldState.ButtonCross == 0;  // the sprint key going down
    if (counted && state == g_burst.state) {
        CVector v = me->MoveSpeed();
        g_burst.top = std::max(g_burst.top, std::sqrt(v.x * v.x + v.y * v.y) * 50.0f);
        g_burst.taps += pressed;
        return;
    }
    if ((g_burst.state == 6 || g_burst.state == 7) && now - g_burst.sinceMs > 1500)
        LOGI("Body: %s %.1f s, top %.2f m/s, %d sprint taps (%s), model %d, fat %.0f, stamina %.0f, muscle %.0f",
             g_burst.state == 7 ? "sprint" : "run", (now - g_burst.sinceMs) / 1000.0f, g_burst.top, g_burst.taps,
             g_burst.taps > 2 ? "tapped" : "held", me->ModelIndex(), g_own[0], g_own[1], g_own[2]);
    g_burst = {state, 0.0f, now, pressed ? 1 : 0};
}

// A ped moves by its animations, so a slower animation is a slower ped. The game may set an animation's speed again
// (the sprint's, by the taps) or leave it: what is there and not ours is the game's, and ours is that times the factor.
struct Slowed {
    void* ped = nullptr;
    float written[2] = {-1.0f, -1.0f};  // run, sprint: the speed we last set
    float grade = 0.0f;                  // the fat grade it was set by
    uint32_t frame = 0;                  // the last frame it was seen: one not seen since (gone, or in CJ) is let go
};
Slowed g_slowed[8];
uint32_t g_frame = 0;

void SlowAnims(CPed* ped, float fat) {
    float grade = Grade(fat);
    Slowed* slot = nullptr;
    for (Slowed& s : g_slowed)
        if (s.ped == ped) slot = &s;
    if (!slot) {
        if (grade <= 0.0f) return;
        for (Slowed& s : g_slowed)
            if (!s.ped && !slot) slot = &s;
        if (!slot) return;
        *slot = {ped};
    }
    const uint32_t ids[2] = {kAnimRun, kAnimSprint};
    const float cost[2] = {kFatRun, kFatSprint};
    for (int i = 0; i < 2; ++i) {
        void* as = Call<0x4D68B0, void*>(ped->RwObject(), ids[i]);  // RpAnimBlendClumpGetAssociation(clump, id)
        if (!as) {
            slot->written[i] = -1.0f;
            continue;
        }
        float& speed = Field<float>(as, 0x24);  // CAnimBlendAssociation::m_fSpeed
        float base = speed == slot->written[i] && slot->written[i] >= 0.0f ? speed / (1.0f - cost[i] * slot->grade) : speed;
        slot->written[i] = speed = base * (1.0f - cost[i] * grade);
    }
    slot->grade = grade;
    slot->frame = g_frame;
    if (grade <= 0.0f) *slot = {};
}

class Body : public Module {
public:
    const char* Name() const override { return "Body"; }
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
        LogSpeed(me, NowMs());
        if (Net().BodyBuilds()) {
            ++g_frame;
            if (g_notCj && me->RwObject()) SlowAnims(me, g_own[0]);
            for (auto& [id, rp] : Players::Instance().All())
                if (rp.ped && rp.ped->ModelIndex() != 0 && rp.ped->RwObject()) SlowAnims(rp.ped, PeerStat(id, kFat));
            for (Slowed& s : g_slowed)
                if (s.ped && s.frame != g_frame) s = {};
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
