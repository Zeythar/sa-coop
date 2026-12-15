#pragma once
// Hard mode's tougher story-mission enemies and shared wanted level (the host's choices: Welcome::enemyHealth, sharpAim,
// sharedWanted). See HardMode.cpp.
#include <cstdint>

namespace game {
struct CPed;
}

namespace coop {
namespace hard {
// a mission revive (the host's beside a partner, a partner's beside the host) brings back this share of max health
constexpr float kReviveHealth = 0.5f;
// owner side: a story-mission enemy this game made tougher (its copies elsewhere aim as well, PedSyncState::X_TOUGH)
bool Tough(game::CPed* ped);
// a hit on a ped as its owner applies it: a head hit on a tough enemy with a light gun is no headshot kill
void AdjustHit(game::CPed* victim, int weapon, int& damage, int& piece);
// mirror side: the copy of another game's tough enemy aims better here too
void SharpenCopy(uint16_t netId, game::CPed* copy);
// shooter side, friendly fire on: the share (0-1) of a bullet's damage that reaches the teammate `victim` (the copy here).
// In full when our player meant him: locked on, or the crosshair on him a moment before the trigger was pulled. A
// teammate who stepped into a burst aimed elsewhere takes Net().StrayDamage() percent. Blows, blasts and fire: in full.
float FriendlyShare(game::CPed* victim, int weapon);
// our player lies downed in a story mission, waiting for a teammate's revive (Missions.cpp)
bool LocalDowned();
// our player holds the revive key beside a downed teammate (Missions.cpp)
bool LocalReviving();
// that teammate's game says it lies downed (Missions.cpp)
bool PeerDowned(uint8_t id);
// the mod itself gave our player health or armour (a revive, a world reload): the no-healing guard takes it as it is
void HealthSet();
}  // namespace hard
}  // namespace coop
