#pragma once
// The game's sound banks, built from .wav files (SoundBank.cpp). Nothing of the running game in here: Sounds.cpp puts
// them in.
#include <cstddef>
#include <cstdint>
#include <vector>

namespace coop::soundbank {

constexpr size_t kMaxSounds = 400;  // a bank's header has room for so many
constexpr size_t kHeader = 0x12C4;  // u16 count, u16 -, 400 x {u32 offset, i32 loop start, u16 rate, i16 headroom}
constexpr size_t kMaxSeconds = 20;  // a sound's length (the game counts its milliseconds in 16 bits)

struct Sound {
    std::vector<int16_t> pcm;  // mono
    int32_t loop = -1;         // the sample it loops from, -1: played once
    uint16_t rate = 0;
    int16_t headroom = 0;
};

// a bank's bytes as they lie in the game's files (header, then the samples)
bool Read(const std::vector<uint8_t>& bytes, std::vector<Sound>& out);
std::vector<uint8_t> Write(const std::vector<Sound>& sounds);

// a .wav: PCM of 8 to 32 bits or float, any rate (over 44100 halved), any channels (mixed to one). Its "smpl" loop, if
// it has one: loop, else -1. nullptr or what is wrong with it
const char* ReadWav(const std::vector<uint8_t>& bytes, Sound& out);

// "wav" in the place of "was": as loud as it was, looped if it was (from the .wav's own loop start, else from its
// beginning), with its headroom
void PutInPlace(Sound& was, Sound wav);

}  // namespace coop::soundbank
