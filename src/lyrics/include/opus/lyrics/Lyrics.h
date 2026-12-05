// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace opus::lyrics {

/// A single timed word or syllable within a lyric line (enhanced LRC / word-by-word timing).
struct LyricWord {
    std::int64_t startMs = 0;
    std::int64_t endMs = 0;
    std::string text; ///< UTF-8.
};

/// One aligned Japanese word/clause paired with its Hepburn Romaji reading for Ruby/Furigana display.
struct RubySegment {
    std::string text;   ///< UTF-8 original lyric segment (e.g. "青い").
    std::string romaji; ///< UTF-8 Romaji reading (e.g. "aoi"), empty for pure Latin/punctuation/spaces.
};

/// One lyric line (or an instrumental interlude placeholder when `isInterlude` is true).
struct LyricLine {
    std::int64_t startMs = 0;
    std::int64_t endMs = 0;                  ///< 0 when unknown (e.g. unsynced or open-ended final line).
    std::string text;                        ///< UTF-8 primary lyric text.
    std::string translation;                 ///< Optional translated line paired by identical timestamp.
    std::string romaji;                      ///< Optional Hepburn Romaji reading for Japanese sing-along.
    std::vector<RubySegment> romajiSegments; ///< Optional word-aligned {text, romaji} Ruby pairs.
    std::vector<LyricWord> words;
    bool isInterlude = false;
};

/// Parsed lyrics for a track. Pure value type; safe to build on a worker thread and move to UI.
struct Lyrics {
    std::vector<LyricLine> lines;
    bool synced = false;     ///< True when lines carry valid timestamps.
    bool wordSynced = false; ///< True when at least one line carries per-word timestamps.
    std::int64_t offsetMs = 0;

    [[nodiscard]] bool empty() const noexcept { return lines.empty(); }

    /// Index of the active line at `positionSeconds` (advanced by `leadSeconds`, e.g. 0.12 s per
    /// DESIGN_SYSTEM §9.3), or -1 if unsynced or before the first timestamp.
    [[nodiscard]] int lineIndexAt(double positionSeconds, double leadSeconds = 0.0) const noexcept;
};

} // namespace opus::lyrics
