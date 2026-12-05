// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/lyrics/Lyrics.h"

#include <string>
#include <string_view>

namespace opus::lyrics {

/// Returns true when `utf8` contains at least one Japanese Hiragana or Katakana code point
/// (ensuring pure Chinese or English lines are never mis-converted as Japanese).
/// [thread: any]
[[nodiscard]] bool containsJapaneseKana(std::string_view utf8) noexcept;

/// Converts Japanese Hiragana/Katakana runs in `utf8` into spaced Hepburn Romaji while preserving
/// existing Latin words, spaces, and punctuation.
/// [thread: any]
[[nodiscard]] std::string kanaToRomaji(std::string_view utf8);

/// Populates `line.romaji` on every non-interlude Japanese line in `lyrics`.
/// On Windows, uses the built-in `MSIME.Japan` (`IFELanguage`) morphological analyzer when present
/// to resolve Kanji readings + word boundaries offline, gracefully falling back to `kanaToRomaji`.
/// [thread: worker]
void populateJapaneseRomaji(Lyrics& lyrics);

} // namespace opus::lyrics
