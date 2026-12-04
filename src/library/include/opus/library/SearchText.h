// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>
#include <string_view>

namespace opus::library {

/// Lower-cases ASCII, folds full-width ASCII forms (U+FF01..U+FF5E, U+3000) and common Latin
/// diacritics into plain lowercase UTF-8 for case/width-insensitive matching.
[[nodiscard]] std::string normalizeSearchText(std::string_view utf8);

/// Produces space-separated phonetic tokens for CJK and Japanese Kana in `utf8`:
/// - Hiragana / Katakana runs become Hepburn Romaji (e.g. "せんぼんざくら" -> "senbonzakura").
/// - Hanzi runs become concatenated full Pinyin and initials (e.g. "青花瓷" -> "qinghuaci qhc").
[[nodiscard]] std::string toPhoneticTokens(std::string_view utf8);

/// Builds the combined searchable text for a track (normalized metadata + phonetic tokens).
[[nodiscard]] std::string buildSearchKey(std::string_view title, std::string_view artist,
                                         std::string_view album, std::string_view mapper,
                                         std::string_view altTitle = {}, std::string_view altArtist = {});

} // namespace opus::library
