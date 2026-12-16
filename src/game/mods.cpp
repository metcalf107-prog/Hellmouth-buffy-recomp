// Mods: the player's files that the game reads in place of its own, from mods/ in the data folder (README.md, "Mods").
//
//   mods/<mod>/<resource>     a resource inside the paks, by the path tools/hellmouth_pak.py unpacks it to
//                             (meshes/chars/common/a_slayer.csv, textures/.../halls_classrm.mtx/hsw04): every pak
//                             that has it is served with the mod's bytes in its place
//   mods/<mod>/disc/<file>    a whole file of the disc (disc/interfc/credits.txt, disc/pak/res_null.pak)
//
// The mods are read in name order, so a later one wins where two have the same file. A folder whose name starts with
// '_' or '.' is left out (_off/, or a mod renamed _mymod to turn it off). The files are found once, at the start; a
// pak is rebuilt as the game opens it, served from memory (kernel::SetFileProvider), and the disc is never changed.
#include "game/mods.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <unordered_map>

#include "app/app.h"
#include "core/log.h"
#include "kernel/kernel.h"

namespace fs = std::filesystem;

namespace mods {
namespace {

std::unordered_map<std::string, fs::path> g_resources;  // lower case key ('\\') -> the mod's file
std::unordered_map<std::string, fs::path> g_disc;       // lower case path on the disc ("pak\\res_null.pak") -> the mod's file

std::mutex g_lock;
std::set<std::string> g_untouched;  // paks no mod changes
// the last paks rebuilt: a level opens its paks more than once, and a pak is up to 30 MB, so only a few are kept
std::vector<std::pair<std::string, kernel::FileData>> g_recent;
constexpr size_t kRecent = 4;

std::string Lower(std::string s) {
    for (char& c : s) c = c == '/' ? '\\' : char(std::tolower(uint8_t(c)));
    return s;
}

bool ReadHostFile(const fs::path& p, std::vector<uint8_t>& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), {});
    return true;
}

// the path on the disc for a name the game opened ("d:\pak\res_m01_highschool_1.pak", "\??\d:\...",
// "\device\cdrom0\..."), lower case; empty for a file that is not the disc's
std::string OnDisc(std::string name) {
    for (const char* prefix : {"\\??\\d:\\", "d:\\", "\\device\\cdrom0\\"})
        if (name.rfind(prefix, 0) == 0) return name.substr(strlen(prefix));
    return {};
}

kernel::FileData Rebuild(const std::string& disc_path) {
    std::vector<uint8_t> pak;
    if (!kernel::ReadGameFile("D:\\" + disc_path, pak)) return nullptr;
    std::vector<PakResource> res;
    size_t end = 0;
    if (!ParsePak(pak, res, end)) {
        LOGW("mods: %s is not a pak this can read, so the mods' resources are not put in it", disc_path.c_str());
        return nullptr;
    }
    if (std::none_of(res.begin(), res.end(), [](const PakResource& r) { return g_resources.count(r.key); })) return nullptr;
    int replaced = 0, failed = 0;
    auto data = std::make_shared<std::vector<uint8_t>>(
        RebuildPak(pak, res, end, [&](const std::string& key, std::vector<uint8_t>& out) {
            auto it = g_resources.find(key);
            if (it == g_resources.end()) return false;
            if (!ReadHostFile(it->second, out)) {
                LOG_FIRST(50, "mods: cannot read %s", it->second.string().c_str());
                failed++;
                return false;
            }
            replaced++;
            return true;
        }));
    LOGI("mods: %s with %d of its %zu resources from mods (%zu bytes, was %zu)%s", disc_path.c_str(), replaced, res.size(),
         data->size(), pak.size(), failed ? ", some files unreadable" : "");
    if (!replaced) return nullptr;
    return data;
}

kernel::FileData Provide(const std::string& name) {
    const std::string disc_path = OnDisc(name);
    if (disc_path.empty()) return nullptr;
    if (auto it = g_disc.find(disc_path); it != g_disc.end()) {
        auto data = std::make_shared<std::vector<uint8_t>>();
        if (ReadHostFile(it->second, *data)) {
            LOG_FIRST(200, "mods: %s from %s", disc_path.c_str(), it->second.string().c_str());
            return data;
        }
        LOGW("mods: cannot read %s, so the disc's %s is used", it->second.string().c_str(), disc_path.c_str());
    }
    if (g_resources.empty() || disc_path.size() < 4 || disc_path.compare(disc_path.size() - 4, 4, ".pak") != 0) return nullptr;
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_untouched.count(disc_path)) return nullptr;
    for (auto& [path, data] : g_recent)
        if (path == disc_path) return data;
    kernel::FileData data = Rebuild(disc_path);
    if (!data) {
        g_untouched.insert(disc_path);
        return nullptr;
    }
    if (g_recent.size() >= kRecent) g_recent.erase(g_recent.begin());
    g_recent.emplace_back(disc_path, data);
    return data;
}

}  // namespace

void Init() {
    const fs::path root = app::DataDir() / "mods";
    std::error_code ec;
    if (!fs::is_directory(root, ec)) return;
    std::vector<fs::path> mods;
    for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string n = it->path().filename().string();
        if (it->is_directory(ec) && !n.empty() && n[0] != '_' && n[0] != '.') mods.push_back(it->path());
    }
    std::sort(mods.begin(), mods.end());
    for (const fs::path& mod : mods) {
        size_t files = 0;
        for (fs::recursive_directory_iterator it(mod, ec), end; !ec && it != end; it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            std::string rel = Lower(it->path().lexically_relative(mod).generic_string());
            if (rel.rfind("disc\\", 0) == 0)
                g_disc[rel.substr(5)] = it->path();
            else if (rel.find('\\') != std::string::npos)  // a file at the mod's top (a readme) is no resource
                g_resources[rel] = it->path();
            else
                continue;
            files++;
        }
        LOGR("mods: %s, %zu files", mod.filename().string().c_str(), files);
    }
    if (g_resources.empty() && g_disc.empty()) return;
    LOGR("mods: %zu resources and %zu disc files from %zu mods", g_resources.size(), g_disc.size(), mods.size());
    kernel::SetFileProvider(Provide);
}

}  // namespace mods
