// The host's own sounds (Sounds.h), the players' wish (19.12): the replaced cars sound like themselves.
//  * The game keeps its effects in banks (audio\SFX): one is read whole into a slot of the sound memory, and a sound is
//    played from the slot by its place in the bank. CAEMP3BankLoader finds a bank by its number in a table (BankLkup.dat:
//    +4, 12 bytes each: the file's number, offset, size; +0xE the count) and the file by its number in another (+0x20,
//    CdStream handles). Both are copied once into bigger ones of ours, so that banks of ours can be added to them.
//  * A car's engine is two banks: the one for the player's own car (accelerating, cruising, letting go) and the one for
//    everybody's (revving, idling), named by the model's line of the vehicles' sound table (0x860AF0, 36 bytes a model).
//    Up to a dozen cars share a bank, so a car with sounds of its own gets banks of its own: copies of the game's with
//    the server's sounds in place of theirs. A car that stands in the world keeps the sounds it was made with (the
//    vehicle copies its line when it is made); the next one has the new.
//  * Any other sound: the bank's entry in the table points at our copy of the bank, and the slots that hold the bank now
//    read it again (guns and collisions are read once, when the game starts).
//  * A slot is as big as the game's biggest bank for it, and nothing in the game checks: before a bank is read
//    (LoadSoundBank, 0x4E0670) its slot is moved to bigger memory if it does not fit. The old memory stays: a looped
//    sound that plays reads it once more (CAEStaticChannel::Service).
//  * Changed only while the loader reads nothing: a bank on its way would land under the new size.
//  * Our banks stay in the tables after the session (cars made in it may still ask for them); the model's line and the
//    game's own banks are put back at once.
#include "features/server-content/Sounds.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>

#include "common/lib/log/Log.h"
#include "common/lib/util/Util.h"
#include "features/server-content/ServerContent.h"
#include "features/server-content/SoundBank.h"
#include "shared/config/Config.h"
#include "shared/game/Game.h"
#include "shared/lib/core/Core.h"
#include "shared/lib/memory/Memory.h"

namespace coop::sounds {
namespace {
using namespace game;

constexpr uint32_t kSector = 2048;
constexpr uintptr_t kHardware = 0xB5F8B8;      // AEAudioHardware: +1 effects loading off, +0xD98 its bank loader
constexpr uintptr_t kVehicleTable = 0x860AF0;  // gVehicleAudioSettings, from model 400 on: +0 type, +2 player's bank, +4 everybody's
constexpr int kFirstCar = 400, kCars = 212;
constexpr size_t kSlotSize = 0x12D4;              // a slot: +0 offset, +4 size, +0x10 its bank, +0x12 its sounds
constexpr int kMoreBanks = 1200, kMorePaks = 16;  // what our tables have over the game's
constexpr uint32_t kMaxBank = 24u << 20;

struct Lookup {
    uint8_t pak, pad[3];
    uint32_t offset, size;
};
static_assert(sizeof(Lookup) == 12);

uint8_t* Loader() {
    auto* l = Ref<uint8_t*>(kHardware + 0xD98);
    return l && l[0x14] ? l : nullptr;  // +0x14: its tables are read
}
Lookup* Banks(uint8_t* l) { return Field<Lookup*>(l, 4); }
int16_t& BankCount(uint8_t* l) { return Field<int16_t>(l, 0xE); }
uint8_t* Slot(uint8_t* l, int i) { return Field<uint8_t*>(l, 0) + (size_t)i * kSlotSize; }
int SlotCount(uint8_t* l) { return Field<int16_t>(l, 0xC); }

std::wstring Folder() { return Cfg().coopDir + L"server-sounds\\"; }

// ---- the tables, with room for ours
int g_gameBanks = 0, g_gamePaks = 0, g_paks = 0;
std::vector<Lookup> g_gameLookup;  // the game's own entries
std::vector<std::string> g_pakNames;
bool g_hooked = false;

bool Tables(uint8_t* l) {
    if (g_gameBanks) return true;
    static const uint8_t kTable[] = {0x8D, 0x34, 0xB5, 0xF0, 0x0A, 0x86, 0x00};  // lea esi, [esi*4 + table] at 0x4F77CA
    if (!g_hooked || memcmp((const void*)0x4F77CA, kTable, sizeof kTable)) {
        LOGW("Sounds: the game's sound code is not as expected (another mod changed it): no sounds of the server's");
        return false;
    }
    std::vector<uint8_t> names;
    int banks = BankCount(l), paks = Field<int16_t>(l, 0x10);
    if (banks <= 0 || paks <= 0 || paks > 64 || !ReadFileBytes(servercontent::GameDir() + L"audio\\CONFIG\\PakFiles.dat", names) ||
        names.size() < (size_t)paks * 52) {
        LOGW("Sounds: the game's sound tables are not as expected: no sounds of the server's");
        return false;
    }
    // the game frees these with its own free when it closes: from its own malloc
    auto* lookup = Call<0x82119A, Lookup*>((uint32_t)((banks + kMoreBanks) * sizeof(Lookup)));
    auto* handles = Call<0x82119A, int*>((uint32_t)((paks + kMorePaks) * sizeof(int)));
    if (!lookup || !handles) return false;
    memset((void*)lookup, 0, (banks + kMoreBanks) * sizeof(Lookup));
    memset(handles, 0, (paks + kMorePaks) * sizeof(int));
    memcpy((void*)lookup, Banks(l), banks * sizeof(Lookup));
    memcpy(handles, Field<int*>(l, 0x20), paks * sizeof(int));
    g_gameLookup.assign(lookup, lookup + banks);
    for (int i = 0; i < paks; ++i) {
        const char* n = (const char*)&names[(size_t)i * 52];
        g_pakNames.emplace_back(n, strnlen(n, 52));
    }
    Field<Lookup*>(l, 4) = lookup;  // the old ones are left as they are: small
    Field<int*>(l, 0x20) = handles;
    g_gameBanks = banks, g_gamePaks = g_paks = paks;
    return true;
}

// ---- a bank's slot, big enough for it
using LoadBank_t = void(__fastcall*)(uint8_t*, void*, int, int);
LoadBank_t g_origLoadBank = nullptr;

bool Fit(uint8_t* l, int slot, uint32_t size) {
    uint8_t* s = Slot(l, slot);
    uint32_t have = Field<uint32_t>(s, 4);
    if (size <= have) return true;
    uint32_t want = (size + 0xFFFF) & ~0xFFFFu;
    auto* p = (uint8_t*)VirtualAlloc(nullptr, want, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!p) return false;
    auto* base = Field<uint8_t*>(l, 0x1C);
    memcpy(p, base + Field<uint32_t>(s, 0), have);
    Field<uint32_t>(s, 0) = (uint32_t)(p - base);  // counted from the sound memory's start, wherever it is
    Field<uint32_t>(s, 4) = want;
    LOGI("Sounds: slot %d %u -> %u KB", slot, have / 1024, want / 1024);
    return true;
}

void __fastcall HookLoadBank(uint8_t* l, void* edx, int bank, int slot) {
    int b = (uint16_t)bank, s = (int16_t)slot;
    if (g_gameBanks && l == Loader() && b < BankCount(l) && s >= 0 && s < SlotCount(l) && !Fit(l, s, Banks(l)[b].size)) return;
    g_origLoadBank(l, edx, bank, slot);
}

// ---- the server's sets
struct CarSound {
    int model;
    int16_t player = -1, all = -1;  // our banks, -1: the game's
};
struct Set {
    std::vector<CarSound> cars;
    std::map<int, Lookup> banks;  // the game's banks with sounds of ours in them
};
std::map<std::wstring, Set> g_sets;  // by archive: what was once put in stays in the tables
Set g_next;                          // to put in
bool g_pending = false;
std::map<int, std::pair<int16_t, int16_t>> g_carsKept;  // the models' own banks, while ours are in
std::vector<int> g_banksIn;                             // the game's banks that are ours now

// a car's five sounds: which bank, which place in it
struct Role {
    const char* name;
    bool player;
    int at;
};
constexpr Role kRoles[] = {{"accel", true, 0}, {"cruise", true, 1}, {"decel", true, 2}, {"rev", false, 0}, {"idle", false, 1}};

// the game's bank of a model
int16_t CarBank(int model, bool player) {
    if (auto it = g_carsKept.find(model); it != g_carsKept.end()) return player ? it->second.first : it->second.second;
    return mem::Get<int16_t>(kVehicleTable + (model - kFirstCar) * 36 + (player ? 2 : 4));
}

bool GameBank(int bank, std::vector<soundbank::Sound>& out) {
    const Lookup& k = g_gameLookup[bank];
    if (k.pak >= g_pakNames.size() || k.size > kMaxBank) return false;
    FILE* f = _wfopen((servercontent::GameDir() + L"audio\\SFX\\" + Utf8ToWide(g_pakNames[k.pak])).c_str(), L"rb");
    if (!f) return false;
    std::vector<uint8_t> bytes(soundbank::kHeader + k.size);
    bool ok = !fseek(f, (long)k.offset, SEEK_SET) && fread(bytes.data(), 1, bytes.size(), f) == bytes.size();
    fclose(f);
    return ok && soundbank::Read(bytes, out);
}

// "genrl_137_001": the game's effects file, the bank in it and the sound in that, counted from 1 as the sound tools do
bool ParseBankName(const std::string& n, int& bank, int& sound) {
    for (const char* pak : {"feet", "genrl"}) {
        size_t len = strlen(pak);
        int b = 0, s = 0, used = 0;
        if (n.compare(0, len, pak) || sscanf(n.c_str() + len, "_%d_%d%n", &b, &s, &used) != 2 || len + used != n.size()) continue;
        for (int i = 0; i < g_gameBanks; ++i) {
            if (g_gameLookup[i].pak >= g_pakNames.size() || ToLower(g_pakNames[g_gameLookup[i].pak]) != pak) continue;
            bank = i + b - 1, sound = s - 1;
            return b > 0 && s > 0 && bank < g_gameBanks && g_gameLookup[bank].pak == g_gameLookup[i].pak;
        }
    }
    return false;
}

struct Built {
    int bank;     // the game's bank it takes the place of, or -1: a car's new one
    int car;      // the car's place in the list
    bool player;  // which of its two
    std::vector<uint8_t> bytes;
};

// "infernus-idle": the model and the sound's place
bool ParseCarName(const std::string& file, int& model, int& role) {
    size_t dash = file.rfind('-');
    if (dash == std::string::npos) return false;
    for (int i = 0; i < (int)std::size(kRoles); ++i)
        if (file.compare(dash + 1, std::string::npos, kRoles[i].name) == 0) role = i;
    if (role < 0) return false;
    Call<0x4C5940, void*>(file.substr(0, dash).c_str(), &model);  // CModelInfo::GetModelInfo by name
    return model >= kFirstCar && model < kFirstCar + kCars && IsVehicleModel(model);
}

// the server's files as banks: the game's that change, and the cars' own
std::vector<Built> MakeBanks(const std::vector<std::string>& names, std::vector<CarSound>& list) {
    std::map<int, std::vector<soundbank::Sound>> banks;   // the game's, with the server's sounds
    std::map<int, std::map<int, soundbank::Sound>> cars;  // a model's, by role
    for (auto& n : names) {
        std::string file = n.substr(7, n.size() - 11);  // "sounds/" ... ".wav"
        int bank = -1, at = -1, model = -1, role = -1;
        bool isBank = ParseBankName(file, bank, at);
        if (!isBank && !ParseCarName(file, model, role)) {
            LOGW("Sounds: %s.wav is no sound of the game's: a car's is infernus-idle, -rev, -accel, -cruise or -decel, another genrl_137_001",
                 file.c_str());
            continue;
        }
        if (!isBank) {
            int from = CarBank(model, kRoles[role].player);
            if (mem::Get<uint8_t>(kVehicleTable + (model - kFirstCar) * 36) > 1 || from < 0 || from >= g_gameBanks) {
                LOGW("Sounds: %s.wav: that vehicle's engine is not made of these sounds (cars' and motorbikes' are)", file.c_str());
                continue;
            }
        }
        std::vector<uint8_t> bytes;
        soundbank::Sound wav;
        if (!ReadFileBytes(Folder() + Utf8ToWide(file) + L".wav", bytes)) continue;
        if (const char* bad = soundbank::ReadWav(bytes, wav)) {
            LOGW("Sounds: %s.wav left out: %s", file.c_str(), bad);
            continue;
        }
        if (!isBank) {
            cars[model][role] = std::move(wav);
            continue;
        }
        std::vector<soundbank::Sound> sounds;
        if (auto it = banks.find(bank); it != banks.end()) sounds = it->second;
        else if (!GameBank(bank, sounds)) {
            LOGW("Sounds: %s.wav left out: the game's bank cannot be read", file.c_str());
            continue;
        }
        if (at >= (int)sounds.size()) {
            LOGW("Sounds: %s.wav left out: that bank has %zu sounds", file.c_str(), sounds.size());
            continue;
        }
        soundbank::PutInPlace(sounds[at], std::move(wav));
        banks[bank] = std::move(sounds);
    }
    std::vector<Built> built;
    for (auto& [bank, sounds] : banks) built.push_back({bank, -1, false, soundbank::Write(sounds)});
    for (auto& [model, sounds] : cars) {
        list.push_back({model});
        for (bool player : {true, false}) {
            bool any = false;
            for (auto& [role, wav] : sounds) any |= kRoles[role].player == player;
            if (!any) continue;
            std::vector<soundbank::Sound> copy;
            int from = CarBank(model, player);
            if (auto it = banks.find(from); it != banks.end()) copy = it->second;
            else if (!GameBank(from, copy)) continue;
            for (auto& [role, wav] : sounds)
                if (kRoles[role].player == player && kRoles[role].at < (int)copy.size()) soundbank::PutInPlace(copy[kRoles[role].at], wav);
            built.push_back({-1, (int)list.size() - 1, player, soundbank::Write(copy)});
        }
    }
    built.erase(std::remove_if(built.begin(), built.end(), [](const Built& b) {
        if (b.bytes.size() <= kMaxBank) return false;
        LOGW("Sounds: a bank of %zu KB is too big, left out", b.bytes.size() / 1024);
        return true;
    }), built.end());
    return built;
}

void DropOldArchives() {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((Folder() + L"sounds-*.pak").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        std::wstring p = Folder() + fd.cFileName;
        if (!g_sets.count(p)) DeleteFileW(p.c_str());  // the game has this run's open
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

Set Build(const std::vector<std::string>& names) {
    uint8_t* l = Loader();
    if (names.empty() || !l || !ModelTablesKnown() || !Tables(l)) return {};
    std::vector<CarSound> list;
    std::vector<Built> built = MakeBanks(names, list);
    if (built.empty()) return {};
    // the archive: each bank from a sector of its own, with room after it for what the game reads past it
    std::vector<uint8_t> out;
    std::vector<uint32_t> at;
    uint32_t key = 0;
    for (auto& b : built) {
        at.push_back((uint32_t)out.size());
        out.insert(out.end(), b.bytes.begin(), b.bytes.end());
        out.resize((out.size() + kSector - 1) / kSector * kSector + 4 * kSector, 0);
        int32_t what[3] = {b.bank, b.car < 0 ? -1 : list[b.car].model, b.player};  // the same samples for another car: another set
        key = key * 31 + Crc32(what, sizeof what);
    }
    std::wstring path = Folder() + Utf8ToWide(Format("sounds-%08X-%08X.pak", Crc32(out.data(), out.size()), key));
    if (auto it = g_sets.find(path); it != g_sets.end()) return it->second;
    int news = (int)std::count_if(built.begin(), built.end(), [](const Built& b) { return b.bank < 0; });
    if (g_paks >= g_gamePaks + kMorePaks || BankCount(l) + news > g_gameBanks + kMoreBanks) {
        LOGW("Sounds: too many servers' sounds in one run of the game: start it again for these");
        return {};
    }
    DropOldArchives();
    if (!WriteFileBytes(path, out.data(), out.size(), false)) {
        LOGE("Sounds: could not write the archive");
        return {};
    }
    char ansi[MAX_PATH];
    if (!WideCharToMultiByte(CP_ACP, 0, path.c_str(), -1, ansi, sizeof ansi, nullptr, nullptr)) return {};
    int handle = Call<0x4067B0, int>((const char*)ansi, 0);  // CdStreamOpen: the file's number << 24
    if (handle <= 0 || (handle & 0xFFFFFF)) {
        LOGE("Sounds: the game did not open %s (%08X)", ansi, handle);
        return {};
    }
    Field<int*>(l, 0x20)[g_paks] = handle;
    Set set;
    for (size_t i = 0; i < built.size(); ++i) {
        const Built& b = built[i];
        Lookup k{(uint8_t)g_paks, {}, at[i], (uint32_t)(b.bytes.size() - soundbank::kHeader)};
        if (b.bank >= 0) {
            set.banks[b.bank] = k;
            continue;
        }
        int16_t id = BankCount(l);
        Banks(l)[id] = k;
        BankCount(l) = (int16_t)(id + 1);
        (b.player ? list[b.car].player : list[b.car].all) = id;
    }
    for (auto& c : list)
        if (c.player >= 0 || c.all >= 0) set.cars.push_back(c);
    ++g_paks;
    g_sets[path] = set;
    return set;
}

// ---- in and out
void SetCarBanks(int model, int16_t player, int16_t all) {
    uintptr_t e = kVehicleTable + (model - kFirstCar) * 36;
    mem::Put<int16_t>(e + 2, player);
    mem::Put<int16_t>(e + 4, all);
}

void Apply(uint8_t* l) {
    std::vector<int> changed = g_banksIn;
    for (auto& [model, b] : g_carsKept) SetCarBanks(model, b.first, b.second);
    for (int b : g_banksIn) Banks(l)[b] = g_gameLookup[b];
    if (!g_carsKept.empty() || !g_banksIn.empty())
        LOGI("Sounds: %zu cars' engines and %zu banks are the game's again", g_carsKept.size(), g_banksIn.size());
    g_carsKept.clear(), g_banksIn.clear();
    for (auto& c : g_next.cars) {
        int16_t player = CarBank(c.model, true), all = CarBank(c.model, false);
        g_carsKept[c.model] = {player, all};
        SetCarBanks(c.model, c.player >= 0 ? c.player : player, c.all >= 0 ? c.all : all);
    }
    for (auto& [bank, k] : g_next.banks) {
        Banks(l)[bank] = k;
        g_banksIn.push_back(bank);
        changed.push_back(bank);
    }
    for (int i = 0; i < SlotCount(l); ++i) {  // the slots that hold one of them: emptied and read anew
        int16_t b = Field<int16_t>(Slot(l, i), 0x10);
        if (b < 0 || std::find(changed.begin(), changed.end(), (int)b) == changed.end()) continue;
        Field<int16_t>(Slot(l, i), 0x10) = -1;
        HookLoadBank(l, nullptr, b, i);
    }
    if (!g_next.cars.empty() || !g_next.banks.empty())
        LOGI("Sounds: %zu cars' engines and %zu banks are the server's now", g_next.cars.size(), g_next.banks.size());
    g_next = {};
}

class Sounds : public Module {
public:
    const char* Name() const override { return "Sounds"; }
    void OnInstallHooks() override { g_hooked = mem::HookFn(0x4E0670, &HookLoadBank, &g_origLoadBank, "CAEMP3BankLoader::LoadSoundBank"); }
    void OnPostProcess() override {
        if (!g_pending) return;
        uint8_t* l = Loader();
        // +0x666: banks on their way; AEAudioHardware +1: the game has the effects' loading off
        if (!l || Field<int16_t>(l, 0x666) != 0 || Ref<uint8_t>(kHardware + 1)) return;
        g_pending = false;
        Apply(l);
    }
    static Sounds& Instance() {
        static Sounds m;
        return m;
    }
};
struct Reg {
    Reg() { core::RegisterModule(&Sounds::Instance()); }
} g_reg;
}  // namespace

void Use(const std::vector<std::string>& names) {
    g_next = Build(names);
    g_pending = !g_next.cars.empty() || !g_next.banks.empty() || !g_carsKept.empty() || !g_banksIn.empty();
}

}  // namespace coop::sounds
