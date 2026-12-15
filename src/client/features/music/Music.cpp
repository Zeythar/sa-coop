// The User Track Player of a car's driver for the passengers (the user's request of 15.12.2026). The game plays a User
// Track through a decoder (CAEStreamingDecoder) that CAEUserRadioTrackManager::LoadUserTrack (0x4F35F0) makes for the
// stream thread (CAEStreamThread::Service: 0x4F13FF the track to play, 0x4F1365 the next one ahead), and the stream
// channel (CAEStreamingChannel::FillBuffer, 0x4F1E20) asks it for sound half a buffer at a time:
//  * the driver's game wraps the decoder of each User Track (TapDecoder). The channel gets the same sound, read a few
//    seconds ahead of it, and while the driver has players in the car that sound also goes to the music thread, which
//    brings it to 48 kHz and sends it as Opus packets (G_MUSIC) on a reliable channel: they are needed seconds later;
//  * a passenger's game plays the stream on its own User Track Player: LoadUserTrack makes a stand-in decoder
//    (NetDecoder) that hands the channel the stream's sound. The game does the rest as for a file of its own: the radio's
//    volume, its sound muffled outside the car, the pause, the station's name;
//  * the stream's samples are counted from its start, at 48 kHz. The driver says which one its player hears now
//    (G_MUSIC_SYNC), and a passenger's decoder hands its channel the sound that will be heard as the driver hears it.
// The decoder's virtual functions as the game has them (CAEWaveDecoder's table, 0x862DE8): 0 Initialise, 1 FillBuffer
// (buffer, bytes; fewer bytes back: the track is over), 2 GetStreamLengthMs, 3 GetStreamPlayTimeMs, 4 SetCursor (ms),
// 5 GetSampleRate, 6 the deleting destructor (flags), 7 GetStreamID. The sound is 16-bit stereo at the decoder's rate.
// The channel reads none of a decoder's fields: all of it goes through the table.
#include "features/music/Music.h"

#include <opus.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <utility>
#include <vector>

#include "common/api/protocol/Protocol.h"
#include "common/lib/log/Log.h"
#include "common/lib/util/Util.h"
#include "entities/player/Players.h"
#include "entities/vehicle/Vehicles.h"
#include "shared/api/net-session/Session.h"
#include "shared/config/Config.h"
#include "shared/game/Game.h"
#include "shared/lib/core/Core.h"
#include "shared/lib/memory/Memory.h"

namespace coop {

namespace {
using namespace game;

constexpr uintptr_t kRadio = 0x8CB6F8;                 // AERadioTrackManager
constexpr int kRequested = 0x88, kActive = 0xC4;       // its m_RequestedSettings, m_ActiveSettings (tRadioSettings)
constexpr int kPlayTime = 0x1C, kStation = 0x25;       // tRadioSettings: PlayTime, StationID
constexpr uintptr_t kRadioCarSettings = 0xB6B99C;      // the car our player rides in (tVehicleAudioSettings*)
constexpr uintptr_t kUserTracks = 0xB6B970;            // AEUserRadioTrackManager
constexpr uintptr_t kStreamThread = 0xB5F8B8 + 0xE14;  // AEAudioHardware.m_pStreamThread: +8 its channel
constexpr int kChannelDecoder = 0x6006C;               // CAEStreamingChannel: the decoder it plays
constexpr int8_t RADIO_USER_TRACKS = 12;

constexpr int kRate = 48000;           // the stream's rate (Opus')
constexpr int kFrame = 960;            // samples of one packet: 20 ms
constexpr int kBitrate = 128000;
constexpr int kMaxPacket = 1275;       // Opus' largest packet
constexpr uint32_t kAheadMs = 4000;    // the driver's decoder reads this far ahead of its channel
constexpr uint32_t kReadBytes = 16384;
constexpr uint64_t kSyncMs = 250;
constexpr uint64_t kHearMs = 2500;     // the driver said nothing this long: its stream is over
constexpr int64_t kJump = kRate / 4;   // a passenger this far from the driver's point goes to it
constexpr size_t kMaxQueued = 6000;    // packets or chunks waiting (two minutes): a stuck thread does not eat memory
constexpr uint32_t kNetLengthMs = 3600000;  // a stand-in decoder's track: it never ends by itself

int8_t& Station(int settings) { return Field<int8_t>((void*)kRadio, settings + kStation); }
int32_t HeardMs() { return Field<int32_t>((void*)kRadio, kActive + kPlayTime); }
uint16_t& TrackCount() { return Ref<uint16_t>(kUserTracks + 0x06); }  // m_nUserTracksCount
bool CarRadio() {
    auto* settings = Ref<uint8_t*>(kRadioCarSettings);
    return settings && settings[0x1B] == 0;  // RadioType: civilian
}
// the decoder the stream channel plays now
void* ChannelDecoder() {
    void* channel = Field<void*>((void*)kStreamThread, 0x08);
    return channel ? Field<void*>(channel, kChannelDecoder) : nullptr;
}
// the remote player driving the car our player rides in
RemotePlayer* RemoteDriver() {
    CPlayerPed* me = FindPlayerPed(0);
    CVehicle* v = me ? me->VehicleIfIn() : nullptr;
    CPed* driver = v ? v->Driver() : nullptr;
    return driver && driver != me ? Players::Instance().FindByPed(driver) : nullptr;
}

// ---------------------------------------------------------------- shared between the threads

std::atomic<bool> g_online{false}, g_share{true};
std::atomic<bool> g_tapOn{false};       // our User Track sound goes to the encoder
std::atomic<uint32_t> g_tapGen{0};      // one per stream of ours: a decoder's segment of an older one is over
std::atomic<bool> g_receiving{false};   // LoadUserTrack makes stand-ins for the driver's stream

// sound of the driver's game on its way to the encoder: a segment is a run of it with no gap (a decoder's sound from the
// moment it went out, until its cursor moves or the stream ends)
struct Chunk {
    uint32_t seg = 0;
    int rate = 0;
    bool first = false;
    std::vector<int16_t> pcm;
};
struct Packet {
    uint8_t stream = 0;
    uint32_t frame = 0;
    std::vector<uint8_t> data;
};
std::mutex g_qMx;  // the queues, the segments, the decoders of ours alive
std::condition_variable g_work;
std::deque<Chunk> g_chunks;           // -> the music thread (encoder)
std::deque<Packet> g_out;             // <- encoded, sent by the game's thread
std::deque<Packet> g_in;              // -> the music thread (decoder)
std::map<uint32_t, int64_t> g_segStart;  // a segment's first sample in the stream
uint32_t g_nextSeg = 1;
bool g_encReset = false;
uint8_t g_encStream = 0;
bool g_quit = false;
bool g_threadStarted = false;  // detached: a thread still joinable as the process ends would abort it

// the stream a passenger plays
struct Rx {
    uint8_t from = 0xFF, stream = 0;
    bool known = false;
    std::map<uint32_t, std::vector<int16_t>> frames;  // decoded, by their number in the stream
    int64_t cursor = 0;                // the next sample for our channel
    bool started = false;
    int64_t heard = 0;                 // the driver's player hears this sample...
    uint64_t heardAt = 0;              // ...as this came
    bool heardKnown = false;
    const void* playing = nullptr;     // our channel's decoder, as the game's thread saw it
    int32_t playingMs = 0;             // and what our radio plays of it
    uint32_t rtt = 0;
};
std::mutex g_rxMx;
Rx g_rx;

// ---------------------------------------------------------------- the driver's decoder

struct TapDecoder;
std::set<const void*> g_taps;  // alive (g_qMx)

struct TapDecoder {
    void** vtbl;
    void* stream;                // where the game's own keep their data stream (not read by the game)
    void* inner;                 // the game's decoder of the file
    int rate = 0;
    std::vector<uint8_t> buf;    // read ahead of the channel, from head on
    size_t head = 0;
    bool eof = false;
    int32_t cursorMs = 0;
    uint64_t readFrames = 0, servedFrames = 0;  // since the cursor was set
    uint32_t seg = 0, gen = 0;   // the segment its sound goes in now (0 none), of which stream (g_qMx)
    int32_t segStartMs = 0;      // where in the track the segment begins

    size_t Buffered() const { return buf.size() - head; }

    void Push(const uint8_t* data, size_t bytes, uint64_t startFrame) {
        std::lock_guard<std::mutex> lock(g_qMx);
        if (!g_tapOn) {
            seg = 0;
            return;
        }
        if (!bytes || rate <= 0) return;
        bool first = !seg || gen != g_tapGen;
        if (first) {
            seg = g_nextSeg++;
            gen = g_tapGen;
            segStartMs = cursorMs + (int32_t)(startFrame * 1000 / (uint64_t)rate);
        }
        if (g_chunks.size() >= kMaxQueued) g_chunks.pop_front();
        Chunk c;
        c.seg = seg;
        c.rate = rate;
        c.first = first;
        c.pcm.assign((const int16_t*)data, (const int16_t*)(data + bytes));
        g_chunks.push_back(std::move(c));
        g_work.notify_one();
    }

    static bool __fastcall Initialise(TapDecoder* self, void*) {
        bool ok = CallVirtual<0, bool>(self->inner);
        self->rate = ok ? CallVirtual<5, int>(self->inner) : 0;
        return ok;
    }
    static uint32_t __fastcall FillBuffer(TapDecoder* self, void*, uint8_t* dst, uint32_t size) {
        size &= ~3u;
        // the stream just went on: what the channel has not had yet goes first
        if (g_tapOn && (!self->seg || self->gen != g_tapGen) && self->Buffered())
            self->Push(self->buf.data() + self->head, self->Buffered(), self->servedFrames);
        size_t ahead = (size_t)self->rate * 4 * kAheadMs / 1000;
        while (!self->eof && self->Buffered() < size + ahead) {
            size_t at = self->buf.size();
            self->buf.resize(at + kReadBytes);
            uint32_t n = CallVirtual<1, uint32_t>(self->inner, (void*)(self->buf.data() + at), kReadBytes) & ~3u;
            if (n > kReadBytes) n = 0;
            self->buf.resize(at + n);
            if (n < kReadBytes) self->eof = true;
            uint64_t start = self->readFrames;
            self->readFrames += n / 4;
            self->Push(self->buf.data() + at, n, start);
        }
        uint32_t give = (uint32_t)std::min<size_t>(size, self->Buffered());
        memcpy(dst, self->buf.data() + self->head, give);
        self->head += give;
        self->servedFrames += give / 4;
        if (self->head == self->buf.size() || self->head > (1u << 20)) {
            self->buf.erase(self->buf.begin(), self->buf.begin() + self->head);
            self->head = 0;
        }
        return give;
    }
    static int32_t __fastcall GetStreamLengthMs(TapDecoder* self, void*) { return CallVirtual<2, int32_t>(self->inner); }
    static int32_t __fastcall GetStreamPlayTimeMs(TapDecoder* self, void*) {  // what the channel has had
        if (self->rate <= 0) return CallVirtual<3, int32_t>(self->inner);
        return self->cursorMs + (int32_t)(self->servedFrames * 1000 / (uint64_t)self->rate);
    }
    static void __fastcall SetCursor(TapDecoder* self, void*, int32_t ms) {
        CallVirtual<4, void>(self->inner, ms);
        self->buf.clear();
        self->head = 0;
        self->eof = false;
        self->cursorMs = ms;
        self->readFrames = self->servedFrames = 0;
        std::lock_guard<std::mutex> lock(g_qMx);
        self->seg = 0;
    }
    static int __fastcall GetSampleRate(TapDecoder* self, void*) { return CallVirtual<5, int>(self->inner); }
    static void* __fastcall Destroy(TapDecoder* self, void*, uint32_t flags) {
        CallVirtual<6, void*>(self->inner, (uint32_t)1);
        {
            std::lock_guard<std::mutex> lock(g_qMx);
            g_taps.erase(self);
        }
        if (flags & 1) {
            delete self;
            return nullptr;
        }
        return self;
    }
    static int32_t __fastcall GetStreamID(TapDecoder* self, void*) { return CallVirtual<7, int32_t>(self->inner); }
};
void* g_tapVtbl[8] = {(void*)&TapDecoder::Initialise,  (void*)&TapDecoder::FillBuffer,          (void*)&TapDecoder::GetStreamLengthMs,
                      (void*)&TapDecoder::GetStreamPlayTimeMs, (void*)&TapDecoder::SetCursor, (void*)&TapDecoder::GetSampleRate,
                      (void*)&TapDecoder::Destroy,     (void*)&TapDecoder::GetStreamID};

TapDecoder* NewTap(void* inner) {
    auto* t = new TapDecoder{g_tapVtbl, Field<void*>(inner, 0x04), inner};
    std::lock_guard<std::mutex> lock(g_qMx);
    g_taps.insert(t);
    return t;
}

// ---------------------------------------------------------------- a passenger's stand-in

// the driver's stream for our channel: n samples from where it will be heard as the driver hears it
void FillFromStream(const void* dec, int32_t playedMs, int16_t* out, uint32_t n) {
    std::lock_guard<std::mutex> lock(g_rxMx);
    Rx& rx = g_rx;
    // what our channel has of this decoder and not played yet
    int32_t heardMs = rx.playing == dec && rx.playingMs >= 0 ? rx.playingMs : playedMs;
    int64_t lead = std::max<int64_t>(0, (int64_t)playedMs - heardMs) * kRate / 1000;
    if (rx.heardKnown) {
        int64_t now = rx.heard + (int64_t)(NowMs() - rx.heardAt + rx.rtt / 2) * kRate / 1000;
        int64_t want = now + lead;
        if (!rx.started || std::llabs(rx.cursor - want) > kJump) {
            if (rx.started) LOGI("Music: the driver's stream at %lld here, %lld there: put right", (long long)rx.cursor, (long long)want);
            rx.cursor = want;
        }
        rx.started = true;
    } else if (!rx.started && !rx.frames.empty()) {
        rx.cursor = (int64_t)rx.frames.begin()->first * kFrame;
        rx.started = true;
    }
    for (uint32_t i = 0; i < n;) {
        int64_t s = rx.cursor;
        uint32_t take;
        if (s < 0) {
            take = (uint32_t)std::min<int64_t>(n - i, -s);
            memset(out + i * 2, 0, take * 4);
        } else {
            uint32_t frame = (uint32_t)(s / kFrame), off = (uint32_t)(s % kFrame);
            take = std::min<uint32_t>(n - i, kFrame - off);
            auto it = rx.frames.find(frame);
            if (it != rx.frames.end()) memcpy(out + i * 2, it->second.data() + off * 2, take * 4);
            else memset(out + i * 2, 0, take * 4);
        }
        i += take;
        rx.cursor += take;
    }
    while (!rx.frames.empty() && (int64_t)rx.frames.begin()->first * kFrame + kRate < rx.cursor) rx.frames.erase(rx.frames.begin());
}

struct NetDecoder {
    void** vtbl;
    void* stream = nullptr;
    int32_t id = 0;
    int32_t cursorMs = 0;
    uint64_t served = 0;  // samples since the cursor was set

    static bool __fastcall Initialise(NetDecoder*, void*) { return true; }
    static uint32_t __fastcall FillBuffer(NetDecoder* self, void*, int16_t* dst, uint32_t size) {
        uint32_t n = size / 4;
        FillFromStream(self, GetStreamPlayTimeMs(self, nullptr), dst, n);
        self->served += n;
        return n * 4;
    }
    static int32_t __fastcall GetStreamLengthMs(NetDecoder*, void*) { return (int32_t)kNetLengthMs; }
    static int32_t __fastcall GetStreamPlayTimeMs(NetDecoder* self, void*) {
        return self->cursorMs + (int32_t)(self->served * 1000 / kRate);
    }
    static void __fastcall SetCursor(NetDecoder* self, void*, int32_t ms) {
        self->cursorMs = ms;
        self->served = 0;
    }
    static int __fastcall GetSampleRate(NetDecoder*, void*) { return kRate; }
    static void* __fastcall Destroy(NetDecoder* self, void*, uint32_t flags) {
        if (flags & 1) {
            delete self;
            return nullptr;
        }
        return self;
    }
    static int32_t __fastcall GetStreamID(NetDecoder* self, void*) { return self->id; }
};
void* g_netVtbl[8] = {(void*)&NetDecoder::Initialise,  (void*)&NetDecoder::FillBuffer,          (void*)&NetDecoder::GetStreamLengthMs,
                      (void*)&NetDecoder::GetStreamPlayTimeMs, (void*)&NetDecoder::SetCursor, (void*)&NetDecoder::GetSampleRate,
                      (void*)&NetDecoder::Destroy,     (void*)&NetDecoder::GetStreamID};

bool g_faked = false;  // the game's User Track count is ours (a passenger with none of its own)

using LoadUserTrackFn = void*(__fastcall*)(void*, void*, int32_t);
LoadUserTrackFn g_origLoad = nullptr;
void* __fastcall HookLoadUserTrack(void* manager, void* edx, int32_t index) {
    if (g_receiving) return new NetDecoder{g_netVtbl, nullptr, index};
    if (g_faked) return nullptr;  // the track we put in has no file
    void* dec = g_origLoad(manager, edx, index);
    if (dec && g_online && g_share) return NewTap(dec);
    return dec;
}

// ---------------------------------------------------------------- the music thread

// the driver's sound to 48 kHz (Catmull-Rom between its samples) and Opus packets
struct Encoder {
    OpusEncoder* enc = nullptr;
    int64_t out = 0;               // samples encoded of the stream
    std::vector<int16_t> pending;  // at 48 kHz, not a packet yet
    std::vector<float> src;        // the segment's samples at its rate, from one before pos
    double pos = 0;
    int rate = 0;

    void Reset() {
        if (enc) opus_encoder_ctl(enc, OPUS_RESET_STATE);
        out = 0;
        pending.clear();
        src.clear();
        pos = 0;
    }
    void Add(const Chunk& c, std::vector<Packet>& packets) {
        if (c.first) {
            src.clear();
            pos = 0;
            std::lock_guard<std::mutex> lock(g_qMx);
            g_segStart[c.seg] = out + (int64_t)pending.size() / 2;
        }
        rate = c.rate;
        size_t frames = c.pcm.size() / 2;
        if (rate == kRate) {
            pending.insert(pending.end(), c.pcm.begin(), c.pcm.begin() + frames * 2);
        } else {
            for (size_t i = 0; i < frames * 2; ++i) src.push_back(c.pcm[i]);
            double step = (double)rate / kRate;
            size_t avail = src.size() / 2;
            while (pos + 2 < avail) {
                size_t i = (size_t)pos;
                float t = (float)(pos - i);
                for (int ch = 0; ch < 2; ++ch) {
                    float y0 = src[(i ? i - 1 : 0) * 2 + ch], y1 = src[i * 2 + ch], y2 = src[(i + 1) * 2 + ch], y3 = src[(i + 2) * 2 + ch];
                    float v = y1 + 0.5f * t * (y2 - y0 + t * (2 * y0 - 5 * y1 + 4 * y2 - y3 + t * (3 * (y1 - y2) + y3 - y0)));
                    pending.push_back((int16_t)std::clamp(std::lround(v), -32768L, 32767L));
                }
                pos += step;
            }
            size_t drop = (size_t)pos;
            if (drop > 1) {
                --drop;
                src.erase(src.begin(), src.begin() + drop * 2);
                pos -= (double)drop;
            }
        }
        size_t at = 0;
        uint8_t packet[kMaxPacket];
        while (pending.size() - at >= (size_t)kFrame * 2) {
            int len = opus_encode(enc, pending.data() + at, kFrame, packet, kMaxPacket);
            if (len > 0) packets.push_back({g_encStream, (uint32_t)(out / kFrame), std::vector<uint8_t>(packet, packet + len)});
            at += kFrame * 2;
            out += kFrame;
        }
        pending.erase(pending.begin(), pending.begin() + at);
    }
};

struct Decoder {
    OpusDecoder* dec = nullptr;
    bool any = false;
    uint8_t stream = 0;
    uint8_t from = 0xFF;
};

void MusicThread() {
    int err = 0;
    Encoder enc;
    enc.enc = opus_encoder_create(kRate, 2, OPUS_APPLICATION_AUDIO, &err);
    if (enc.enc) {
        opus_encoder_ctl(enc.enc, OPUS_SET_BITRATE(kBitrate));
        opus_encoder_ctl(enc.enc, OPUS_SET_COMPLEXITY(8));
        opus_encoder_ctl(enc.enc, OPUS_SET_SIGNAL(OPUS_SIGNAL_MUSIC));
    }
    Decoder dec;
    dec.dec = opus_decoder_create(kRate, 2, &err);
    if (!enc.enc || !dec.dec) LOGE("Music: Opus did not start (%d): no music goes between the players", err);
    std::vector<Chunk> chunks;
    std::vector<Packet> in, out;
    std::vector<int16_t> pcm(kFrame * 2);
    for (;;) {
        bool reset = false;
        {
            std::unique_lock<std::mutex> lock(g_qMx);
            g_work.wait_for(lock, std::chrono::milliseconds(50),
                            [] { return g_quit || g_encReset || !g_chunks.empty() || !g_in.empty(); });
            if (g_quit) break;
            reset = std::exchange(g_encReset, false);
            chunks.assign(std::make_move_iterator(g_chunks.begin()), std::make_move_iterator(g_chunks.end()));
            g_chunks.clear();
            in.assign(std::make_move_iterator(g_in.begin()), std::make_move_iterator(g_in.end()));
            g_in.clear();
        }
        if (reset) enc.Reset();
        out.clear();
        if (enc.enc)
            for (auto& c : chunks) enc.Add(c, out);
        if (!out.empty()) {
            std::lock_guard<std::mutex> lock(g_qMx);
            for (auto& p : out) {
                if (g_out.size() >= kMaxQueued) g_out.pop_front();
                g_out.push_back(std::move(p));
            }
        }
        for (auto& p : in) {
            if (!dec.dec) break;
            if (!dec.any || p.stream != dec.stream) opus_decoder_ctl(dec.dec, OPUS_RESET_STATE), dec.stream = p.stream, dec.any = true;
            int n = opus_decode(dec.dec, p.data.data(), (opus_int32)p.data.size(), pcm.data(), kFrame, 0);
            if (n != kFrame) continue;
            std::lock_guard<std::mutex> lock(g_rxMx);
            if (!g_rx.known || g_rx.stream != p.stream) continue;
            if (g_rx.frames.size() >= kMaxQueued) g_rx.frames.erase(g_rx.frames.begin());
            g_rx.frames[p.frame] = pcm;
        }
    }
    if (enc.enc) opus_encoder_destroy(enc.enc);
    if (dec.dec) opus_decoder_destroy(dec.dec);
}

void StartThread() {
    if (g_threadStarted) return;
    g_threadStarted = true;
    g_quit = false;
    std::thread(MusicThread).detach();
}

// ---------------------------------------------------------------- the game's thread

uint8_t g_stream = 0;      // our latest stream
uint16_t g_streamVeh = 0;  // the car it plays in
uint64_t g_syncSentMs = 0;
// The channel takes the next track's decoder as it fills its buffer, while the last seconds of the one before still
// sound: the radio's point and the decoder do not go together until the buffer has gone round (up to 6 s at 32 kHz)
constexpr uint64_t kSettleMs = 6000;
const void* g_lastDecoder = nullptr;
uint64_t g_decoderSinceMs = 0;

void SendSync(bool on, bool known, int32_t heard) {
    Writer w(proto::G_MUSIC_SYNC);
    w.U8(g_stream);
    w.U16(g_streamVeh);
    w.U8((on ? 1 : 0) | (known ? 2 : 0));
    w.I32(heard);
    Net().Send(proto::CH_STATE, w);
}

void StopTap(const char* why) {
    if (!g_tapOn) return;
    g_tapOn = false;
    SendSync(false, false, 0);
    {
        std::lock_guard<std::mutex> lock(g_qMx);
        g_chunks.clear();
    }
    LOGI("Music: our User Track Player no longer goes to the passengers (%s)", why);
}

void SenderUpdate() {
    CPlayerPed* me = FindPlayerPed(0);
    CVehicle* v = me ? me->VehicleIfIn() : nullptr;
    NetVehicle* nv = v && v->Driver() == me && CarRadio() ? Vehicles::Instance().Find(v) : nullptr;
    bool riders = false;
    if (nv)
        for (auto& [id, rp] : Players::Instance().All())
            if (rp.ped && rp.ped->VehicleIfIn() == v) riders = true;
    bool on = nv && riders && Cfg().shareMusic && Station(kRequested) == RADIO_USER_TRACKS && Station(kActive) == RADIO_USER_TRACKS;
    if (!on) {
        StopTap(!nv ? "not at the wheel" : !riders ? "no passengers" : "another station");
        return;
    }
    if (!g_tapOn) {
        StartThread();
        ++g_stream;
        g_streamVeh = nv->netId;
        {
            std::lock_guard<std::mutex> lock(g_qMx);
            g_chunks.clear();
            g_out.clear();
            g_segStart.clear();
            g_encReset = true;
            g_encStream = g_stream;
            ++g_tapGen;
            g_tapOn = true;
        }
        g_work.notify_one();
        g_syncSentMs = 0;
        LOGI("Music: our User Track Player goes to the passengers of car %04X (stream %u)", g_streamVeh, g_stream);
    }
    if (NowMs() - g_syncSentMs < kSyncMs) return;
    g_syncSentMs = NowMs();
    // the sample our player hears: the segment of the decoder our channel plays, and where in its track the radio is
    bool known = false;
    int32_t heard = 0;
    void* dec = ChannelDecoder();
    int32_t ms = HeardMs();
    if (dec != g_lastDecoder) g_lastDecoder = dec, g_decoderSinceMs = NowMs();
    if (dec && ms >= 0 && NowMs() - g_decoderSinceMs > kSettleMs) {
        std::lock_guard<std::mutex> lock(g_qMx);
        if (g_taps.count(dec)) {
            auto* t = (TapDecoder*)dec;
            auto it = t->seg && t->gen == g_tapGen ? g_segStart.find(t->seg) : g_segStart.end();
            if (it != g_segStart.end()) {
                heard = (int32_t)(it->second + (int64_t)(ms - t->segStartMs) * kRate / 1000);
                known = true;
            }
        }
    }
    SendSync(true, known, heard);
}

void SendPackets() {
    std::deque<Packet> out;
    {
        std::lock_guard<std::mutex> lock(g_qMx);
        out.swap(g_out);
    }
    if (!g_tapOn) return;  // the stream ended meanwhile
    for (auto& p : out) {
        Writer w(proto::G_MUSIC);
        w.U8(p.stream);
        w.U32(p.frame);
        w.Raw(p.data.data(), p.data.size());
        Net().Send(proto::CH_MUSIC, w);
    }
}

// a passenger's: the stream it hears
bool g_hearing = false;
uint8_t g_hearFrom = 0xFF;
uint16_t g_rxVeh = 0;
bool g_rxOn = false;
uint64_t g_rxSyncMs = 0;

// the driver's stream from now on; false for an older one of the same driver
bool Adopt(uint8_t from, uint8_t stream) {
    std::lock_guard<std::mutex> lock(g_rxMx);
    if (g_rx.known && g_rx.from == from && g_rx.stream == stream) return true;
    if (g_rx.known && g_rx.from == from && (int8_t)(stream - g_rx.stream) < 0) return false;
    g_rx.frames.clear();
    g_rx.started = g_rx.heardKnown = false;
    g_rx.from = from;
    g_rx.stream = stream;
    g_rx.known = true;
    return true;
}

void ReceiverUpdate() {
    RemotePlayer* rp = RemoteDriver();
    CPlayerPed* me = FindPlayerPed(0);
    NetVehicle* nv = rp && me ? Vehicles::Instance().Find(me->VehicleIfIn()) : nullptr;
    bool hear = rp && nv && Cfg().hearMusic && CarRadio() && g_rxOn && g_hearFrom == rp->id && g_rxVeh == nv->netId &&
                NowMs() - g_rxSyncMs < kHearMs;
    if (hear != g_hearing) {
        LOGI("Music: %s", hear ? ("we hear " + Net().PeerName(rp->id) + "'s User Track Player").c_str() : "the driver's stream is over here");
        if (hear) StartThread();
    }
    g_hearing = hear;
    g_receiving = hear;
    {
        std::lock_guard<std::mutex> lock(g_rxMx);
        g_rx.playing = ChannelDecoder();
        g_rx.playingMs = HeardMs();
        g_rx.rtt = Net().Rtt();
        if (!hear && g_rx.known && NowMs() - g_rxSyncMs > kHearMs) g_rx.frames.clear(), g_rx.known = false;
    }
    // the track count we put in goes once our radio is off the User Track Player
    if (g_faked && !hear && Station(kRequested) != RADIO_USER_TRACKS) {
        if (TrackCount() == 1) TrackCount() = 0;
        g_faked = false;
    }
}

void HandleMusic(uint8_t from, Reader& r) {
    uint8_t stream = r.U8();
    uint32_t frame = r.U32();
    if (!r.Ok() || !r.Remaining() || r.Remaining() > kMaxPacket || !Cfg().hearMusic) return;
    RemotePlayer* rp = RemoteDriver();
    if (!rp || rp->id != from || !Adopt(from, stream)) return;
    g_hearFrom = from;
    Packet p{stream, frame, std::vector<uint8_t>(r.Cursor(), r.Cursor() + r.Remaining())};
    StartThread();
    std::lock_guard<std::mutex> lock(g_qMx);
    if (g_in.size() >= kMaxQueued) g_in.pop_front();
    g_in.push_back(std::move(p));
    g_work.notify_one();
}

void HandleSync(uint8_t from, Reader& r) {
    uint8_t stream = r.U8();
    uint16_t veh = r.U16();
    uint8_t flags = r.U8();
    int32_t heard = r.I32();
    if (!r.Ok()) return;
    RemotePlayer* rp = RemoteDriver();
    if (!rp || rp->id != from || !Adopt(from, stream)) return;
    g_hearFrom = from;
    g_rxVeh = veh;
    g_rxOn = (flags & 1) != 0;
    g_rxSyncMs = NowMs();
    if (flags & 2) {
        std::lock_guard<std::mutex> lock(g_rxMx);
        g_rx.heard = heard;
        g_rx.heardAt = NowMs();
        g_rx.heardKnown = true;
    }
}

void ResetAll() {
    g_tapOn = false;
    g_receiving = false;
    g_hearing = false;
    g_hearFrom = 0xFF;
    g_rxOn = false;
    {
        std::lock_guard<std::mutex> lock(g_qMx);
        g_chunks.clear();
        g_out.clear();
        g_in.clear();
    }
    {
        std::lock_guard<std::mutex> lock(g_rxMx);
        g_rx.frames.clear();
        g_rx.known = g_rx.started = g_rx.heardKnown = false;
    }
    if (g_faked) {
        if (TrackCount() == 1) TrackCount() = 0;
        g_faked = false;
    }
}

class Music : public Module {
public:
    const char* Name() const override { return "Music"; }

    void OnInstallHooks() override {
        mem::HookFn(0x4F35F0, &HookLoadUserTrack, &g_origLoad, "CAEUserRadioTrackManager::LoadUserTrack");
        Net().SetHandler(proto::G_MUSIC, [](uint8_t from, Reader& r) { HandleMusic(from, r); });
        Net().SetHandler(proto::G_MUSIC_SYNC, [](uint8_t from, Reader& r) { HandleSync(from, r); });
    }
    void OnSessionEnd() override { ResetAll(); }
    void OnGameShutdown() override { ResetAll(); }
    void OnPeerLeave(uint8_t id) override {
        if (id == g_hearFrom) g_rxOn = false;
    }
    void OnGameExit() override {
        ResetAll();
        {
            std::lock_guard<std::mutex> lock(g_qMx);
            g_quit = true;
        }
        g_work.notify_one();
    }

    void OnPostProcess() override {
        g_online = Net().Online();
        g_share = Cfg().shareMusic;
        if (!Net().Online() || !core::IsPlayerReady()) {
            StopTap("offline");
            g_receiving = g_hearing = false;
            return;
        }
        SenderUpdate();
        SendPackets();
        ReceiverUpdate();
    }
};

Music g_music;
struct Reg {
    Reg() { core::RegisterModule(&g_music); }
} g_reg;
}  // namespace

namespace music {

bool Hearing(uint8_t driver) { return g_hearing && g_hearFrom == driver; }
int OwnTracks() { return g_faked ? 0 : TrackCount(); }
void BeforeTune() {
    if (TrackCount() == 0) TrackCount() = 1, g_faked = true;
}

}  // namespace music

}  // namespace coop
