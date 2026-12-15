// Hard mode, the host's choices (Welcome):
//  * tougher story-mission enemies (enemyHealth, sharpAim). The host's game owns the people of its story mission: it
//    multiplies their health once, as they appear, and raises their weapon accuracy. Their copies in the partners'
//    games shoot for real (Peds.cpp), so the owner marks them (PedSyncState::X_TOUGH) and those copies aim better too.
//    Friends are left alone: the player's group (Sweet, Ryder) and the Grove Street Families.
//    With toughEverywhere, outside story missions as well: every game owns the people it made (Population.cpp) and
//    toughens its own police (with SWAT, FBI and the army: all PED_TYPE_COP) and gang members other than Grove Street's,
//    once, as they appear; its copies in the others' games are marked as above. Extra enemies stay a mission's.
//    So that more health does not make bullet sponges, nor a headshot ignore it, a head hit counts as a hit to the body
//    with more damage: triple with a heavy gun (the Desert Eagle, shotguns, the AK-47 and M4), double with a light one
//    (pistols, SMGs). The sniper and country rifles keep the game's own headshot, a kill (AdjustHit, from both the owner's
//    own hits and the partners'). Enemies who are not tough keep the game's headshots.
//  * extra enemies (extraEnemies, 50 or 100 %): the host's game adds people beside its story mission's attackers. The
//    mission's script never knows them: they cannot hold it back (its "all dead?" counts its own), and they go with
//    the mission's end or a cutscene. Only an enemy that is plainly a gunman is copied: made by the story mission, on
//    foot, attacking a player or a player's friend (TASK_COMPLEX_KILL_PED_ON_FOOT), with no radar blip of its own (a
//    mission's target has one: the arms dealer of "Gray Imports", someone to chase or follow) and no story character's
//    model (290-299). Never a copy of a copy. The copy appears 2-3 m off its original, on the ground, with a clear way
//    to it and nobody within a metre, preferably out of every player's sight. At most kMaxCopies at once.
//  * no healing in story missions (noHealing: 1 health, 2 armour as well): while the host's story mission runs, our
//    player's health (and armour) only goes down. Every gain is taken back at the end of its frame, whatever gave it:
//    a pickup, food, a vending machine, a cheat. The mod's own (a revive, a reload) re-baseline it (hard::HealthSet).
//    Being wasted or busted, or the mission's end, starts it afresh.
//  * stray bullets (strayDamage, with friendly fire): the shooter's game decides its bullets' hits, and in a corridor a
//    teammate who steps in front of a burst aimed at an enemy took it. A hit on a teammate counts in full only when our
//    player meant him: locked on him, or had the crosshair on him since before the trigger was pulled (kAimFirstMs).
//    Otherwise it is a stray bullet and does strayDamage percent (0: none). Blows, blasts, fire and cars count as before.
//  * shared wanted level (sharedWanted): a player's new stars reach everybody. Every game watches the others' wanted
//    levels (OnFootState::wanted) and takes a rise of one past its own (ALTER_WANTED_LEVEL_NO_DROP: a mission's cap
//    stands). Only rises: a player who loses the police keeps clear while a partner is still chased (following the
//    level itself, two players shaking the police off at different moments raised each other again forever). Not for
//    15 s after its player was wasted or busted.
#include "features/hard-mode/HardMode.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>

#include "common/lib/log/Log.h"
#include "common/lib/util/Util.h"
#include "entities/mission/Mission.h"
#include "entities/ped/Peds.h"
#include "entities/player/Players.h"
#include "shared/api/net-session/Session.h"
#include "shared/config/Config.h"
#include "shared/game/Game.h"
#include "shared/game/Script.h"
#include "shared/lib/core/Core.h"
#include "shared/ui/chat/Chat.h"

namespace coop {

namespace {
using namespace game;
using game::script::Cmd;

constexpr int kPieceTorso = 3, kPieceHead = 9;  // ePedPieceTypes
constexpr int kAccuracyBoost = 25;              // sharp aim: CPed::m_nWeaponAccuracy + this, up to 100
constexpr uint64_t kWantedGraceMs = 15000;
constexpr int kMaxCopies = 12;         // extra enemies alive at once
constexpr int kKeepFreePeds = 24;      // the ped pool keeps this much room (traffic, the partners' copies)
constexpr int kSpotTries = 8;          // checks (4 a second) for a free spot before an enemy goes without its copy
constexpr uintptr_t kRadarTraces = 0xBA86F0;  // CRadar::ms_RadarTrace[175], 0x28 bytes
constexpr int kNumTraces = 175, kBlipChar = 2;
constexpr uint64_t kAimFirstMs = 250;  // the crosshair on a teammate this long before the trigger: a shot meant for him

std::set<int> g_tough;              // owner: handles of the enemies made tougher (story mission, police and gangs)
std::set<uint16_t> g_sharpCopies;   // mirror: the copies whose aim was raised here
std::map<uint8_t, uint8_t> g_seenWanted;  // the others' wanted levels as last seen
uint64_t g_wantedGraceUntil = 0;
std::set<int> g_copies;               // handles of the extra enemies we made
std::map<int, int> g_originals;       // original's handle -> checks left (0: decided, copied or not)
float g_copyCredit = 0.0f;            // 0.5 per attacker at +50 %: every other one gets a copy
float g_lastHealth = -1.0f, g_lastArmour = -1.0f;  // no healing: what our player had, -1 for no baseline
uint64_t g_healLogAt = 0;

bool ToughOn() { return Net().EnemyHealth() > 100 || Net().SharpAim(); }

void Sharpen(CPed* p) { p->WeaponAccuracy() = (uint8_t)std::min(100, p->WeaponAccuracy() + kAccuracyBoost); }

bool Friend(CPed* p, CPlayerPed* me) {
    if (p->PedType() == PED_TYPE_GANG2) return true;  // Grove Street: the story's friends
    void* group = Call<0x5F7E80, void*>(p);           // CPedGroups::GetPedsGroup
    return group && me && group == Call<0x5F7E80, void*>(me);
}

// outside missions (toughEverywhere): police of every kind and gang members other than Grove Street's
bool StreetEnemy(CPed* p) {
    int type = p->PedType();
    return type == PED_TYPE_COP || (type >= PED_TYPE_GANG1 && type <= PED_TYPE_GANG10 && type != PED_TYPE_GANG2);
}

// host: the people its story mission made (PED_MISSION), as they appear; every game with toughEverywhere: its own
// police and gangs
void ScanEnemies() {
    void* s = Net().IsHost() && ToughOn() ? RunningMission() : nullptr;
    bool mission = s && StoryMission(s);
    bool street = ToughOn() && Net().ToughEverywhere();
    if (!mission && !street) {
        g_tough.clear();
        return;
    }
    for (auto it = g_tough.begin(); it != g_tough.end();)  // gone from the world (a handle names its slot's generation)
        it = GetPed(*it) ? std::next(it) : g_tough.erase(it);
    CPlayerPed* me = FindPlayerPed(0);
    CPoolHeader* pool = PedPool();
    float mult = Net().EnemyHealth() / 100.0f;
    for (int i = 0; pool && i < pool->size; ++i) {
        auto* p = (CPed*)(pool->objects + (size_t)i * kPedPoolElemSize);
        if (pool->byteMap[i] < 0 || p->IsPlayer() || p->Health() <= 0.0f) continue;
        if (!(mission && p->CreatedBy() == 2 /* PED_MISSION */) && !(street && StreetEnemy(p))) continue;
        if (NetPed* np = Peds::Instance().Find(p); np && np->owner != Net().MyId()) continue;  // another game's copy
        int h = GetPedRef(p);
        if (g_tough.count(h) || Friend(p, me)) continue;
        g_tough.insert(h);
        if (mult > 1.0f) {
            p->Health() *= mult;
            p->MaxHealth() = std::max(p->MaxHealth(), p->Health());
        }
        if (Net().SharpAim()) Sharpen(p);
        if (p->CreatedBy() == 2)
            LOGI("Hard mode: enemy %d (model %d) now has %.0f health, accuracy %d", h, p->ModelIndex(), p->Health(),
                 p->WeaponAccuracy());
        else  // the street's: many, quietly
            LOGD("Hard mode: street enemy %d (model %d, type %d) now has %.0f health, accuracy %d", h, p->ModelIndex(),
                 p->PedType(), p->Health(), p->WeaponAccuracy());
    }
}

// ---------------------------------------------------------------- extra enemies
bool HasCharBlip(int handle) {
    for (int i = 0; i < kNumTraces; ++i) {
        uintptr_t t = kRadarTraces + (uintptr_t)i * 0x28;
        if ((Ref<uint8_t>(t + 0x25) & 2) && ((Ref<uint8_t>(t + 0x26) >> 2) & 0xF) == kBlipChar && Ref<int32_t>(t + 0x04) == handle)
            return true;
    }
    return false;
}

void* KillTask(CPed* p) {
    void* intel = p->Intelligence();
    return intel ? CallMethod<0x681740, void*>((uint8_t*)intel + 4, 1000) : nullptr;  // TASK_COMPLEX_KILL_PED_ON_FOOT
}

// a player (ours, or a partner's ped here) or a friend in our player's group
bool PlayerSide(CPed* target, CPlayerPed* me) {
    if (!target || !IsPedValid(target)) return false;
    if (target == (CPed*)me || Players::Instance().FindByPed(target)) return true;
    void* group = Call<0x5F7E80, void*>(target);
    return group && me && group == Call<0x5F7E80, void*>(me);
}

// why this mission person is no gunman to copy, nullptr if it is one
const char* NotACopyCandidate(CPed* p, CPlayerPed* me, int handle) {
    if (p->InVehicle()) return "in a vehicle";
    int model = p->ModelIndex();
    if (model >= 290 && model <= 299) return "a story character";
    if (HasCharBlip(handle)) return "has a radar blip (a mission target)";
    void* kill = KillTask(p);
    if (!kill || !PlayerSide(Field<CPed*>(kill, 0x10), me)) return nullptr == kill ? "not attacking" : "not attacking a player";
    return nullptr;
}

int FreePedSlots() {
    CPoolHeader* pool = PedPool();
    int free = 0;
    for (int i = 0; pool && i < pool->size; ++i) free += pool->byteMap[i] < 0;
    return free;
}

bool Seen(const CVector& at) {
    CVector to = at + CVector{0, 0, 0.6f};
    auto sees = [&](CPed* p) {
        if (!p) return false;
        CVector eye = p->GetPosition() + CVector{0, 0, 0.6f};
        return (eye - to).Length() < 60.0f && Call<0x56A490, bool>(&eye, &to, true, true, false, true, false, false, false);
    };
    if (sees(FindPlayerPed(0))) return true;
    for (auto& [id, rp] : Players::Instance().All())
        if (rp.ped && IsPedValid(rp.ped) && sees(rp.ped)) return true;
    return false;
}

float NearestPlayer(const CVector& at) {
    float best = 1e9f;
    if (CPlayerPed* me = FindPlayerPed(0)) best = (me->GetPosition() - at).Length();
    for (auto& [id, rp] : Players::Instance().All())
        if (rp.ped && IsPedValid(rp.ped)) best = std::min(best, (rp.ped->GetPosition() - at).Length());
    return best;
}

bool SpotFree(const CVector& from, const CVector& spot) {
    CPoolHeader* pool = PedPool();
    for (int i = 0; pool && i < pool->size; ++i) {
        auto* q = (CPed*)(pool->objects + (size_t)i * kPedPoolElemSize);
        if (pool->byteMap[i] >= 0 && (q->GetPosition() - spot).Length() < 1.2f) return false;
    }
    // a clear way from the original, and a little room past the spot (no wall, car or object in the way)
    CVector a = from + CVector{0, 0, 0.5f}, dir = spot - from;
    dir.z = 0;
    float len = dir.Length();
    if (len < 0.1f) return false;
    CVector b = spot + dir * (0.7f / len) + CVector{0, 0, 0.5f};
    return Call<0x56A490, bool>(&a, &b, true, true, false, true, false, false, false);
}

// a place 2-3 m from the original: hidden from every player if there is one, seen only farther than 30 m
bool FindSpot(CPed* orig, CVector& out) {
    CVector o = orig->GetPosition();
    if (NearestPlayer(o) < 6.0f) return false;
    bool haveSeen = false;
    CVector seen{};
    float start = (float)(NowMs() % 628) / 100.0f;
    for (int k = 0; k < 8; ++k) {
        float a = start + k * 0.785f, r = k % 2 ? 2.2f : 3.0f;
        CVector c = o + CVector{std::cos(a) * r, std::sin(a) * r, 0.0f};
        bool found = false;
        float ground = Call<0x5696C0, float>(c.x, c.y, o.z + 1.5f, &found, (CEntity**)nullptr);  // CWorld::FindGroundZFor3DCoord
        if (!found || std::fabs(ground + 1.0f - o.z) > 1.2f) continue;  // a ped stands 1 m above the ground
        c.z = ground + 1.0f;
        if (NearestPlayer(c) < 6.0f || !SpotFree(o, c)) continue;
        if (!Seen(c)) {
            out = c;
            return true;
        }
        if (!haveSeen && NearestPlayer(c) > 30.0f) haveSeen = true, seen = c;
    }
    if (haveSeen) out = seen;
    return haveSeen;
}

bool SpawnCopy(CPed* orig, int origHandle, const CVector& at) {
    int handle = -1;
    Cmd(0x009A).I(orig->PedType()).I((int)orig->ModelIndex()).F(at.x).F(at.y).F(at.z - 1.0f).Out(&handle).Run();  // CREATE_CHAR
    CPed* c = handle >= 0 ? GetPed(handle) : nullptr;
    if (!c) return false;
    g_copies.insert(handle);
    g_tough.insert(handle);  // already as tough as its original: not raised again by ScanEnemies
    if (orig->AreaCode()) Cmd(0x0860).I(handle).I((int)orig->AreaCode()).Run();  // SET_CHAR_AREA_VISIBLE
    c->MaxHealth() = orig->MaxHealth();
    c->Health() = std::max(orig->MaxHealth(), 100.0f);
    c->Armour() = orig->Armour();
    c->WeaponAccuracy() = orig->WeaponAccuracy();
    int weapon = orig->ActiveWeapon().type;
    if (weapon > 0) {
        Cmd(0x01B2).I(handle).I(weapon).I(9999).Run();  // GIVE_WEAPON_TO_CHAR
        Cmd(0x01B9).I(handle).I(weapon).Run();          // SET_CURRENT_CHAR_WEAPON
    }
    CPed* target = KillTask(orig) ? Field<CPed*>(KillTask(orig), 0x10) : nullptr;
    if (target && IsPedValid(target)) Cmd(0x05E2).I(handle).I(GetPedRef(target)).Run();  // TASK_KILL_CHAR_ON_FOOT
    LOGI("Extra enemies: copied %d (model %d, type %d, weapon %d) as %d at %.1f %.1f %.1f, %.0f health", origHandle,
         (int)orig->ModelIndex(), orig->PedType(), weapon, handle, at.x, at.y, at.z, c->Health());
    return true;
}

void RemoveCopies(const char* why) {
    if (g_copies.empty()) return;
    int n = 0;
    for (int h : g_copies)
        if (CPed* c = GetPed(h)) {
            Cmd(0x009B).I(h).Run(), ++n;  // DELETE_CHAR
            (void)c;
        }
    LOGI("Extra enemies: %d removed (%s)", n, why);
    for (int h : g_copies) g_tough.erase(h);
    g_copies.clear();
}

// copies keep at it: one whose fight ended (its target wasted and back) goes for the nearest player; dead ones are the
// game's to clear away
void TendCopies(CPlayerPed* me) {
    for (auto it = g_copies.begin(); it != g_copies.end();) {
        CPed* c = GetPed(*it);
        if (!c || c->Health() <= 0.0f) {
            if (c) Cmd(0x01C2).I(*it).Run();  // MARK_CHAR_AS_NO_LONGER_NEEDED
            g_tough.erase(*it);
            it = g_copies.erase(it);
            continue;
        }
        if (!KillTask(c) && !c->InVehicle()) {
            CPed* best = nullptr;
            float d = 50.0f;
            auto consider = [&](CPed* p) {
                if (p && IsPedValid(p) && p->Health() > 0.0f && (p->GetPosition() - c->GetPosition()).Length() < d)
                    best = p, d = (p->GetPosition() - c->GetPosition()).Length();
            };
            if (!hard::LocalDowned()) consider(me);  // a downed player is no target (Missions: SpareDowned)
            for (auto& [id, rp] : Players::Instance().All())
                if (!(rp.state.flags2 & OnFootState::F2_DOWNED)) consider(rp.ped);
            if (best) Cmd(0x05E2).I(*it).I(GetPedRef(best)).Run();  // TASK_KILL_CHAR_ON_FOOT
        }
        ++it;
    }
}

void ExtraEnemiesUpdate() {
    void* s = Net().IsHost() && Net().ExtraEnemies() > 0 ? RunningMission() : nullptr;
    if (!s || !StoryMission(s)) {
        RemoveCopies("the mission is over");
        g_originals.clear();
        g_copyCredit = 0.0f;
        return;
    }
    if (HostCutsceneHere()) {
        RemoveCopies("a cutscene");
        return;
    }
    CPlayerPed* me = FindPlayerPed(0);
    TendCopies(me);
    CPoolHeader* pool = PedPool();
    for (int i = 0; pool && i < pool->size; ++i) {
        auto* p = (CPed*)(pool->objects + (size_t)i * kPedPoolElemSize);
        if (pool->byteMap[i] < 0 || p->IsPlayer() || p->CreatedBy() != 2 /* PED_MISSION */ || p->Health() <= 0.0f) continue;
        int h = GetPedRef(p);
        if (g_copies.count(h)) continue;
        auto known = g_originals.find(h);
        if (known != g_originals.end() && known->second == 0) continue;  // decided
        if (NetPed* np = Peds::Instance().Find(p); np && np->owner != Net().MyId()) continue;  // another game's copy
        if (Friend(p, me)) continue;
        if (const char* why = NotACopyCandidate(p, me, h)) {
            // only the lasting reasons settle it: someone not attacking yet may still start
            if (strcmp(why, "not attacking") && strcmp(why, "not attacking a player") && strcmp(why, "in a vehicle")) {
                g_originals[h] = 0;
                LOGI("Extra enemies: %d (model %d) is not copied: %s", h, (int)p->ModelIndex(), why);
            }
            continue;
        }
        if (known == g_originals.end()) {
            g_copyCredit += Net().ExtraEnemies() / 100.0f;
            known = g_originals.emplace(h, kSpotTries).first;
            if (g_copyCredit < 0.999f) {  // +50 %: this one goes without, the next one gets its copy
                known->second = 0;
                LOGD("Extra enemies: %d is not copied (every other one at +%d%%)", h, Net().ExtraEnemies());
                continue;
            }
        }
        if ((int)g_copies.size() >= kMaxCopies || FreePedSlots() < kKeepFreePeds) continue;  // later, if still on
        CVector spot;
        if (FindSpot(p, spot) && SpawnCopy(p, h, spot)) {
            g_copyCredit -= 1.0f;
            known->second = 0;
        } else if (--known->second == 0) {
            g_copyCredit -= 1.0f;  // its turn is spent
            LOGI("Extra enemies: no free spot beside %d, it goes without a copy", h);
        }
    }
}

// ---------------------------------------------------------------- no healing
bool InStoryMission() {
    if (!Net().IsHost()) return HostMissionRecent(0);
    void* s = RunningMission();
    return s && StoryMission(s);
}

void HealingGuard() {
    int mode = Net().NoHealing();
    CPlayerPed* me = mode && core::IsPlayerReady() ? FindPlayerPed(0) : nullptr;
    if (!me || !InStoryMission() || PlayerInfos()[0].playerState != 0 || me->Health() <= 0.0f) {
        g_lastHealth = g_lastArmour = -1.0f;
        return;
    }
    bool blocked = false;
    float gotHealth = me->Health() - g_lastHealth, gotArmour = me->Armour() - g_lastArmour;
    if (g_lastHealth >= 0.0f && gotHealth > 0.01f) me->Health() = g_lastHealth, blocked = true;
    if (mode >= 2 && g_lastArmour >= 0.0f && gotArmour > 0.01f) me->Armour() = g_lastArmour, blocked = true;
    g_lastHealth = me->Health();
    g_lastArmour = me->Armour();
    if (blocked && NowMs() - g_healLogAt > 1000) {
        g_healLogAt = NowMs();
        LOGI("No healing: took back %.0f health, %.0f armour (now %.0f / %.0f)", std::max(gotHealth, 0.0f),
             mode >= 2 ? std::max(gotArmour, 0.0f) : 0.0f, me->Health(), me->Armour());
    }
}

uint8_t OurWanted(CPlayerPed* me) {
    void* wanted = me->PlayerData() ? me->Wanted() : nullptr;
    return wanted ? (uint8_t)std::clamp(Field<int32_t>(wanted, 0x2C), 0, 6) : 0;  // CWanted::m_nWantedLevel
}

void SharedWantedUpdate() {
    CPlayerPed* me = core::IsPlayerReady() ? FindPlayerPed(0) : nullptr;
    if (!Net().SharedWanted() || !me) {
        g_seenWanted.clear();
        return;
    }
    uint64_t now = NowMs();
    if (PlayerInfos()[0].playerState != 0 || me->Health() <= 0.0f) g_wantedGraceUntil = now + kWantedGraceMs;  // wasted, busted
    uint8_t mine = OurWanted(me);
    for (auto& [id, rp] : Players::Instance().All()) {
        if (!rp.hasState) continue;
        uint8_t level = rp.state.flags & OnFootState::F_DEAD ? 0 : rp.state.wanted;
        auto it = g_seenWanted.find(id);
        uint8_t before = it == g_seenWanted.end() ? 0 : it->second;
        g_seenWanted[id] = level;
        if (level <= before || level <= mine || now < g_wantedGraceUntil) continue;
        Cmd(0x010E).I(0).I(level).Run();  // ALTER_WANTED_LEVEL_NO_DROP
        uint8_t got = OurWanted(me);
        if (got > mine)
            ui::TheChat().AddSystem(Format(TR("Полиция ищет %s, и вас тоже: звёзд розыска %d.",
                                              "The police are after %s, and after you too: %d stars."),
                                           Net().PeerName(id).c_str(), got));
        LOGI("Shared wanted: player %d has %d stars, ours %d -> %d", id, level, mine, got);
        mine = got;
    }
}

// Stray bullets: who our crosshair is on (locked on, m_pTargetedObject, or under the free aim's crosshair,
// m_p3rdPersonMouseTarget, as IS_PLAYER_TARGETTING_CHAR asks) and since when, and when the trigger was last pulled.
// Kept every frame after the game's; a shot of this frame is judged with the frame's own state (AimNow).
CPed* g_aimPed = nullptr;
uint64_t g_aimSince = 0;
bool g_fireHeld = false;
uint64_t g_fireStart = 0;

CPed* AimedPed(CPlayerPed* me) {
    CEntity* t = me->TargetedObject();
    return t && t->IsPed() ? (CPed*)t : Field<CPed*>(me, 0x79C);
}
void AimTrack() {
    CPlayerPed* me = FindPlayerPed(0);
    CPed* ped = me ? AimedPed(me) : nullptr;
    uint64_t now = NowMs();
    if (ped != g_aimPed) g_aimPed = ped, g_aimSince = now;
    bool fire = me && GetPad(0)->NewState.ButtonCircle != 0;
    if (fire && !g_fireHeld) g_fireStart = now;
    g_fireHeld = fire;
}

class HardMode : public Module {
public:
    const char* Name() const override { return "HardMode"; }

    void OnPostProcess() override {
        if (Net().Online()) HealingGuard(), AimTrack();  // every frame: a gain never shows
        static uint64_t at = 0;
        if (!Net().Online() || !core::IsPlayerReady() || NowMs() - at < 250) return;
        at = NowMs();
        ScanEnemies();
        ExtraEnemiesUpdate();
        SharedWantedUpdate();
    }
    void OnSessionEnd() override {
        if (core::IsPlayerReady()) RemoveCopies("the session ended");
        g_copies.clear();
        g_originals.clear();
        g_copyCredit = 0.0f;
        g_tough.clear();
        g_sharpCopies.clear();
        g_seenWanted.clear();
    }
    void OnGameShutdown() override {
        g_copies.clear();  // the world goes with them
        OnSessionEnd();
    }

    static HardMode& Instance() {
        static HardMode m;
        return m;
    }
};

struct Reg {
    Reg() { core::RegisterModule(&HardMode::Instance()); }
} g_reg;
}  // namespace

namespace hard {

bool Tough(CPed* ped) { return ped && !g_tough.empty() && g_tough.count(GetPedRef(ped)); }

void AdjustHit(CPed* victim, int weapon, int& damage, int& piece) {
    if (piece != kPieceHead || Net().EnemyHealth() <= 100 || !Tough(victim)) return;
    switch (weapon) {
        case 22:  // pistol
        case 23:  // silenced pistol
        case 28:  // Uzi
        case 29:  // MP5
        case 32:  // TEC-9
            piece = kPieceTorso;
            damage *= 2;
            LOGD("Hard mode: a light gun's headshot (weapon %d) on enemy %d: %d damage, no kill", weapon, GetPedRef(victim),
                 damage);
            break;
        case 24:  // Desert Eagle
        case 25:  // shotgun (each pellet)
        case 26:  // sawn-off
        case 27:  // SPAS-12
        case 30:  // AK-47
        case 31:  // M4
            piece = kPieceTorso;
            damage *= 3;
            LOGD("Hard mode: a heavy gun's headshot (weapon %d) on enemy %d: %d damage, no kill", weapon, GetPedRef(victim),
                 damage);
            break;
        default:  // the sniper and country rifles: the game's own headshot, a kill
            break;
    }
}

void HealthSet() { g_lastHealth = g_lastArmour = -1.0f; }

float FriendlyShare(CPed* victim, int weapon) {
    int pct = Net().StrayDamage();
    CPlayerPed* me = FindPlayerPed(0);
    if (pct >= 100 || weapon <= 15 /* the last melee weapon */ || !me || !victim) return 1.0f;
    if (me->TargetedObject() == (CEntity*)victim) return 1.0f;  // locked on him
    // this frame's crosshair and trigger: the shot is fired in CGame::Process, before AimTrack sees them
    uint64_t now = NowMs();
    CPed* aimed = AimedPed(me);
    uint64_t since = aimed == g_aimPed ? g_aimSince : now;
    uint64_t fireStart = GetPad(0)->NewState.ButtonCircle && !g_fireHeld ? now : g_fireStart;
    if (aimed == victim && since + kAimFirstMs <= fireStart) return 1.0f;  // on him before the trigger: meant
    LOGI("Stray bullet (weapon %d) on a teammate: %d%% of its damage (aimed at %s, %llu ms before the trigger)", weapon, pct,
         aimed == victim ? "him" : aimed ? "someone else" : "nobody",
         aimed == victim ? (unsigned long long)(fireStart > since ? fireStart - since : 0) : 0ull);
    return pct / 100.0f;
}

void SharpenCopy(uint16_t netId, CPed* copy) {
    if (!copy || !Net().SharpAim() || !g_sharpCopies.insert(netId).second) return;
    Sharpen(copy);
    LOGD("Hard mode: the copy %04X of a tough enemy aims better (accuracy %d)", netId, copy->WeaponAccuracy());
}

}  // namespace hard
}  // namespace coop
