// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/sources/GeometryDashMetadata.h"

#include "opus/sources/Text.h"

#include <algorithm>
#include <array>
#include <cctype>

namespace opus::sources {

namespace {

struct OstEntry {
    std::string_view stemLower;
    std::string_view title;
    std::string_view artist;
    int trackNumber;
};

// Complete 22-level official Geometry Dash soundtrack + menu/practice themes.
constexpr std::array<OstEntry, 24> kOfficialOst = {{
    {"stereomadness", "Stereo Madness", "ForeverBound", 1},
    {"backontrack", "Back on Track", "DJVI", 2},
    {"polargeist", "Polargeist", "Step", 3},
    {"dryout", "Dry Out", "DJVI", 4},
    {"baseafterbase", "Base After Base", "DJVI", 5},
    {"cantletgo", "Can't Let Go", "DJVI", 6},
    {"jumper", "Jumper", "Waterflame", 7},
    {"timemachine", "Time Machine", "Waterflame", 8},
    {"cycles", "Cycles", "DJVI", 9},
    {"xstep", "xStep", "DJVI", 10},
    {"clutterfunk", "Clutterfunk", "Waterflame", 11},
    {"theoryofeverything", "Theory of Everything", "DJ-Nate", 12},
    {"electroman", "Electroman Adventures", "Waterflame", 13},
    {"clubstep", "Clubstep", "DJ-Nate", 14},
    {"electrodynamix", "Electrodynamix", "DJ-Nate", 15},
    {"hexagonforce", "Hexagon Force", "Waterflame", 16},
    {"blastprocessing", "Blast Processing", "Waterflame", 17},
    {"theoryofeverything2", "Theory of Everything 2", "DJ-Nate", 18},
    {"geometricaldominator", "Geometrical Dominator", "Waterflame", 19},
    {"deadlocked", "Deadlocked", "F-777", 20},
    {"fingerdash", "Fingerdash", "MDK", 21},
    {"dash", "Dash", "MDK", 22},
    {"stayinsideme", "Stay Inside Me", "OcularNebula", 23},
    {"menuloop", "Menu Loop", "RobTop", 24},
}};

constexpr std::array<std::string_view, 18> kSfxPrefixes = {
    "achievement_", "buyitem",  "chest",     "counter",   "crystal", "door",
    "endstart_",    "explode_", "gold",      "highstart", "magic",   "playsound_",
    "quitsound_",   "reward",   "secretkey", "sfx",       "shop",    "unlock",
};

bool isAllDigits(std::string_view s) noexcept {
    if (s.empty()) {
        return false;
    }
    return std::all_of(s.begin(), s.end(),
                       [](char ch) { return std::isdigit(static_cast<unsigned char>(ch)) != 0; });
}

} // namespace

bool isGeometryDashFolder(const std::filesystem::path& folder) {
    std::error_code ec;
    if (std::filesystem::is_regular_file(folder / "CCGameManager.dat", ec) ||
        std::filesystem::is_regular_file(folder / "CCLocalLevels.dat", ec)) {
        return true;
    }
    const std::string leaf = text::toLowerAscii(text::toUtf8(folder.filename()));
    if (leaf == "geometrydash" || leaf == "geometry dash") {
        return true;
    }
    if (leaf == "resources") {
        const std::string parent = text::toLowerAscii(text::toUtf8(folder.parent_path().filename()));
        if (parent == "geometrydash" || parent == "geometry dash") {
            return true;
        }
    }
    return false;
}

bool isGeometryDashSfxFile(std::string_view stem, std::string_view extension) noexcept {
    const std::string lowerStem = text::toLowerAscii(stem);
    const std::string lowerExt = text::toLowerAscii(extension);
    // In Geometry Dash Resources/, short UI effects are shipped as .ogg (while official OST &
    // Newgrounds custom tracks are .mp3 or numeric IDs).
    if (lowerExt == ".ogg" && !isAllDigits(lowerStem)) {
        return true;
    }
    for (const std::string_view prefix : kSfxPrefixes) {
        if (lowerStem.starts_with(prefix)) {
            return true;
        }
    }
    return false;
}

std::optional<GeometryDashTrackInfo> lookupGeometryDashTrack(std::string_view stem) {
    const std::string lower = text::toLowerAscii(stem);
    for (const OstEntry& entry : kOfficialOst) {
        if (lower == entry.stemLower) {
            GeometryDashTrackInfo info;
            info.title = std::string(entry.title);
            info.artist = std::string(entry.artist);
            info.album = "Geometry Dash OST";
            info.trackNumber = entry.trackNumber;
            return info;
        }
    }
    // Newgrounds custom songs in %LOCALAPPDATA%/GeometryDash are named <numericId>.mp3 (4-8 digits).
    if (lower.size() >= 4 && lower.size() <= 9 && isAllDigits(lower)) {
        GeometryDashTrackInfo info;
        info.title = "Newgrounds #" + lower;
        info.album = "Geometry Dash · Newgrounds";
        return info;
    }
    return std::nullopt;
}

} // namespace opus::sources
