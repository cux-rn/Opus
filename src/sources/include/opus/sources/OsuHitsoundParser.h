// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/core/Result.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace opus::sources {

/// osu! hitSound bitmask values (`[HitObjects]` column 5).
constexpr std::uint8_t kHitSoundNormal = 1u << 0;
constexpr std::uint8_t kHitSoundWhistle = 1u << 1;
constexpr std::uint8_t kHitSoundFinish = 1u << 2;
constexpr std::uint8_t kHitSoundClap = 1u << 3;

/// osu! sample bank selector (`[General]` SampleSet, `[TimingPoints]` col 4, `[HitObjects]` hitSample).
enum class HitsoundSet : std::uint8_t {
    Default = 0,
    Normal = 1,
    Soft = 2,
    Drum = 3,
};

/// One deduplicated hitsound trigger extracted from an `.osu` beatmap (read-only).
struct OsuHitsoundEvent {
    double timeSeconds = 0.0;
    std::uint8_t mask = kHitSoundNormal; ///< 0 for storyboard `[Events]` `Sample` lines (custom file only).
    float volume = 1.0f;                 ///< Active `[TimingPoints]` or hitSample volume (0.05..1.0).
    HitsoundSet normalSet = HitsoundSet::Normal;
    HitsoundSet additionSet = HitsoundSet::Normal;
    int sampleIndex = 0;        ///< 0 = default skin, 1 = custom (no suffix), >=2 = custom suffix N.
    std::string customFilename; ///< Explicit custom hitsound filename from hitSample or `[Events]` Sample.
};

/// Beatmap hitsound timeline with per-layer beatmap custom audio file resolution (read-only).
struct OsuBeatmapHitsounds {
    struct ResolvedEvent {
        double timeSeconds = 0.0;
        std::uint8_t mask = kHitSoundNormal;
        float volume = 1.0f;
        /// Index into `sampleFiles` for each layer `[Normal, Whistle, Finish, Clap]`, or `-1` for built-in
        /// synth.
        std::array<int, 4> sampleIds = {-1, -1, -1, -1};
        /// Index into `sampleFiles` for an explicit `hitSample` filename or `[Events]` Sample, or `-1`.
        int customFileSampleId = -1;
    };

    std::vector<ResolvedEvent> events;
    std::vector<std::filesystem::path> sampleFiles;
    bool hasCustomSamples = false;
};

/// Parses `[General]` SampleSet, `[TimingPoints]` sample banks/indices/volumes, `[Events]` Sample
/// lines, and `[HitObjects]` hitsound timestamps/hitSamples from `.osu` text.
/// Simultaneous chord notes within 3 ms with matching banks and no custom filename are merged
/// (OR-ing masks and taking max volume) so osu!mania chords stay crisp without clipping. Pure C++, no Qt.
/// [thread: any]
[[nodiscard]] std::vector<OsuHitsoundEvent> parseOsuHitsounds(std::string_view osuText);

/// Reads an `.osu` file strictly read-only and extracts sorted, deduplicated hitsound events.
/// [thread: worker]
[[nodiscard]] Result<std::vector<OsuHitsoundEvent>> parseOsuHitsoundsFile(const std::filesystem::path& path);

/// Resolves parsed hitsound events against a pre-built lowercase relative-path -> real-path map
/// (used for both osu! stable beatmap folders and osu! lazer `client.realm` beatmap sets).
/// Pure C++, strictly read-only.
/// [thread: worker]
[[nodiscard]] OsuBeatmapHitsounds
resolveOsuBeatmapHitsounds(std::string_view osuText,
                           const std::unordered_map<std::string, std::filesystem::path>& fileMap);

/// Resolves parsed hitsound events against audio files present in `beatmapDir` (strictly read-only).
/// [thread: worker]
[[nodiscard]] OsuBeatmapHitsounds resolveOsuBeatmapHitsounds(std::string_view osuText,
                                                             const std::filesystem::path& beatmapDir);

/// Scans sibling `.osu` beatmaps next to `audioPath` (or the owning BeatmapSet in osu! lazer's
/// `client.realm` when `audioPath` lives under `<lazerRoot>/files/...`), returning resolved events
/// and beatmap custom hitsound files (strictly read-only).
/// [thread: worker]
[[nodiscard]] OsuBeatmapHitsounds findOsuBeatmapHitsoundsForAudio(const std::filesystem::path& audioPath);

/// Legacy convenience wrapper returning only the parsed `OsuHitsoundEvent` list for `audioPath`.
/// [thread: worker]
[[nodiscard]] std::vector<OsuHitsoundEvent> findOsuHitsoundsForAudio(const std::filesystem::path& audioPath);

} // namespace opus::sources
