#pragma once

#define COOP_NAME "SA:COOP"
#define COOP_VERSION_STR "0.3.6"  // tools/build.py gives the version resource its numbers from this

#ifndef RC_INVOKED  // the resource compiler reads only the macros above (VersionInfo.rc)
#include <cstdint>

namespace coop {
// Bumped on any incompatible change of the network protocol. The hard-mode build counts on its own (1000 + upstream's
// until 0.3.5's 75, then on from there): its rules are in both games, so only games of this build meet. 1076: 0.3.6
// (upstream's 68: the key exchange and the sealing of the game, api/net/Kex.h). 1077: the host's shared sounds (a game
// that leaves out a file it does not know counts the list otherwise)
constexpr uint32_t kProtocolVersion = 1077;
constexpr uint16_t kDefaultPort = 7788;
// Size of gta_sa.exe 1.0 US (HOODLUM) — the only supported executable.
constexpr uint32_t kSupportedExeSize = 14383616;
}  // namespace coop
#endif
