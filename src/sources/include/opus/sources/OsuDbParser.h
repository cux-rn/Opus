// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/core/Result.h"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <unordered_map>

namespace opus::sources {

/// Precomputed beatmap difficulty metadata from osu! stable's `osu!.db` (strictly read-only).
struct OsuBeatmapDbEntry {
    std::string md5;         ///< Lowercase 32-char MD5 hash of the .osu file.
    double starRating = 0.0; ///< NoMod (mods == 0) Star Rating for the beatmap's native mode.
    int mode = -1;           ///< 0 = osu!, 1 = taiko, 2 = catch, 3 = mania (-1 = unknown).
    double circleSize = 0.0; ///< CS (for mania, key count e.g. 4.0 / 7.0).
};

/// Parses osu! stable's binary `osu!.db` (versions 2014..2026+, including the 20250107 float32
/// star-rating format switch) into a map keyed by lowercase beatmap MD5. Pure C++, bounds-checked.
/// [thread: any]
[[nodiscard]] Result<std::unordered_map<std::string, OsuBeatmapDbEntry>>
parseOsuDbBytes(std::span<const std::uint8_t> bytes);

/// Reads and parses `osu!.db` strictly read-only.
/// [thread: worker]
[[nodiscard]] Result<std::unordered_map<std::string, OsuBeatmapDbEntry>>
readOsuDb(const std::filesystem::path& path);

} // namespace opus::sources
