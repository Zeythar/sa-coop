#pragma once
// The host's shared content (ServerContent.cpp): coop\server-content\ next to the host's server goes to every joining
// player before the world. Its skins\ become a skin pack like any other (coop\skinpacks\server-skins, keys
// "server-skins/name"); its scripts\ are CLEO scripts this game runs while it is on that server, its cars\ and sounds\ stand in for the game's own.
#include <string>

namespace coop::servercontent {

// the folder the game runs from, with its backslash
std::wstring GameDir();
// on joining (the Welcome's list is in): ask the server for the files this game lacks. Sent before the world request,
// on the same channel, so the files come first.
void Request();
// files still coming from the server
bool Downloading();
// "Downloading the server's content: 1 of 2, 120 / 590 KB" while Downloading()
std::string StatusText();

}  // namespace coop::servercontent
