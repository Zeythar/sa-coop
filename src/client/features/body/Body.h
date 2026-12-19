#pragma once
// Body builds (docs/body-builds-draft.md; the host's choice, Welcome::bodyBuilds). A player's fat, muscle and stamina,
// and a skin that is not CJ's, each bring something:
//  - Heavy (fat): up to 20% less damage taken.
//  - Athlete, muscle: revives up to 25% faster, blows up to 15% harder.
//  - Athlete, stamina: bleeds out up to 50% slower while downed.
//  - A skin but CJ's: never tires sprinting, 15% less damage (it sprints at half to two thirds of CJ's speed).
// A buff grows from 50% of its stat to full at 100%. Every damage reduction together (the class's too) stops at 40%.
#include <cstdint>

namespace coop::body {

constexpr float kMaxReduction = 0.40f;  // class, build and skin together

float DamageReduction();          // our player's, from the build and the skin (0..)
float ReviveRate(uint8_t reviver); // how fast that teammate's revive of ours goes, by its muscle
float MeleeFactor();              // our player's blows, by our muscle
float BleedRate();                // how fast our downed time runs out, by our stamina (1: as usual)

// a player's build for the F2 window: "" with builds off or nothing to show
const char* Describe(uint8_t id, char* buf, int size);

}  // namespace coop::body
