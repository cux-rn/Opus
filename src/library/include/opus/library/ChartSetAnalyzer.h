// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/library/RateTokens.h"
#include "opus/sources/Chart.h"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace opus::library {

/// LIBRARY_MODEL §3, "VersionKind".
enum class VersionKind {
    Original,
    TvSize,
    Cut,
    Extended,
    Speed,
    Alt,
};

/// Why a decision was made. Structured, so the UI can explain it in any language.
enum class Signal {
    AudioNameRate,       ///< value = rate, rule = RateTokens rule id
    VersionRate,         ///< value = rate, rule = RateTokens rule id
    BpmRatio,            ///< value = this track's main BPM / base track's main BPM
    BpmRatioConflict,    ///< value = BPM ratio that disagreed with the name token
    CutWord,             ///< value = static_cast<double>(CutHint)
    TitlesDiffer,        ///< value = number of distinct titles in the folder
    SongNamesInVersions, ///< value = share of tracks whose version reads "Artist - Title"
    PackWords,           ///< folder, title or artist says "Pack", "Various Artists", "V.A.", ...
    MetadataFromVersion,
    MetadataFromFileName,
    MetadataFallback,
    NoBaseInFolder,
};

struct Evidence {
    Signal signal = Signal::AudioNameRate;
    double value = 0.0;
    int rule = 0;
};

/// One audio file of a chart set, classified (LIBRARY_MODEL §5.2).
struct AnalyzedTrack {
    std::string audioFile;           ///< As the charts reference it, relative to the set folder.
    std::vector<std::size_t> charts; ///< Indices into ChartSet::charts that use this audio.
    std::string title;
    std::string titleUnicode;
    std::string artist;
    std::string artistUnicode;
    std::string packTitle; ///< Container pack/compilation title when `fromPack` extracts per-song names.
    double mainBpm = 0.0;

    VersionKind kind = VersionKind::Original;
    double rate = 1.0;
    PitchMode pitch = PitchMode::Unknown;
    std::optional<std::size_t> baseTrack; ///< Index in ChartSetAnalysis::tracks of the original.
    bool fromPack = false;
    double confidence = 1.0;
    std::vector<Evidence> evidence;
};

enum class SetKind {
    Single,   ///< One audio file.
    Versions, ///< One song in several versions (speed pack, cuts).
    Pack,     ///< Several different songs in one folder.
};

struct ChartSetAnalysis {
    SetKind kind = SetKind::Single;
    std::vector<AnalyzedTrack> tracks;
};

/// Groups a set's charts by audio file and classifies each audio as original, speed variant,
/// cut or pack song, with confidence and evidence. Deterministic; no file access.
/// [thread: any]
[[nodiscard]] ChartSetAnalysis analyzeChartSet(const sources::ChartSet& set);

/// "(4DM2023 GF RC1) Horie Yui - The World's End [1.2x]" -> "Horie Yui - The World's End".
/// Exposed for tests.
[[nodiscard]] std::string cleanSongName(std::string_view text);

} // namespace opus::library
