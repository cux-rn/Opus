// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/core/Result.h"
#include "opus/sources/Chart.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace opus::sources {

/// Contiguous Kiai Time interval in seconds (osu! [TimingPoints] effects bit 0).
struct KiaiInterval {
    double startSec = 0.0;
    double endSec = 0.0;
};

/// Uninherited BPM timing control point (osu! [TimingPoints] red line).
struct BeatTimingPoint {
    double timeMs = 0.0;
    double beatLengthMs = 500.0;
    int meter = 4;
};

/// Combined Kiai intervals and uninherited beat timing points resolved for one track.
struct OsuBeatmapTimingData {
    std::vector<KiaiInterval> kiai;
    std::vector<BeatTimingPoint> timingPoints;
};

/// Parses the metadata part of an osu! beatmap (.osu, format v3–v14): [General], [Metadata],
/// [Events] (background, video, whether storyboard objects exist), [TimingPoints], and the time
/// of the last hit object (needed for the main BPM). Hit objects themselves are skipped.
/// Format reference: osu! wiki, "osu! (file format)".
/// [thread: any]
[[nodiscard]] Result<Chart> parseOsuText(std::string_view text);

/// Reads and parses one .osu file. Sets Chart::file.
/// [thread: worker]
[[nodiscard]] Result<Chart> parseOsuFile(const std::filesystem::path& path);

/// Summary of visual content inside a companion `.osb` storyboard file.
struct OsbInspection {
    bool hasVisualSprites = false; ///< True only when >= 1 real Sprite or Animation element exists.
    std::string video;             ///< Optional `Video,<offset>,"<file>"` filename declared in `.osb`.
    std::int32_t videoOffsetMs = 0;
};

/// Inspects an `.osb` text buffer for real visual Sprite/Animation elements and optional Video event.
/// Stub/comment-only or Sample-only `.osb` files return `hasVisualSprites = false`.
/// [thread: any]
[[nodiscard]] OsbInspection inspectOsbText(std::string_view text);

/// Inspects an `.osb` file on disk (strictly read-only) for real visual sprites and optional Video event.
/// [thread: worker]
[[nodiscard]] OsbInspection inspectOsbFile(const std::filesystem::path& path);

/// Returns true only when @p chartFile (or a companion `.osb` in @p folder / @p fileOverrides)
/// contains at least one visual `Sprite` or `Animation` whose referenced image asset actually exists
/// on disk (checking animation frame 0 as well). Prevents stub or missing-asset storyboards from
/// polluting the "Video & Storyboard" filter.
/// [thread: worker]
[[nodiscard]] bool
storyboardHasPlayableAsset(const std::filesystem::path& chartFile, const std::filesystem::path& folder,
                           const std::unordered_map<std::string, std::filesystem::path>& fileOverrides = {});

/// Extracts an optional `Video,<offset>,"<file>"` (or `1,...`) event from an `.osb` storyboard file
/// (strictly read-only, inspecting only the leading 64 KB header so scanning stays fast).
/// [thread: worker]
[[nodiscard]] std::optional<std::pair<std::string, std::int32_t>>
extractOsbVideoEvent(const std::filesystem::path& path);

/// Extracts sorted, merged Kiai Time intervals from an osu! beatmap's [TimingPoints] section.
/// [thread: any]
[[nodiscard]] std::vector<KiaiInterval> parseOsuKiaiText(std::string_view text);

/// Extracts sorted uninherited BPM timing control points (red lines) from an osu! beatmap's
/// [TimingPoints] section, matching osu!lazer's `TimingControlPoint` semantics.
/// [thread: any]
[[nodiscard]] std::vector<BeatTimingPoint> parseOsuTimingPointsText(std::string_view text);

/// Locates matching .osu beatmap(s) for @p audioPath (both osu! stable folders and osu! lazer
/// content-addressed `files/` + `client.realm`) and returns merged Kiai intervals + uninherited
/// BPM timing points.
/// [thread: worker]
[[nodiscard]] OsuBeatmapTimingData findOsuTimingAndKiaiForAudio(const std::filesystem::path& audioPath);

/// Locates a matching .osu beatmap alongside @p audioPath (case-insensitive AudioFilename match)
/// and returns its merged Kiai Time intervals, or an empty vector when none exist.
/// [thread: worker]
[[nodiscard]] std::vector<KiaiInterval> findOsuKiaiForAudio(const std::filesystem::path& audioPath);

/// Returns true when @p positionSec falls inside any sorted Kiai interval.
/// [thread: any]
[[nodiscard]] bool isKiaiAt(const std::vector<KiaiInterval>& intervals, double positionSec) noexcept;

} // namespace opus::sources
