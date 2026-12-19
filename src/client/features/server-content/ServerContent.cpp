// The host's shared content (ServerContent.h), a players' wish (19.12): what one player has, every player gets on
// joining, as Source games send a server's custom content.
//  * The server reads coop\server-content\ (skins\: a .dff with a .txd of one name; scripts\: CLEO scripts and the .ini
//    files they read) and lists the files in each Welcome, with their sizes and checksums. This game keeps them in the
//    mod's own folders: skins in coop\skinpacks\server-skins\, scripts in coop\server-scripts\. What is there and not
//    on the list is another server's and goes, what is there with the same size and checksum stays, the rest is asked
//    for (C_CONTENT_WANT). The host's own game takes them the same way from its own server.
//  * Only a file of those kinds with a plain name and a bounded size is asked for or written (proto::ContentNameOk); a
//    file comes whole and checked (Session: S_CONTENT_*), and the skin pack's check (OwnSkins) stands before the game
//    reads a skin.
//  * A script is code: it runs only once the player allowed it (Y in the middle of the screen; kept by its checksum in
//    coop\server-scripts\allowed.txt), only while this game is on that server, and only with CLEO 5 (installed by
//    update-coop.bat): SA:COOP starts it through CLEO's own exports (CLEO_CreateCustomScript, from its full path: it is
//    never put into the cleo folder, so it does not run in a game of one's own) and ends it on leaving. A script's .ini
//    goes into the cleo folder, where scripts read theirs ("cleo\handling.ini": CLEO 5 takes "cleo\" as its own
//    folder), unless a file of that name there is not one this mod put there.
//  * Off with coop.ini [connect] download_skins = 0: nothing is asked, those skins show as anyone without them sees
//    them, and no script runs.
#include "features/server-content/ServerContent.h"

#include <windows.h>

#include <algorithm>
#include <map>
#include <set>
#include <vector>

#include "common/api/protocol/Protocol.h"
#include "common/lib/buffer/Buffer.h"
#include "common/lib/log/Log.h"
#include "common/lib/util/Util.h"
#include "entities/skin/OwnSkins.h"
#include "shared/api/net-session/Session.h"
#include "shared/config/Config.h"
#include "shared/lib/core/Core.h"
#include "shared/ui/chat/Chat.h"
#include "shared/ui/input/Input.h"

namespace coop::servercontent {
namespace {
using namespace proto;

constexpr uint64_t kAnswerAfterMs = 1000;  // a question's first second: a key already down is no answer
constexpr DWORD kCleoMinVersion = 0x05000300;  // CLEO 5.0.3: FabX's drift script needs its memory commands

std::wstring GameDir() {
    std::wstring d = Cfg().coopDir;  // the game's folder is the one coop is in
    if (!d.empty() && d.back() == L'\\') d.pop_back();
    size_t slash = d.find_last_of(L'\\');
    return slash == std::wstring::npos ? L".\\" : d.substr(0, slash + 1);
}
std::wstring SkinsFolder() { return Cfg().coopDir + L"skinpacks\\server-skins\\"; }
std::wstring ScriptsFolder() { return Cfg().coopDir + L"server-scripts\\"; }
std::wstring CleoFolder() { return GameDir() + L"cleo\\"; }

bool IsSkin(const std::string& name) { return name.compare(0, 6, "skins/") == 0; }
std::string FileOf(const std::string& name) { return name.substr(name.find('/') + 1); }
std::wstring PathOf(const std::string& name) { return (IsSkin(name) ? SkinsFolder() : ScriptsFolder()) + Utf8ToWide(FileOf(name)); }
bool EndsWith(const std::string& s, const char* tail) {
    size_t n = strlen(tail);
    return s.size() >= n && s.compare(s.size() - n, n, tail) == 0;
}

std::set<uint8_t> g_wanted;        // asked for, not in yet
uint64_t g_total = 0, g_done = 0;  // their bytes
size_t g_files = 0;                // how many were asked for

// ---- scripts
struct Script {
    std::string name;  // "scripts/fabx drift.cs"
    uint32_t crc = 0, size = 0;
    int answer = 0;      // 0 not asked yet, 1 allowed, -1 refused
    void* thread = nullptr;  // CLEO's CRunningScript while it runs
};
std::vector<Script> g_scripts;  // this server's, once its files are in
uint64_t g_shownSince = 0, g_shownMs = 0;
std::string g_shownName;
uint64_t g_lastCheckMs = 0;
bool g_cleoTold = false;

struct Cleo {
    HMODULE module = nullptr;
    DWORD(WINAPI* version)() = nullptr;
    void*(WINAPI* create)(void*, const char*, int) = nullptr;
    void(WINAPI* terminate)(void*) = nullptr;
    BOOL(WINAPI* valid)(void*) = nullptr;
    bool Ok() const { return create && terminate && valid && version && version() >= kCleoMinVersion; }
};
Cleo LoadCleo() {
    Cleo c;
    c.module = GetModuleHandleW(L"cleo.asi");
    if (!c.module) return c;
    c.version = (DWORD(WINAPI*)())GetProcAddress(c.module, "_CLEO_GetVersion@0");
    c.create = (void*(WINAPI*)(void*, const char*, int))GetProcAddress(c.module, "_CLEO_CreateCustomScript@12");
    c.terminate = (void(WINAPI*)(void*))GetProcAddress(c.module, "_CLEO_TerminateScript@4");
    c.valid = (BOOL(WINAPI*)(void*))GetProcAddress(c.module, "_CLEO_IsValidScriptPtr@4");
    return c;
}

std::wstring AllowedFile() { return ScriptsFolder() + L"allowed.txt"; }
std::wstring PlacedFile() { return ScriptsFolder() + L"placed.txt"; }  // the .ini files this mod put into the cleo folder

std::set<std::string> ReadLines(const std::wstring& path) {
    std::vector<uint8_t> bytes;
    std::set<std::string> lines;
    if (!ReadFileBytes(path, bytes)) return lines;
    for (std::string line : Split(std::string(bytes.begin(), bytes.end()), '\n')) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (!line.empty()) lines.insert(line);
    }
    return lines;
}
void AddLine(const std::wstring& path, const std::string& line) {
    std::set<std::string> lines = ReadLines(path);
    lines.insert(line);
    std::string text;
    for (auto& l : lines) text += l + "\r\n";
    WriteFileBytes(path, text.data(), text.size(), false);
}
std::string AllowKey(const Script& s) { return Format("%08X %s", s.crc, s.name.c_str()); }

// a script's .ini into the cleo folder, unless one of that name there is the player's own
void PlaceIni(const std::string& name) {
    std::wstring file = Utf8ToWide(FileOf(name)), dst = CleoFolder() + file;
    std::string placed = ToLower(FileOf(name));
    if (GetFileAttributesW(dst.c_str()) != INVALID_FILE_ATTRIBUTES && !ReadLines(PlacedFile()).count(placed)) {
        LOGW("server-content: cleo\\%s is the player's own, the server's is not put there", FileOf(name).c_str());
        return;
    }
    std::vector<uint8_t> bytes;
    if (!ReadFileBytes(PathOf(name), bytes) || !WriteFileBytes(dst, bytes.data(), bytes.size(), false)) return;
    AddLine(PlacedFile(), placed);
}

void StopScripts() {
    Cleo cleo = LoadCleo();
    for (Script& s : g_scripts) {
        if (s.thread && cleo.valid && cleo.valid(s.thread)) {
            cleo.terminate(s.thread);
            LOGI("server-content: script %s ended", s.name.c_str());
        }
        s.thread = nullptr;
    }
}

// what the server's list holds: its scripts, and their .ini files where the scripts read them
void SetUpScripts() {
    StopScripts();
    g_scripts.clear();
    if (!Cfg().downloadSkins) return;
    std::set<std::string> allowed = ReadLines(AllowedFile());
    for (auto& f : Net().Content()) {
        if (IsSkin(f.name)) continue;
        if (EndsWith(f.name, ".ini")) PlaceIni(f.name);
        else if (EndsWith(f.name, ".cs")) {
            Script s{f.name, f.crc, f.size};
            if (allowed.count(AllowKey(s))) s.answer = 1;
            g_scripts.push_back(s);
        }
    }
}

// what the folders have that the list does not: another server's, or an older version of one
void DropOthers(const std::vector<Welcome::ContentFile>& list) {
    for (const char* dir : {"skins/", "scripts/"}) {
        std::wstring folder = IsSkin(dir) ? SkinsFolder() : ScriptsFolder();
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((folder + L"*").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            std::string name = dir + ToLower(WideToUtf8(fd.cFileName));
            bool listed = std::any_of(list.begin(), list.end(), [&](const Welcome::ContentFile& f) { return f.name == name; });
            if (!listed && ContentNameOk(name)) DeleteFileW((folder + fd.cFileName).c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
}

bool Have(const Welcome::ContentFile& f) {
    std::vector<uint8_t> bytes;
    return ReadFileBytes(PathOf(f.name), bytes) && bytes.size() == f.size && Crc32(bytes.data(), bytes.size()) == f.crc;
}

void Finished() {
    skin::OwnNames(true);  // the pack's skins anew: the F4 window and the other players' looks find them
    SetUpScripts();
    if (g_files)
        ui::TheChat().AddSystem(Format(TR("Файлы сервера загружены: %zu (%llu КБ).", "The server's files are downloaded: %zu (%llu KB)."),
                                       g_files, (unsigned long long)(g_total / 1024)));
}

void OnFile(uint8_t at, const std::vector<uint8_t>& bytes) {
    const auto& list = Net().Content();
    if (at >= list.size() || !g_wanted.erase(at)) return;
    const auto& f = list[at];
    if (!WriteFileBytes(PathOf(f.name), bytes.data(), bytes.size(), false)) LOGE("server-content: could not write %s", f.name.c_str());
    else LOGI("server-content: %s downloaded (%zu bytes)", f.name.c_str(), bytes.size());
    g_done += f.size;
    if (g_wanted.empty()) Finished();
}

// the first script of this server the player has not answered for
Script* Unanswered() {
    for (Script& s : g_scripts)
        if (s.answer == 0) return &s;
    return nullptr;
}

class ServerContent : public Module {
public:
    const char* Name() const override { return "ServerContent"; }
    void OnSessionEnd() override {
        StopScripts();
        g_scripts.clear();
        g_wanted.clear();
    }
    // the allowed scripts run while the game does: started once it is up, again after a load ended them
    void OnPostProcess() override {
        if (!Net().Online() || g_scripts.empty() || !core::IsPlayerReady() || core::IsRestarting()) return;
        uint64_t now = NowMs();
        if (now - g_lastCheckMs < 1000) return;
        g_lastCheckMs = now;
        if (std::none_of(g_scripts.begin(), g_scripts.end(), [](const Script& s) { return s.answer == 1; })) return;
        Cleo cleo = LoadCleo();
        if (!cleo.Ok()) {
            if (!g_cleoTold) {
                g_cleoTold = true;
                ui::TheChat().AddError(cleo.module ? TR("Скриптам сервера нужен CLEO 5.0.3 или новее.", "The server's scripts need CLEO 5.0.3 or newer.")
                                                   : TR("Скриптам сервера нужен CLEO. Закройте игру и запустите update-coop.bat: он его установит.",
                                                        "The server's scripts need CLEO. Close the game and run update-coop.bat: it installs it."));
            }
            return;
        }
        for (Script& s : g_scripts) {
            if (s.answer != 1 || (s.thread && cleo.valid(s.thread))) continue;
            std::string path = WideToUtf8(PathOf(s.name));  // CLEO takes the ANSI path: the game's folder is of plain letters
            s.thread = cleo.create(nullptr, path.c_str(), 0);
            if (s.thread) LOGI("server-content: script %s started", s.name.c_str());
            else {
                LOGE("server-content: CLEO did not start %s", s.name.c_str());
                s.answer = -1;  // not tried every second
            }
        }
    }
    static ServerContent& Instance() {
        static ServerContent m;
        return m;
    }
};

struct Reg {
    Reg() { core::RegisterModule(&ServerContent::Instance()); }
} g_reg;
}  // namespace

void Request() {
    g_wanted.clear();
    g_total = g_done = 0, g_files = 0;
    g_cleoTold = false;
    const auto& list = Net().Content();
    Net().onContentFile = OnFile;
    CreateDirectoryW((Cfg().coopDir + L"skinpacks\\").c_str(), nullptr);
    CreateDirectoryW(SkinsFolder().c_str(), nullptr);
    CreateDirectoryW(ScriptsFolder().c_str(), nullptr);
    DropOthers(list);
    if (!list.empty() && !Cfg().downloadSkins) {
        ui::TheChat().AddSystem(TR("У сервера есть свои файлы, но их загрузка выключена (download_skins в coop.ini).",
                                   "The server shares files, but downloading them is off (download_skins in coop.ini)."));
        Finished();
        return;
    }
    std::vector<uint8_t> want;
    uint64_t total = 0;
    for (size_t i = 0; i < list.size(); ++i) {
        if (Have(list[i])) continue;
        if (total + list[i].size > kContentMaxTotal) break;
        total += list[i].size;
        want.push_back((uint8_t)i);
    }
    if (want.empty()) {
        if (!list.empty()) LOGI("server-content: all %zu files are here already", list.size());
        Finished();
        return;
    }
    Writer w(C_CONTENT_WANT);
    w.U8((uint8_t)want.size());
    for (uint8_t i : want) w.U8(i), g_wanted.insert(i);
    g_total = total, g_files = want.size();
    Net().Send(CH_BULK, w);
    LOGI("server-content: asking for %zu of %zu files (%llu bytes)", want.size(), list.size(), (unsigned long long)total);
}

bool Downloading() { return !g_wanted.empty() && Net().Online(); }

std::string StatusText() {
    uint64_t now = g_done + (Net().ContentAt() >= 0 ? Net().ContentRecv() : 0);
    size_t at = std::min(g_files, g_files - g_wanted.size() + 1);
    return Format(TR("Загружаем файлы сервера: %zu из %zu, %llu / %llu КБ", "Downloading the server's files: %zu of %zu, %llu / %llu KB"), at,
                  g_files, (unsigned long long)(now / 1024), (unsigned long long)((g_total + 1023) / 1024));
}

std::string Text(std::string& hint) {
    Script* s = Net().Online() && core::IsPlayerReady() ? Unanswered() : nullptr;
    if (!s) return "";
    uint64_t now = NowMs();
    if (g_shownName != s->name || now - g_shownMs > 250) g_shownSince = now;  // its first second starts again
    g_shownName = s->name, g_shownMs = now;
    hint = ui::AnswerHint(TR("разрешить", "allow"), TR("нет", "no"));
    return Format(TR("Сервер хочет запустить скрипт CLEO «%s» (%u КБ)", "The server wants to run the CLEO script \"%s\" (%u KB)"),
                  FileOf(s->name).c_str(), (s->size + 1023) / 1024);
}

bool Key(bool yes) {
    Script* s = Unanswered();
    uint64_t now = NowMs();
    if (!s || s->name != g_shownName || now - g_shownMs > 250) return false;  // only the question on screen now
    if (now - g_shownSince < kAnswerAfterMs) return true;
    s->answer = yes ? 1 : -1;
    if (yes) AddLine(AllowedFile(), AllowKey(*s));
    ui::TheChat().AddSystem(yes ? Format(TR("Скрипт «%s» разрешён.", "The script \"%s\" is allowed."), FileOf(s->name).c_str())
                                : Format(TR("Скрипт «%s» не будет запущен.", "The script \"%s\" will not run."), FileOf(s->name).c_str()));
    return true;
}

}  // namespace coop::servercontent
