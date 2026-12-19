// The host's car replacers (Cars.h), the players' wish (19.12): a car mod as gtainside.com's are made, a .dff and a .txd
// named after the game's car (infernus.dff, infernus.txd), and the handling.cfg lines that come with it.
//  * The streaming reads it in place of the game's: the files go into an archive of ours (coop\server-cars\cars-<crc>.img,
//    each one from a sector of its own) that one of CStreaming::ms_files' empty slots names (CdStreamOpen), and the car's
//    model and txd entries (CStreamingInfo: archive +7, sector +8, sectors +0xC) point into it. An entry is changed only
//    while nothing is loaded of it: a car of that model in use, or a script's or the game's keep on it, waits for its
//    turn (checked twice a second); one in memory and unused is let go (CStreaming::RemoveModel) and comes back from
//    ours. The game reads the entries that follow on its disc together (RequestModelStream follows +4, "next on the
//    disc", with no look at the sectors): ours follow none and none follows them, as long as they are ours.
//  * The archive is read into the streaming buffer, two halves as big as the game's biggest file (1263 sectors, a little
//    over 2.5 MB): a bigger file is read past it. The buffer is made bigger first, while neither channel reads.
//  * Checked before the game gets it: a car's name the game has, a RenderWare clump with the collision a car's file
//    carries in its extension (the game takes the car's collision from there) and a texture dictionary. A broken file
//    would crash the game when the car is drawn.
//  * Handling: the lines of cars\handling.cfg (cars only, "A" lines: the bikes', planes' and boats' are left out) read by
//    the game's own reader (cHandlingDataMgr::LoadHandlingData, pointed at our file for that call), each car's entry
//    kept before and put back when the session ends.
//  * Given back when the session ends: each entry once nothing is loaded of it, as above.
#include "features/server-content/Cars.h"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <map>

#include "common/lib/log/Log.h"
#include "common/lib/util/Util.h"
#include "shared/config/Config.h"
#include "shared/game/Game.h"
#include "shared/lib/core/Core.h"
#include "shared/lib/memory/Memory.h"

namespace coop::cars {
namespace {
using namespace game;

constexpr uint32_t kSector = 2048;
constexpr uintptr_t kFiles = 0x8E48D8;           // CStreaming::ms_files[8], 0x30 bytes: name[40], +0x2C stream handle
constexpr uintptr_t kBufferSize = 0x8E4CA8;      // CStreaming::ms_streamingBufferSize, sectors in each half
constexpr uintptr_t kBuffers = 0x8E4CAC;         // CStreaming::ms_pStreamingBuffer[2]
constexpr uintptr_t kChannels = 0x8E4A60;        // CStreaming::ms_channel[2], 0x98 bytes, +0x80 load status
constexpr uintptr_t kHandling = 0xC2B9C8;        // mod_HandlingManager: cars' entries from +0x14, 0xE0 bytes each
constexpr uintptr_t kHandlingNames = 0x8D3978;   // the handling names, 14 bytes each
constexpr int kHandlingCars = 210;
constexpr uintptr_t kHandlingFileArg = 0x5BD84B;  // LoadHandlingData's push "HANDLING.CFG"

std::wstring Folder() { return Cfg().coopDir + L"server-cars\\"; }

// ---- the files
struct Car {
    std::string name;             // "infernus"
    int model = -1, txdRes = -1;  // resource ids: the model's, its txd's (20000 + its slot)
    uint32_t sector[2] = {}, size[2] = {};  // ours: dff, txd
    // the game's, kept while ours are in
    uint8_t img[2] = {};
    uint32_t pos[2] = {}, len[2] = {};
    int16_t next[2] = {-1, -1};
    int prev[2] = {-1, -1};  // the entry whose "next on the disc" was this one
    bool want = true, in = false;
};
std::vector<Car> g_cars;          // ours in the game, or waiting to be given back
std::vector<Car> g_next;          // the next set, once g_cars are all given back
std::wstring g_nextImg;           // its archive
bool g_nextSet = false;
int g_slot = -1;                  // our ms_files slot
std::map<std::wstring, int> g_handles;  // archives opened this run (a stream stays open)
uint32_t g_needSectors = 0;       // the biggest of our files
uint64_t g_lastMs = 0;

// handling
std::map<int, std::vector<uint8_t>> g_handlingKept;  // the game's entries we changed
std::wstring g_handlingFile;                          // to read once the game runs
bool g_handlingPending = false;

struct Chunk {
    uint32_t type, size;
};
bool ChunkAt(const std::vector<uint8_t>& b, size_t at, size_t end, Chunk& c) {
    if (at + 12 > end) return false;
    memcpy(&c.type, &b[at], 4);
    memcpy(&c.size, &b[at + 4], 4);
    return c.size <= end - at - 12;
}
// a clump with the collision plugin's chunk in its extension
const char* CheckDff(const std::vector<uint8_t>& b) {
    Chunk c;
    if (!ChunkAt(b, 0, b.size(), c) || c.type != 0x10) return "not a model (no clump)";
    size_t at = 12, end = 12 + c.size;
    // A "locked" model (19.12, RG_Performance's Viper): its clump's struct says 16 MB, so that editors cannot open it.
    // RenderWare reads the clump's three counts from it and nothing more (RpClumpStreamRead): 12 bytes, as here.
    uint32_t first[2];
    if (at + 12 <= end) {
        memcpy(first, &b[at], 8);
        if (first[0] == 1 && first[1] > end - at - 12) at += 12 + 12;
    }
    while (ChunkAt(b, at, end, c)) {
        if (c.type == 3) {  // the clump's extension
            size_t e = at + 12, eEnd = e + c.size;
            Chunk x;
            while (ChunkAt(b, e, eEnd, x)) {
                if (x.type == 0x253F2FA) return x.size >= 32 ? nullptr : "its collision is empty";
                e += 12 + x.size;
            }
            return "no collision in it (a car's model carries its own)";
        }
        at += 12 + c.size;
    }
    return "no extension in the clump";
}
const char* CheckTxd(const std::vector<uint8_t>& b) {
    Chunk c;
    return ChunkAt(b, 0, b.size(), c) && c.type == 0x16 ? nullptr : "not a texture dictionary";
}

// ---- the streaming's entries
uint8_t* Info(int res) { return StreamingInfoOf(res); }
bool InUse(int res) {
    uint8_t* si = Info(res);
    if (!si) return true;
    if (si[0x10] == 0) return false;
    if (si[0x10] != 1 || (si[6] & 0xE)) return true;  // being read, or kept by a script or the game
    if (res < ModelCount()) {
        void* mi = ModelInfoOf(res);
        return !mi || Field<uint16_t>(mi, 8) != 0;  // CBaseModelInfo::m_nRefCount
    }
    auto* txds = Ref<CPoolHeader*>(0xC8800C);  // CTxdStore::ms_pTxdPool: TxdDef +4 refs
    int slot = res - ModelCount();
    return !txds || slot < 0 || slot >= txds->size || Field<int16_t>(txds->objects + slot * 0xC, 4) != 0;
}
// nothing of it loaded: let go what is loaded and unused, else wait
bool Free(int res) {
    if (InUse(res)) return false;
    if (Info(res)[0x10] == 1) Call<0x4089A0>(res);  // CStreaming::RemoveModel
    return Info(res)[0x10] == 0;
}

void Point(Car& c, bool ours) {
    int res[2] = {c.model, c.txdRes};
    for (int k = 0; k < 2; ++k) {
        uint8_t* si = Info(res[k]);
        if (ours) {
            c.img[k] = si[7], c.pos[k] = Field<uint32_t>(si, 8), c.len[k] = Field<uint32_t>(si, 0xC), c.next[k] = Field<int16_t>(si, 4);
            c.prev[k] = -1;
            for (int r = 0, n = ResourceCount(); r < n; ++r)
                if (Field<int16_t>(Info(r), 4) == res[k]) {
                    c.prev[k] = r;
                    Field<int16_t>(Info(r), 4) = -1;
                    break;
                }
            si[7] = (uint8_t)g_slot, Field<uint32_t>(si, 8) = c.sector[k], Field<uint32_t>(si, 0xC) = c.size[k];
            Field<int16_t>(si, 4) = -1;
        } else {
            si[7] = c.img[k], Field<uint32_t>(si, 8) = c.pos[k], Field<uint32_t>(si, 0xC) = c.len[k];
            Field<int16_t>(si, 4) = c.next[k];
            if (c.prev[k] >= 0) Field<int16_t>(Info(c.prev[k]), 4) = (int16_t)res[k];
        }
    }
    c.in = ours;
    LOGI("Cars: %s %s", c.name.c_str(), ours ? "is the server's now" : "is the game's again");
}

bool ChannelsIdle() { return Ref<int32_t>(kChannels + 0x80) == 0 && Ref<int32_t>(kChannels + 0x98 + 0x80) == 0; }

// the streaming buffer big enough for our biggest file
bool BufferFits() {
    uint32_t have = Ref<uint32_t>(kBufferSize);
    if (g_needSectors <= have) return true;
    static const uint8_t kCmp[] = {0x3B, 0x15, 0xA8, 0x4C, 0x8E, 0x00};  // cmp edx, [ms_streamingBufferSize] at 0x40CCD9
    uint8_t* b0 = Ref<uint8_t*>(kBuffers);
    if (memcmp((const void*)0x40CCD9, kCmp, sizeof kCmp) || Ref<uint8_t*>(kBuffers + 4) != b0 + (size_t)have * kSector) {
        static bool told = false;
        if (!told) told = true, LOGW("Cars: the streaming buffer is not the game's own (another mod changed it): no car over %u KB", have * 2);
        return false;
    }
    if (!ChannelsIdle()) return false;
    uint32_t want = (g_needSectors + 63) & ~63u;
    auto* p = (uint8_t*)VirtualAlloc(nullptr, (size_t)want * kSector * 2, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!p) return false;
    Ref<uint8_t*>(kBuffers) = p, Ref<uint8_t*>(kBuffers + 4) = p + (size_t)want * kSector, Ref<uint32_t>(kBufferSize) = want;
    LOGI("Cars: streaming buffer %u -> %u KB a half (the old one is kept: freed while a read may use it, it would crash)", have * 2, want * 2);
    return true;
}

// our archive in our ms_files slot
bool OpenArchive(const std::wstring& path) {
    if (g_slot < 0) {
        for (int i = 0; i < 8; ++i)
            if (Ref<char>(kFiles + i * 0x30) == 0) {
                g_slot = i;
                break;
            }
        if (g_slot < 0) {
            LOGW("Cars: the game's archive list is full (8): no car replacers");
            return false;
        }
        strcpy((char*)(kFiles + g_slot * 0x30), "COOP-SERVER-CARS");
        Ref<bool>(kFiles + g_slot * 0x30 + 0x28) = true;  // m_bNotPlayerImg
    }
    int& h = g_handles[path];
    if (!h) {
        std::string ansi(path.size(), 0);
        WideCharToMultiByte(CP_ACP, 0, path.c_str(), -1, nullptr, 0, nullptr, nullptr);
        int n = WideCharToMultiByte(CP_ACP, 0, path.c_str(), (int)path.size(), ansi.data(), (int)ansi.size(), nullptr, nullptr);
        ansi.resize(n > 0 ? n : 0);
        h = Call<0x4067B0, int>(ansi.c_str(), 0);  // CdStreamOpen: the file's number << 24
        if (h <= 0 || (h & 0xFFFFFF)) {
            LOGE("Cars: the game did not open %s (%08X)", ansi.c_str(), h);
            g_handles.erase(path);
            return false;
        }
    }
    Ref<int>(kFiles + g_slot * 0x30 + 0x2C) = h;
    return true;
}

// ---- handling
int HandlingIndex(std::string id) {
    for (auto& ch : id) ch = (char)toupper((unsigned char)ch);
    for (int i = 0; i < kHandlingCars; ++i)
        if (!strncmp((const char*)(kHandlingNames + i * 14), id.c_str(), 14) && id.size() < 14) return i;
    return -1;
}
uint8_t* HandlingEntry(int i) { return (uint8_t*)(kHandling + 0x14 + i * 0xE0); }

void PutBackHandling() {
    for (auto& [i, bytes] : g_handlingKept) memcpy(HandlingEntry(i), bytes.data(), bytes.size());
    if (!g_handlingKept.empty()) LOGI("Cars: %zu handling lines are the game's again", g_handlingKept.size());
    g_handlingKept.clear();
}

void ReadHandling() {
    g_handlingPending = false;
    std::vector<uint8_t> bytes;
    if (!ReadFileBytes(g_handlingFile, bytes)) return;
    static const uint8_t kPush[] = {0x68, 0x64, 0xA9, 0x86, 0x00};  // push "HANDLING.CFG"
    if (memcmp((const void*)kHandlingFileArg, kPush, sizeof kPush)) {
        LOGW("Cars: the game's handling reader is not as expected (another mod changed it): handling.cfg left out");
        return;
    }
    std::string text, all(bytes.begin(), bytes.end());
    int lines = 0;
    for (std::string line : Split(all, '\n')) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        size_t s = line.find_first_not_of(" \t");
        if (s == std::string::npos) continue;
        line = line.substr(s);
        if (strchr(";!$%^#", line[0])) continue;  // notes; bikes', planes', boats' and their animations' lines
        std::string id = line.substr(0, line.find_first_of(" \t"));
        int i = HandlingIndex(id);
        if (i < 0) {
            LOGW("Cars: handling.cfg: the game has no car \"%s\"", id.c_str());
            continue;
        }
        if (!g_handlingKept.count(i)) g_handlingKept[i].assign(HandlingEntry(i), HandlingEntry(i) + 0xE0);
        text += line + "\r\n";
        ++lines;
    }
    if (!lines) return;
    text += ";the end\r\n";
    std::wstring tmp = Folder() + L"handling-now.cfg";
    if (!WriteFileBytes(tmp, text.data(), text.size(), false)) return;
    static char path[MAX_PATH];
    if (!WideCharToMultiByte(CP_ACP, 0, tmp.c_str(), -1, path, sizeof path, nullptr, nullptr)) return;
    mem::Put<uint32_t>(kHandlingFileArg + 1, (uint32_t)(uintptr_t)path);
    CallMethod<0x5BD830>((void*)kHandling);  // cHandlingDataMgr::LoadHandlingData
    mem::Put<uint32_t>(kHandlingFileArg + 1, 0x0086A964u);
    LOGI("Cars: %d handling lines of the server's", lines);
}

// ---- each half second: the cars that wait for their turn
void Step() {
    if (g_handlingPending && core::IsPlayerReady()) ReadHandling();
    bool waiting = false;
    for (Car& c : g_cars) {
        if (c.want == c.in) continue;
        if (c.want && !BufferFits()) {
            waiting = true;
            continue;
        }
        if (Free(c.model) && Free(c.txdRes)) Point(c, c.want);
        else waiting = true;
    }
    g_cars.erase(std::remove_if(g_cars.begin(), g_cars.end(), [](const Car& c) { return !c.want && !c.in; }), g_cars.end());
    if (g_nextSet && g_cars.empty()) {
        g_nextSet = false;
        if (!g_next.empty() && OpenArchive(g_nextImg)) g_cars = std::move(g_next);
        g_next.clear();
    }
    static uint64_t toldMs = 0;
    if (waiting && NowMs() - toldMs > 60000) {
        toldMs = NowMs();
        for (Car& c : g_cars)
            if (c.want != c.in) LOGI("Cars: %s waits until none of it is in use", c.name.c_str());
    }
}

class Cars : public Module {
public:
    const char* Name() const override { return "Cars"; }
    void OnPostProcess() override {
        if (g_cars.empty() && !g_nextSet && !g_handlingPending) return;
        if (core::IsRestarting() || NowMs() - g_lastMs < 500) return;
        g_lastMs = NowMs();
        Step();
    }
    static Cars& Instance() {
        static Cars m;
        return m;
    }
};
struct Reg {
    Reg() { core::RegisterModule(&Cars::Instance()); }
} g_reg;

// the archive of these cars' files: each from a sector of its own
std::vector<Car> Build(const std::vector<std::string>& names, std::wstring& img) {
    std::vector<Car> cars;
    std::vector<uint8_t> out;
    g_needSectors = 0;
    if (!ModelTablesKnown()) {
        LOGW("Cars: the game's model tables are not as expected: no car replacers");
        return cars;
    }
    for (auto& n : names) {
        if (n.size() < 9 || n.compare(n.size() - 4, 4, ".dff")) continue;
        std::string car = n.substr(5, n.size() - 9);  // "cars/" ... ".dff"
        int model = -1;
        Call<0x4C5940, void*>(car.c_str(), &model);  // CModelInfo::GetModelInfo by name
        if (model < 0 || !IsVehicleModel(model)) {
            LOGW("Cars: the game has no car \"%s\": its files are left out", car.c_str());
            continue;
        }
        std::vector<uint8_t> dff, txd;
        if (!ReadFileBytes(Folder() + Utf8ToWide(car) + L".dff", dff) || !ReadFileBytes(Folder() + Utf8ToWide(car) + L".txd", txd)) continue;
        const char* bad = CheckDff(dff);
        if (!bad) bad = CheckTxd(txd);
        if (bad) {
            LOGW("Cars: %s left out: %s", car.c_str(), bad);
            continue;
        }
        Car c;
        c.name = car, c.model = model, c.txdRes = ModelCount() + Field<int16_t>(ModelInfoOf(model), 0xA);
        std::vector<uint8_t>* files[2] = {&dff, &txd};
        for (int k = 0; k < 2; ++k) {
            c.sector[k] = (uint32_t)(out.size() / kSector);
            c.size[k] = (uint32_t)((files[k]->size() + kSector - 1) / kSector);
            out.insert(out.end(), files[k]->begin(), files[k]->end());
            out.resize((size_t)(c.sector[k] + c.size[k]) * kSector, 0);
            g_needSectors = std::max(g_needSectors, c.size[k]);
        }
        cars.push_back(c);
    }
    if (cars.empty()) return cars;
    img = Folder() + Utf8ToWide(Format("cars-%08X.img", Crc32(out.data(), out.size())));
    std::vector<uint8_t> have;
    if (!g_handles.count(img) && !(ReadFileBytes(img, have) && have == out) && !WriteFileBytes(img, out.data(), out.size(), false)) {
        LOGE("Cars: could not write the archive");
        cars.clear();
        return cars;
    }
    // the other sets' archives, unless the game has them open
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((Folder() + L"cars-*.img").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::wstring p = Folder() + fd.cFileName;
            if (p != img && !g_handles.count(p)) DeleteFileW(p.c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return cars;
}
}  // namespace

void Use(const std::vector<std::string>& names) {
    CreateDirectoryW(Folder().c_str(), nullptr);
    for (Car& c : g_cars) c.want = false;
    PutBackHandling();
    g_handlingPending = false;
    g_next = Build(names, g_nextImg);
    g_nextSet = true;
    for (auto& n : names)
        if (n == "cars/handling.cfg") g_handlingFile = Folder() + L"handling.cfg", g_handlingPending = true;
    if (!g_next.empty()) LOGI("Cars: %zu cars of the server's to put in", g_next.size());
}

bool Busy() { return !g_cars.empty() || g_nextSet; }

}  // namespace coop::cars
