// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/lyrics/Lyrics.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace opus::lyrics {

/// Editable single lyric line used by the interactive Tap-to-Sync Lyrics Studio.
struct DraftLyricLine {
    std::string text;
    /// Timestamp in milliseconds, or -1 if unstamped yet.
    std::int64_t timeMs = -1;
};

/// Formats milliseconds (clamped >= 0) as a standard LRC timestamp `[MM:SS.xx]`.
[[nodiscard]] std::string formatLrcTimestamp(std::int64_t ms);

/// Serializes parsed `Lyrics` back into UTF-8 LRC text (preserving bilingual translation lines).
[[nodiscard]] std::string serializeLrc(const Lyrics& lyrics);

/// Splits raw text or existing LRC into editable draft lines, extracting any leading `[MM:SS.xx]`
/// timestamp while preserving plain text lines as unstamped (`timeMs = -1`).
[[nodiscard]] std::vector<DraftLyricLine> parseDraftLines(std::string_view text);

/// Serializes draft lines into standard UTF-8 LRC text; unstamped lines are preserved as plain text.
[[nodiscard]] std::string formatDraftLines(const std::vector<DraftLyricLine>& lines);

} // namespace opus::lyrics
