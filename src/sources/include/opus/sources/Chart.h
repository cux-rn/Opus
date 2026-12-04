// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace opus::sources {

enum class ChartFormat {
    Osu,
    Malody,
    StepMania,
    Quaver,
    Taiko,
};

/// One rhythm-game chart (an osu! difficulty or a Malody chart), reduced to what the library
/// needs. Text is UTF-8. File names are as written in the chart, relative to its folder.
/// See docs/LIBRARY_MODEL.md §3 ("Chart").
struct Chart {
    ChartFormat format = ChartFormat::Osu;
    std::filesystem::path file; ///< Absolute path of the .osu / .mc file.
    std::string md5;            ///< Lowercase MD5 of the .osu file (for collection.db matching).

    std::string audioFile;
    std::string title;
    std::string titleUnicode;
    std::string artist;
    std::string artistUnicode;
    std::string creator;
    std::string version; ///< Difficulty name; in packs it often carries the real song name.
    std::string source;
    std::string tags;

    std::int64_t beatmapId = 0;
    std::int64_t beatmapSetId = 0;
    int mode = 0;
    std::int32_t previewTimeMs = -1;

    /// Duration-weighted most common BPM (what osu! shows), or 0 when unknown.
    double mainBpm = 0.0;
    /// Estimated chart length in seconds (from last note / hitobject), or 0 when unknown.
    double durationSeconds = 0.0;

    std::string background;
    std::string video;
    std::int32_t videoOffsetMs = 0;
    bool hasStoryboardEvents = false;
    bool widescreenStoryboard = false;
};

/// A folder holding charts: an osu! beatmap set, a Malody chart folder, or a pack.
struct ChartSet {
    std::filesystem::path folder;
    std::vector<Chart> charts;
    bool hasOsbFile = false;
    /// Optional `Video,<offset>,"<file>"` declared in a companion `.osb` file.
    std::string osbVideo;
    std::int32_t osbVideoOffsetMs = 0;
    /// Optional case-insensitive `/`-normalized relative filename -> absolute on-disk path map.
    /// Used by content-addressed stores like osu! lazer (`files/<h[0]>/<h[0..1]>/<h>`).
    std::unordered_map<std::string, std::filesystem::path> fileOverrides;
};

} // namespace opus::sources
