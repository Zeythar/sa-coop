#pragma once
// The players' classes (the host's choice, Welcome::classes): each player picks one in the F2 window, the server keeps
// it by nickname and tells everybody (S_CLASS). A class's weapons count at hitman for its player, the others at
// gangster at most (CPed::GetWeaponSkill, features/weapons): the real skill stats grow and are saved as ever.
#include <cstdint>

namespace game {
struct CPed;
}

namespace coop::classes {

const char* Name(uint8_t cls);     // "Enforcer"; "none" for CLASS_NONE
const char* Weapons(uint8_t cls);  // its weapons, one line
const char* Perk(uint8_t cls);     // what else it brings, one line ("" for none)
uint32_t Colour(uint8_t cls);
bool ClassWeapon(uint8_t cls, int weaponType);
// with classes on and a player's ped: the skill its gun counts at; otherwise skill as the game read it
int SkillFor(game::CPed* ped, int weaponType, int skill);
// the classes' own strengths, 1 with classes off or another class:
float DamageTakenFactor(bool reviving);  // our player's: the Enforcer takes less, less still while reviving
float MeleeFactor();                     // our player's blows: the Enforcer's hit harder
float ReviveRate(uint8_t reviver);       // how fast that teammate's revive goes: the Street Doc's twice as fast
float ReviveHealth(uint8_t reviver, float usual);  // the share of health a revive gives: the Street Doc's full
float MarkedFactor(game::CPed* victim);  // our player's hit on a ped another Triggerman marked: 1.25
bool CanSwitch();         // not during a story mission
bool Choose(uint8_t cls);  // false: not now (a story mission)

}  // namespace coop::classes
