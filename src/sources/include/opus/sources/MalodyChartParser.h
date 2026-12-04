// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/core/Result.h"
#include "opus/sources/Chart.h"
#include "opus/sources/OsuFileParser.h"

#include <filesystem>
#include <string_view>
#include <vector>

namespace opus::sources {

/// Parses a Malody chart (.mc, JSON). The audio file comes from meta.song.file, or failing that
/// from the note entry with "type": 1. URL-encoded names are decoded.
/// [thread: any]
[[nodiscard]] Result<Chart> parseMalodyText(std::string_view text);

/// Reads and parses one .mc file. Sets Chart::file.
/// [thread: worker]
[[nodiscard]] Result<Chart> parseMalodyFile(const std::filesystem::path& path);

/// Extracts sorted BPM timing control points from a Malody (.mc) chart's `time` array, aligned
/// against the audio track's `type: 1` sound note beat and millisecond offset.
/// [thread: any]
[[nodiscard]] std::vector<BeatTimingPoint> parseMalodyTimingPointsText(std::string_view text);

/// Locates a matching `.mc` chart alongside @p audioPath and returns its BPM timing control points.
/// [thread: worker]
[[nodiscard]] std::vector<BeatTimingPoint>
findMalodyTimingPointsForAudio(const std::filesystem::path& audioPath);

} // namespace opus::sources
