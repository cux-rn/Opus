// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/core/Result.h"

#include <atomic>
#include <filesystem>
#include <span>
#include <vector>

namespace opus::audio {

/// Cache format/algorithm version for `beat_grid_cache` in `library.db`.
/// Bump whenever BeatGridEstimator changes materially so stale persisted grids invalidate automatically.
inline constexpr int kBeatGridAlgoVersion = 48;

/// One piecewise-constant beat timing segment (compatible with osu! [TimingPoints] red lines).
struct BeatSegment {
    double timeMs = 0.0;         ///< Start time of this timing segment in milliseconds.
    double beatLengthMs = 500.0; ///< Duration of one beat in milliseconds (60000 / BPM).
    int meter = 4;               ///< Beats per measure (default 4).
};

/// Estimated beat grid for tracks without authored chart timing points.
struct BeatGrid {
    double offsetMs = 0.0;       ///< Phase offset of the first beat in milliseconds (>= 0).
    double beatLengthMs = 500.0; ///< Dominant duration of one beat in milliseconds (60000 / BPM).
    double confidence = 0.0;     ///< Normalized [0, 1] periodicity strength.
    /// Piecewise timing points covering the analyzed track (single entry for steady-tempo tracks,
    /// multiple entries when tempo shifts or live phrasing drifts).
    std::vector<BeatSegment> segments;
};

/// Estimates tempo (`beatLengthMs`) and phase (`offsetMs`) from a uniformly sampled onset-strength
/// envelope (default 100 Hz, i.e. `hopMs = 10.0`).
/// [thread: any]
[[nodiscard]] BeatGrid estimateBeatGridFromEnvelope(std::span<const float> onsetEnvelope,
                                                    double hopMs = 10.0,
                                                    double hintBpm = 0.0);

/// Result of cross-correlating two audio recordings of the same song (e.g. local FLAC vs osu! MP3)
/// to measure their relative lead-in offset before borrowing chart timing/Kiai/storyboard/video.
struct AudioAlignment {
    /// Positive means `localPath` starts later than `referencePath` (borrowed chart times shift by
    /// +offsetMs).
    double offsetMs = 0.0;
    /// Peak normalized Pearson correlation in [-1, 1].
    double correlation = 0.0;
    /// True when the alignment peak is sharp and unmistakable (same master & tempo, not a cut/remix).
    bool reliable = false;
};

/// Decodes up to 6 minutes of local audio (or up to 2 minutes of a finite, non-live HTTP(S) track)
/// at @p path (respecting optional CUE bounds) and estimates a beat grid locked onto kick/bass
/// transients so non-chart tracks sync cleanly to Beat Orb.
/// [thread: worker]
[[nodiscard]] Result<BeatGrid> estimateBeatGrid(const std::filesystem::path& path, double startSeconds = 0.0,
                                                double endSeconds = -1.0,
                                                const std::atomic_bool* cancel = nullptr,
                                                std::string_view httpProxy = {},
                                                double hintBpm = 0.0);

/// Cross-correlates zero-mean onset envelopes of @p localPath and @p referencePath to find their exact
/// time offset (in ms) when both files are encodings of the same recording with different intro padding.
/// When @p localPath is a CUE sub-track, pass @p localStartSeconds so alignment starts at the sub-track.
/// [thread: worker]
[[nodiscard]] AudioAlignment alignAudioOffsetMs(const std::filesystem::path& localPath,
                                                const std::filesystem::path& referencePath,
                                                const std::atomic_bool* cancel = nullptr,
                                                double localStartSeconds = 0.0);

} // namespace opus::audio
