#pragma once
// The host's shared skins (ServerSkins.cpp): coop\server-skins\ next to the host's server goes to every joining player
// before the world, into coop\skinpacks\server-skins\, a skin pack like any other (keys "server-skins/name").
#include <string>

namespace coop::serverskins {

// on joining (the Welcome's list is in): ask the server for the files this game lacks. Sent before the world request,
// on the same channel, so the files come first.
void Request();
// files still coming from the server
bool Downloading();
// "Downloading the server's skins: 1 of 2, 120 / 590 KB" while Downloading()
std::string StatusText();

}  // namespace coop::serverskins
