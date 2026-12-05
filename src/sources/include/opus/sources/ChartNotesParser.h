// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace opus::sources {

/// One visual chart note for vertical scrolling playfield rendering (strictly read-only).
struct ChartNote {
    double timeMs = 0.0;     ///< Hit / head timestamp in milliseconds.
    double endTimeMs = 0.0;  ///< Tail timestamp in ms for long notes / sliders (`<= timeMs` for taps).
    std::uint8_t column = 0; ///< Zero-based lane index in `[0, laneCount - 1]`.
    std::uint8_t kind = 0;   ///< 0 = normal/don, 1 = accent/kat, 2 = special.
};

/// Parsed chart note timeline + barlines for the Beat Orb left-side translucent note highway.
struct ChartNotesTimeline {
    int laneCount = 4;                  ///< Number of vertical columns (`4..9`).
    std::string modeLabel;              ///< Short badge, e.g. "4K", "7K", "osu!", "Taiko", "Malody 4K".
    std::string difficultyName;         ///< Difficulty / version label when available.
    std::vector<ChartNote> notes;       ///< Sorted ascending by `timeMs`.
    std::vector<double> barlineTimesMs; ///< Measure barlines in ms, sorted ascending.
    bool isTaiko = false;               ///< True when Don/Kat dual-hue coloring should be used.

    [[nodiscard]] bool empty() const noexcept { return notes.empty(); }
};

/// Parses hit objects & barlines from `.osu` text (osu!standard, osu!taiko, osu!catch, osu!mania).
/// Pure C++, no Qt. [thread: any]
[[nodiscard]] ChartNotesTimeline parseOsuChartNotes(std::string_view osuText);

/// Parses notes & barlines from Malody `.mc` JSON text (Key mode 4K..9K + multi-BPM + holds).
/// Pure C++, no Qt. [thread: any]
[[nodiscard]] ChartNotesTimeline parseMalodyChartNotes(std::string_view mcText);

/// Parses notes & barlines from Quaver `.qua` YAML text (Keys4 / Keys7 + long notes).
/// Pure C++, no Qt. [thread: any]
[[nodiscard]] ChartNotesTimeline parseQuaverChartNotes(std::string_view quaText);

/// Parses all `#NOTES:` difficulties from StepMania `.sm` / `.ssc` text (4K/6K/8K + holds).
/// Pure C++, no Qt. [thread: any]
[[nodiscard]] std::vector<ChartNotesTimeline> parseAllStepManiaChartNotes(std::string_view smText);

/// Parses the best single `#NOTES:` difficulty from StepMania `.sm` / `.ssc` text.
/// Pure C++, no Qt. [thread: any]
[[nodiscard]] ChartNotesTimeline parseStepManiaChartNotes(std::string_view smText);

/// Locates and parses ALL matching chart difficulties for `audioPath` across osu! lazer
/// (`client.realm`), osu! stable sibling `.osu`, Malody `.mc`, Quaver `.qua`, and StepMania
/// `.sm`/`.ssc` files, sorted best-first so index 0 is a strong default and users can switch freely.
/// Strictly read-only. [thread: worker]
[[nodiscard]] std::vector<ChartNotesTimeline>
findAllChartNotesForAudio(const std::filesystem::path& audioPath);

/// Convenience wrapper returning the top-ranked chart difficulty for `audioPath`.
/// Strictly read-only. [thread: worker]
[[nodiscard]] ChartNotesTimeline findChartNotesForAudio(const std::filesystem::path& audioPath);

} // namespace opus::sources
