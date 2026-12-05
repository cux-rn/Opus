// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/core/Result.h"
#include "opus/lyrics/Lyrics.h"

#include <filesystem>
#include <string>
#include <string_view>

namespace opus::lyrics {

/// Parses LRC (standard, multi-timestamp, bilingual paired timestamps, [offset:ms], enhanced
/// <mm:ss.xx> word-by-word) or falls back to unsynced plain-text lines.
/// Inserts interlude items before any lyric line preceded by a gap >= 4 seconds (DESIGN_SYSTEM §9.3).
/// [thread: any]
[[nodiscard]] Lyrics parseLrc(std::string_view text);

/// Parses Apple Music / W3C TTML timed text (`.ttml`) with per-word `<span>` timestamps and
/// `ttm:role="x-translation"` / `x-roman` translations. Pure C++, zero external XML dependencies.
/// [thread: any]
[[nodiscard]] Lyrics parseTtml(std::string_view xml);

/// Parses NetEase Cloud Music word-by-word YRC lyrics (`.yrc`: `[lineMs,durMs](wordMs,durMs,0)word`).
/// Skips JSON credit header lines automatically.
/// [thread: any]
[[nodiscard]] Lyrics parseYrc(std::string_view text);

/// Auto-detects TTML, YRC, or LRC/plain-text format and parses accordingly.
/// [thread: any]
[[nodiscard]] Lyrics parseLyrics(std::string_view text);

/// Reads a `.ttml` / `.yrc` / `.lrc` / plain-text lyric file and returns its decoded UTF-8 text.
/// [thread: worker]
[[nodiscard]] Result<std::string> readLyricsFileText(const std::filesystem::path& lyricPath);

/// Reads a sidecar `<stem>.ttml`, `<stem>.yrc`, or `<stem>.lrc` file next to `audioPath` and returns
/// its decoded UTF-8 text (preferring richer word-synced formats first).
/// [thread: worker]
[[nodiscard]] Result<std::string> readSidecarLyricsText(const std::filesystem::path& audioPath);

/// Reads and parses a `.ttml` / `.yrc` / `.lrc` / plain-text lyric file directly
/// (UTF-8, UTF-8 BOM, UTF-16LE/BE).
/// [thread: worker]
[[nodiscard]] Result<Lyrics> loadLyricsFile(const std::filesystem::path& lyricPath);

/// Reads and parses a sidecar `<stem>.ttml`, `<stem>.yrc`, or `<stem>.lrc` file next to `audioPath`
/// (preferring richer word-synced formats first). Returns ErrorCode::NotFound when none exists.
/// [thread: worker]
[[nodiscard]] Result<Lyrics> loadSidecarLyrics(const std::filesystem::path& audioPath);

} // namespace opus::lyrics
