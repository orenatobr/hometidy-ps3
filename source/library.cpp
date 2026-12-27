#include "library.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <map>
#include <set>

#include "fsx.h"
#include "sorter.h"

namespace library {
namespace {

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool isGameExt(const std::string& ext) { return ext == "iso" || ext == "bin" || ext == "img" || ext == "mdf"; }

// "(Track 02)" and above belong to a game that is already listed through "(Track 01)".
bool isExtraTrack(const std::string& name) {
    const std::string l = lower(name);
    const auto p = l.find("(track ");
    if (p == std::string::npos) return false;
    const int n = std::atoi(l.c_str() + p + 7);
    return n > 1;
}

const struct {
    const char* suffix;
    Platform platform;
} kStubs[] = {{".ntfs[PS3ISO]", Platform::Ps3}, {".ntfs[PS2ISO]", Platform::Ps2}, {".ntfs[PSXISO]", Platform::Psx}};

// "Name.iso.ntfs[PS3ISO]" -> base "Name.iso" (what the cover is named after), name "Name".
bool parseStub(const std::string& file, std::string& base, std::string& name, Platform& platform) {
    for (const auto& stub : kStubs) {
        const std::string suffix = stub.suffix;
        if (file.size() <= suffix.size() || file.compare(file.size() - suffix.size(), suffix.size(), suffix) != 0) continue;
        base = file.substr(0, file.size() - suffix.size());
        name = base;
        const auto dot = name.rfind('.');
        if (dot != std::string::npos && isGameExt(lower(name.substr(dot + 1)))) name.resize(dot);
        const auto sub = name.find("] ");
        if (!name.empty() && name[0] == '[' && sub != std::string::npos) name.erase(0, sub + 2);
        platform = stub.platform;
        return !name.empty();
    }
    return false;
}

void scanStubs(const std::vector<Root>& roots, const std::string& wmtmp, std::vector<Game>& games) {
    const std::vector<std::string> names = fsx::listDir(wmtmp);
    const std::set<std::string> files(names.begin(), names.end());
    // webMAN tries these spellings, and the console's disk tells them apart
    auto imageOf = [&](const std::string& base) -> std::string {
        for (const char* ext : {".JPG", ".PNG", ".jpg", ".png"}) {
            if (files.count(base + ext)) return wmtmp + "/" + base + ext;
        }
        return "";
    };
    std::set<std::pair<Platform, std::string>> internal;
    for (const Game& g : games) internal.insert({g.platform, lower(g.name)});

    for (const std::string& file : names) {
        std::string base, name;
        Platform platform = Platform::Ps3;
        if (!parseStub(file, base, name, platform) || isExtraTrack(name) || internal.count({platform, lower(name)})) continue;

        Game g;
        g.name = name;
        g.file = file;
        g.title = sorter::prettyTitle(name);
        g.platform = platform;
        g.dir = wmtmp;
        g.ntfs = true;
        g.image = imageOf(base);
        // Upper case on purpose: on mounting a game webMAN writes the disc icon to "<base>.PNG" when there is none.
        g.cover = g.image.empty() ? wmtmp + "/" + base + ".PNG" : g.image;
        for (const std::string& stem : {base, name}) {
            if (g.sfo.empty() && files.count(stem + ".SFO")) g.sfo = wmtmp + "/" + stem + ".SFO";
        }
        for (const Root& root : roots) {
            if (root.platform != platform) continue;
            for (const char* ext : {".png", ".jpg", ".jpeg"}) {
                const std::string path = root.path + "/" + name + ext;
                if (g.kept.empty() && fsx::exists(path)) g.kept = path;
            }
        }
        games.push_back(std::move(g));
    }
}

}  // namespace

std::string stubName(const std::string& file) {
    std::string base, name;
    Platform platform = Platform::Ps3;
    return parseStub(file, base, name, platform) ? name : "";
}

const char* label(Platform p) {
    switch (p) {
        case Platform::Ps3: return "PS3";
        case Platform::Ps2: return "PS2";
        case Platform::Psx: return "PS1";
    }
    return "";
}

std::vector<Game> scan(const std::vector<Root>& roots, const std::string& wmtmp) {
    std::vector<Game> games;
    for (const Root& root : roots) {
        const std::vector<std::string> names = fsx::listDir(root.path);
        std::map<std::string, std::string> byLower;  // lowercase file name -> real file name
        for (const std::string& n : names) byLower[lower(n)] = n;

        for (const std::string& file : names) {
            if (file.compare(0, 2, "._") == 0) continue;
            const auto dot = file.rfind('.');
            if (dot == std::string::npos || dot == 0) continue;
            if (!isGameExt(lower(file.substr(dot + 1)))) continue;
            const std::string name = file.substr(0, dot);
            if (isExtraTrack(name)) continue;

            Game g;
            g.name = name;
            g.file = file;
            g.title = sorter::prettyTitle(name);
            g.platform = root.platform;
            g.dir = root.path;
            g.cover = root.path + "/" + name + ".png";
            for (const std::string& stem : {name, file}) {
                for (const char* ext : {".png", ".jpg", ".jpeg"}) {
                    const auto it = byLower.find(lower(stem + ext));
                    if (it != byLower.end() && g.image.empty()) g.image = root.path + "/" + it->second;
                }
            }
            games.push_back(std::move(g));
        }
    }
    if (!wmtmp.empty()) {
        const std::vector<std::string> tmp = fsx::listDir(wmtmp);
        const std::set<std::string> have(tmp.begin(), tmp.end());
        for (Game& g : games) {
            for (const std::string& stem : {g.name + ".iso", g.name}) {
                for (const char* ext : {".PNG", ".png"}) {
                    if (g.image.empty() && g.stale.empty() && have.count(stem + ext)) g.stale = wmtmp + "/" + stem + ext;
                }
            }
        }
        scanStubs(roots, wmtmp, games);
    }
    return games;
}

}  // namespace library
