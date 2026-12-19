// The host's shared skins (ServerSkins.h), a players' wish (19.12): a skin one player has, every player gets on joining,
// as Source games send a server's custom content.
//  * The server reads coop\server-skins\ (a .dff with a .txd of one name) and lists the files in each Welcome, with
//    their sizes and checksums. This game keeps them in coop\skinpacks\server-skins\, the mod's own folder: what is
//    there and not on the list is another server's and goes, what is there with the same size and checksum stays, the
//    rest is asked for (C_CONTENT_WANT). The host's own game takes them the same way from its own server.
//  * Only a .dff or .txd of a plain name and bounded size is asked for or written (proto::ContentNameOk); a file comes
//    whole and checked (Session: S_CONTENT_*), and the skin pack's check (OwnSkins) stands before the game reads it.
//  * Off with coop.ini [connect] download_skins = 0: nothing is asked, those skins show as anyone without them sees them.
#include "features/server-skins/ServerSkins.h"

#include <windows.h>

#include <algorithm>
#include <set>
#include <vector>

#include "common/api/protocol/Protocol.h"
#include "common/lib/buffer/Buffer.h"
#include "common/lib/log/Log.h"
#include "common/lib/util/Util.h"
#include "entities/skin/OwnSkins.h"
#include "shared/api/net-session/Session.h"
#include "shared/config/Config.h"
#include "shared/ui/chat/Chat.h"

namespace coop::serverskins {
namespace {
using namespace proto;

std::wstring Folder() { return Cfg().coopDir + L"skinpacks\\server-skins\\"; }

std::set<uint8_t> g_wanted;           // asked for, not in yet
uint64_t g_total = 0, g_done = 0;     // their bytes
size_t g_files = 0;                   // how many were asked for

bool Have(const Welcome::ContentFile& f) {
    std::vector<uint8_t> bytes;
    return ReadFileBytes(Folder() + Utf8ToWide(f.name), bytes) && bytes.size() == f.size && Crc32(bytes.data(), bytes.size()) == f.crc;
}

// what the folder has that the list does not: another server's, or an older version of one
void DropOthers(const std::vector<Welcome::ContentFile>& list) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((Folder() + L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::string name = ToLower(WideToUtf8(fd.cFileName));
        bool listed = std::any_of(list.begin(), list.end(), [&](const Welcome::ContentFile& f) { return f.name == name; });
        if (!listed && ContentNameOk(name)) DeleteFileW((Folder() + fd.cFileName).c_str());
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

void Finished() {
    skin::OwnNames(true);  // the pack's skins anew: the F4 window and the other players' looks find them
    if (g_files)
        ui::TheChat().AddSystem(Format(TR("Скины сервера загружены: %zu файлов (%llu КБ).", "The server's skins are downloaded: %zu files (%llu KB)."),
                                       g_files, (unsigned long long)(g_total / 1024)));
}

void OnFile(uint8_t at, const std::vector<uint8_t>& bytes) {
    const auto& list = Net().Content();
    if (at >= list.size() || !g_wanted.erase(at)) return;
    const auto& f = list[at];
    std::wstring path = Folder() + Utf8ToWide(f.name);
    if (!WriteFileBytes(path, bytes.data(), bytes.size(), false)) LOGE("server-skins: could not write %s", f.name.c_str());
    else LOGI("server-skins: %s downloaded (%zu bytes)", f.name.c_str(), bytes.size());
    g_done += f.size;
    if (g_wanted.empty()) Finished();
}
}  // namespace

void Request() {
    g_wanted.clear();
    g_total = g_done = 0, g_files = 0;
    const auto& list = Net().Content();
    Net().onContentFile = OnFile;
    CreateDirectoryW((Cfg().coopDir + L"skinpacks\\").c_str(), nullptr);
    CreateDirectoryW(Folder().c_str(), nullptr);
    DropOthers(list);
    if (!list.empty() && !Cfg().downloadSkins) {
        ui::TheChat().AddSystem(TR("У сервера есть свои скины, но их загрузка выключена (download_skins в coop.ini).",
                                   "The server shares skins, but downloading them is off (download_skins in coop.ini)."));
        skin::OwnNames(true);
        return;
    }
    Writer w(C_CONTENT_WANT);
    std::vector<uint8_t> want;
    uint64_t total = 0;
    for (size_t i = 0; i < list.size(); ++i) {
        if (Have(list[i])) continue;
        if (total + list[i].size > kContentMaxTotal) break;
        total += list[i].size;
        want.push_back((uint8_t)i);
    }
    if (want.empty()) {
        if (!list.empty()) LOGI("server-skins: all %zu files are here already", list.size());
        skin::OwnNames(true);
        return;
    }
    w.U8((uint8_t)want.size());
    for (uint8_t i : want) w.U8(i), g_wanted.insert(i);
    g_total = total, g_files = want.size();
    Net().Send(CH_BULK, w);
    LOGI("server-skins: asking for %zu of %zu files (%llu bytes)", want.size(), list.size(), (unsigned long long)total);
}

bool Downloading() { return !g_wanted.empty() && Net().Online(); }

std::string StatusText() {
    uint64_t now = g_done + (Net().ContentAt() >= 0 ? Net().ContentRecv() : 0);
    size_t at = std::min(g_files, g_files - g_wanted.size() + 1);
    return Format(TR("Загружаем скины сервера: %zu из %zu, %llu / %llu КБ", "Downloading the server's skins: %zu of %zu, %llu / %llu KB"), at,
                  g_files, (unsigned long long)(now / 1024), (unsigned long long)((g_total + 1023) / 1024));
}

}  // namespace coop::serverskins
