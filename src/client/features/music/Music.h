// The User Track Player of a car's driver, streamed to its passengers (Music.cpp)
#pragma once

#include <cstdint>

namespace coop::music {

// the remote player driving the car we ride in streams its User Track Player to us now (and we want to hear it)
bool Hearing(uint8_t driver);
// User Tracks of this game's own: the game's count, not the one we put in for a passenger with none
int OwnTracks();
// before our radio tunes to the User Track Player for the driver's stream: a game with no tracks of its own does not
// tune to it, so it gets one (no file is read for it: the stream plays in its place)
void BeforeTune();

}  // namespace coop::music
