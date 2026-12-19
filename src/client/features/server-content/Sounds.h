#pragma once
// The host's own sounds (Sounds.cpp): the server's sounds\ files (coop\server-sounds\ here) in place of the game's,
// while this game is on that server: a car's engine ("infernus-accel.wav") or any sound of the game's effects
// ("genrl_137_001.wav").
#include <string>
#include <vector>

namespace coop::sounds {

// the server's sound files ("sounds/infernus-idle.wav"), all downloaded; empty: the game's own sounds again
void Use(const std::vector<std::string>& names);

}  // namespace coop::sounds
