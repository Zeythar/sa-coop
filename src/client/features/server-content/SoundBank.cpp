// The game's sound banks from .wav files (SoundBank.h). A bank: a header of 0x12C4 bytes (the count, then 400 entries of
// 12 bytes: the sound's offset in the samples, the sample it loops from or -1, its rate, its headroom), then the samples,
// 16 bits mono. The last sound ends where the bank does.
#include "features/server-content/SoundBank.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace coop::soundbank {
namespace {
template <typename T>
T At(const std::vector<uint8_t>& b, size_t at) {
    T v;
    memcpy(&v, &b[at], sizeof v);
    return v;
}

// the loudest tenth of a second's level: a shot's tail or a pause does not count
double Level(const Sound& s) {
    size_t win = std::max<size_t>(1, s.rate / 10);
    double best = 0;
    for (size_t at = 0; at < s.pcm.size(); at += win) {
        size_t end = std::min(at + win, s.pcm.size());
        double sum = 0;
        for (size_t i = at; i < end; ++i) sum += (double)s.pcm[i] * s.pcm[i];
        if (end - at >= win / 2 || !at) best = std::max(best, sum / (double)(end - at));
    }
    return std::sqrt(best);
}
}  // namespace

bool Read(const std::vector<uint8_t>& b, std::vector<Sound>& out) {
    out.clear();
    if (b.size() < kHeader) return false;
    size_t n = At<uint16_t>(b, 0), data = b.size() - kHeader;
    if (!n || n > kMaxSounds) return false;
    for (size_t i = 0; i < n; ++i) {
        size_t from = At<uint32_t>(b, 4 + i * 12), to = i + 1 < n ? At<uint32_t>(b, 4 + (i + 1) * 12) : data;
        if (from > to || to > data) return false;
        Sound s;
        s.loop = At<int32_t>(b, 4 + i * 12 + 4), s.rate = At<uint16_t>(b, 4 + i * 12 + 8), s.headroom = At<int16_t>(b, 4 + i * 12 + 10);
        s.pcm.resize((to - from) / 2);
        if (!s.pcm.empty()) memcpy(s.pcm.data(), &b[kHeader + from], s.pcm.size() * 2);
        out.push_back(std::move(s));
    }
    return true;
}

std::vector<uint8_t> Write(const std::vector<Sound>& sounds) {
    std::vector<uint8_t> b(kHeader, 0);
    auto put = [&](size_t at, auto v) { memcpy(&b[at], &v, sizeof v); };
    size_t n = std::min(sounds.size(), kMaxSounds);
    put(0, (uint16_t)n);
    for (size_t i = 0; i < n; ++i) {
        const Sound& s = sounds[i];
        put(4 + i * 12, (uint32_t)(b.size() - kHeader));
        put(4 + i * 12 + 4, s.loop);
        put(4 + i * 12 + 8, s.rate);
        put(4 + i * 12 + 10, s.headroom);
        auto* p = (const uint8_t*)s.pcm.data();
        b.insert(b.end(), p, p + s.pcm.size() * 2);
    }
    return b;
}

const char* ReadWav(const std::vector<uint8_t>& b, Sound& out) {
    if (b.size() < 12 || memcmp(&b[0], "RIFF", 4) || memcmp(&b[8], "WAVE", 4)) return "not a .wav file";
    uint32_t tag = 0, channels = 0, rate = 0, bits = 0;
    size_t dataAt = 0, dataLen = 0;
    int64_t loop = -1;
    for (size_t at = 12; at + 8 <= b.size();) {
        size_t len = At<uint32_t>(b, at + 4), body = at + 8;
        if (len > b.size() - body) {
            if (memcmp(&b[at], "data", 4)) break;
            len = b.size() - body;  // a recorder that never wrote the size
        }
        if (!memcmp(&b[at], "fmt ", 4) && len >= 16) {
            tag = At<uint16_t>(b, body), channels = At<uint16_t>(b, body + 2), rate = At<uint32_t>(b, body + 4), bits = At<uint16_t>(b, body + 14);
            if (tag == 0xFFFE && len >= 26) tag = At<uint16_t>(b, body + 24);  // WAVE_FORMAT_EXTENSIBLE: its subformat
        } else if (!memcmp(&b[at], "data", 4) && !dataAt) {
            dataAt = body, dataLen = len;
        } else if (!memcmp(&b[at], "smpl", 4) && len >= 60 && At<uint32_t>(b, body + 28) > 0) {
            loop = At<uint32_t>(b, body + 44);  // the first loop's start
        }
        at = body + len + (len & 1);
    }
    bool pcm = tag == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32), flt = tag == 3 && bits == 32;
    if (!pcm && !flt) return "compressed (only plain PCM .wav)";
    if (!channels || channels > 8 || rate < 4000 || rate > 192000) return "an odd format (channels or rate)";
    size_t bytes = bits / 8, frame = bytes * channels, frames = dataAt ? dataLen / frame : 0;
    if (frames < 64) return "no sound in it";
    if (frames / rate >= kMaxSeconds) return "longer than 20 seconds";
    std::vector<float> mono(frames);
    for (size_t i = 0; i < frames; ++i) {
        float sum = 0;
        for (size_t c = 0; c < channels; ++c) {
            const uint8_t* p = &b[dataAt + i * frame + c * bytes];
            float v = 0;
            if (flt) {
                memcpy(&v, p, 4);
                if (!std::isfinite(v)) v = 0;
            } else if (bits == 8) {
                v = (float)(*p - 128) / 128.0f;
            } else if (bits == 16) {
                v = (float)(int16_t)(p[0] | p[1] << 8) / 32768.0f;
            } else if (bits == 24) {
                v = (float)((int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) >> 8) / 8388608.0f;
            } else {
                int32_t x;
                memcpy(&x, p, 4);
                v = (float)x / 2147483648.0f;
            }
            sum += v;
        }
        mono[i] = sum / (float)channels;
    }
    while (rate > 44100) {  // the rate is 16 bits in the bank, and the engine's pitch goes up from there
        for (size_t i = 0; i + 1 < mono.size(); i += 2) mono[i / 2] = (mono[i] + mono[i + 1]) / 2;
        mono.resize(mono.size() / 2);
        rate /= 2;
        if (loop > 0) loop /= 2;
    }
    out.rate = (uint16_t)rate;
    out.headroom = 0;
    out.loop = loop >= 0 && loop + 64 < (int64_t)mono.size() ? (int32_t)loop : -1;
    out.pcm.resize(mono.size());
    for (size_t i = 0; i < mono.size(); ++i) out.pcm[i] = (int16_t)std::lround(std::clamp(mono[i], -1.0f, 1.0f) * 32767.0f);
    return nullptr;
}

void PutInPlace(Sound& was, Sound wav) {
    double now = Level(wav), want = Level(was);
    if (now > 0 && want > 0) {
        int peak = 1;
        for (int16_t v : wav.pcm) peak = std::max(peak, std::abs((int)v));
        double gain = std::min(want / now, 32767.0 / peak);
        for (int16_t& v : wav.pcm) v = (int16_t)std::lround(v * gain);
    }
    if (was.loop < 0) wav.loop = -1;
    else if (wav.loop < 0 || wav.loop > 32767) wav.loop = 0;  // the game takes the loop's start as 16 bits
    wav.headroom = was.headroom;
    was = std::move(wav);
}

}  // namespace coop::soundbank
