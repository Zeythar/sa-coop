#pragma once
// The host's car replacers (Cars.cpp): the server's cars\ files (coop\server-cars\ here) read in place of the game's own
// car of that name, and its cars\handling.cfg lines over the game's, while this game is on that server.
#include <string>
#include <vector>

namespace coop::cars {

// the server's car files ("cars/infernus.dff", "cars/handling.cfg"), all downloaded; empty: the game's own cars again
void Use(const std::vector<std::string>& names);
// cars still being given back to the game (a replaced car in use when the session ended)
bool Busy();

}  // namespace coop::cars
