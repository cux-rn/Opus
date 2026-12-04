// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/library/SearchText.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace opus::library {

namespace {

#include "PinyinTable.inc"

/// Decodes UTF-8 into Unicode code points; malformed bytes are skipped cleanly.
std::vector<char32_t> decodeUtf8(std::string_view utf8) {
    std::vector<char32_t> out;
    out.reserve(utf8.size());
    std::size_t i = 0;
    const std::size_t n = utf8.size();
    while (i < n) {
        const auto b0 = static_cast<unsigned char>(utf8[i]);
        if (b0 < 0x80u) {
            out.push_back(static_cast<char32_t>(b0));
            ++i;
        } else if ((b0 & 0xE0u) == 0xC0u && i + 1 < n) {
            const auto b1 = static_cast<unsigned char>(utf8[i + 1]);
            if ((b1 & 0xC0u) == 0x80u) {
                out.push_back(((static_cast<char32_t>(b0 & 0x1Fu) << 6) | static_cast<char32_t>(b1 & 0x3Fu)));
                i += 2;
            } else {
                ++i;
            }
        } else if ((b0 & 0xF0u) == 0xE0u && i + 2 < n) {
            const auto b1 = static_cast<unsigned char>(utf8[i + 1]);
            const auto b2 = static_cast<unsigned char>(utf8[i + 2]);
            if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u) {
                out.push_back((static_cast<char32_t>(b0 & 0x0Fu) << 12) |
                              (static_cast<char32_t>(b1 & 0x3Fu) << 6) | static_cast<char32_t>(b2 & 0x3Fu));
                i += 3;
            } else {
                ++i;
            }
        } else if ((b0 & 0xF8u) == 0xF0u && i + 3 < n) {
            const auto b1 = static_cast<unsigned char>(utf8[i + 1]);
            const auto b2 = static_cast<unsigned char>(utf8[i + 2]);
            const auto b3 = static_cast<unsigned char>(utf8[i + 3]);
            if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u && (b3 & 0xC0u) == 0x80u) {
                out.push_back((static_cast<char32_t>(b0 & 0x07u) << 18) |
                              (static_cast<char32_t>(b1 & 0x3Fu) << 12) |
                              (static_cast<char32_t>(b2 & 0x3Fu) << 6) | static_cast<char32_t>(b3 & 0x3Fu));
                i += 4;
            } else {
                ++i;
            }
        } else {
            ++i;
        }
    }
    return out;
}

void appendUtf8(std::string& out, char32_t cp) {
    if (cp < 0x80u) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800u) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000u) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

char32_t foldLatinDiacritic(char32_t cp) {
    if (cp >= U'A' && cp <= U'Z') {
        return cp + (U'a' - U'A');
    }
    if (cp >= 0xFF01u && cp <= 0xFF5Eu) {
        const char32_t ascii = cp - 0xFEE0u;
        return (ascii >= U'A' && ascii <= U'Z') ? (ascii + (U'a' - U'A')) : ascii;
    }
    if (cp == 0x3000u) {
        return U' ';
    }
    // Common Latin-1 Supplement diacritics (À..ÿ).
    switch (cp) {
    case 0x00C0:
    case 0x00C1:
    case 0x00C2:
    case 0x00C3:
    case 0x00C4:
    case 0x00C5:
    case 0x00E0:
    case 0x00E1:
    case 0x00E2:
    case 0x00E3:
    case 0x00E4:
    case 0x00E5:
        return U'a';
    case 0x00C7:
    case 0x00E7:
        return U'c';
    case 0x00C8:
    case 0x00C9:
    case 0x00CA:
    case 0x00CB:
    case 0x00E8:
    case 0x00E9:
    case 0x00EA:
    case 0x00EB:
        return U'e';
    case 0x00CC:
    case 0x00CD:
    case 0x00CE:
    case 0x00CF:
    case 0x00EC:
    case 0x00ED:
    case 0x00EE:
    case 0x00EF:
        return U'i';
    case 0x00D1:
    case 0x00F1:
        return U'n';
    case 0x00D2:
    case 0x00D3:
    case 0x00D4:
    case 0x00D5:
    case 0x00D6:
    case 0x00D8:
    case 0x00F2:
    case 0x00F3:
    case 0x00F4:
    case 0x00F5:
    case 0x00F6:
    case 0x00F8:
        return U'o';
    case 0x00D9:
    case 0x00DA:
    case 0x00DB:
    case 0x00DC:
    case 0x00F9:
    case 0x00FA:
    case 0x00FB:
    case 0x00FC:
        return U'u';
    case 0x00DD:
    case 0x00FD:
    case 0x00FF:
        return U'y';
    default:
        return cp;
    }
}

/// Converts Katakana (U+30A1..U+30F6) to Hiragana (U+3041..U+3096); returns 0 if not Kana.
char32_t toHiragana(char32_t cp) {
    if (cp >= 0x3041u && cp <= 0x3096u) {
        return cp;
    }
    if (cp >= 0x30A1u && cp <= 0x30F6u) {
        return cp - 0x60u;
    }
    if (cp == 0x30FCu) {
        return cp; // Prolonged sound mark (ー).
    }
    return 0;
}

std::string_view kanaDigraph(char32_t first, char32_t second) {
    // Small y-vowels: ゃ (3083), ゅ (3085), ょ (3087)
    // Small vowels for loanwords: ぁ (3041), ぃ (3043), ぅ (3045), ぇ (3047), ぉ (3049)
    switch (first) {
    case 0x304D: // き
        if (second == 0x3083) {
            return "kya";
        }
        if (second == 0x3085) {
            return "kyu";
        }
        if (second == 0x3087) {
            return "kyo";
        }
        break;
    case 0x304E: // ぎ
        if (second == 0x3083) {
            return "gya";
        }
        if (second == 0x3085) {
            return "gyu";
        }
        if (second == 0x3087) {
            return "gyo";
        }
        break;
    case 0x3057: // し
        if (second == 0x3083) {
            return "sha";
        }
        if (second == 0x3085) {
            return "shu";
        }
        if (second == 0x3087) {
            return "sho";
        }
        if (second == 0x3047) {
            return "she";
        }
        break;
    case 0x3058: // じ
        if (second == 0x3083) {
            return "ja";
        }
        if (second == 0x3085) {
            return "ju";
        }
        if (second == 0x3087) {
            return "jo";
        }
        if (second == 0x3047) {
            return "je";
        }
        break;
    case 0x3061: // ち
        if (second == 0x3083) {
            return "cha";
        }
        if (second == 0x3085) {
            return "chu";
        }
        if (second == 0x3087) {
            return "cho";
        }
        if (second == 0x3047) {
            return "che";
        }
        break;
    case 0x3062: // ぢ
        if (second == 0x3083) {
            return "ja";
        }
        if (second == 0x3085) {
            return "ju";
        }
        if (second == 0x3087) {
            return "jo";
        }
        break;
    case 0x306B: // に
        if (second == 0x3083) {
            return "nya";
        }
        if (second == 0x3085) {
            return "nyu";
        }
        if (second == 0x3087) {
            return "nyo";
        }
        break;
    case 0x3072: // ひ
        if (second == 0x3083) {
            return "hya";
        }
        if (second == 0x3085) {
            return "hyu";
        }
        if (second == 0x3087) {
            return "hyo";
        }
        break;
    case 0x3073: // び
        if (second == 0x3083) {
            return "bya";
        }
        if (second == 0x3085) {
            return "byu";
        }
        if (second == 0x3087) {
            return "byo";
        }
        break;
    case 0x3074: // ぴ
        if (second == 0x3083) {
            return "pya";
        }
        if (second == 0x3085) {
            return "pyu";
        }
        if (second == 0x3087) {
            return "pyo";
        }
        break;
    case 0x307F: // み
        if (second == 0x3083) {
            return "mya";
        }
        if (second == 0x3085) {
            return "myu";
        }
        if (second == 0x3087) {
            return "myo";
        }
        break;
    case 0x308A: // り
        if (second == 0x3083) {
            return "rya";
        }
        if (second == 0x3085) {
            return "ryu";
        }
        if (second == 0x3087) {
            return "ryo";
        }
        break;
    case 0x3075: // ふ
        if (second == 0x3041) {
            return "fa";
        }
        if (second == 0x3043) {
            return "fi";
        }
        if (second == 0x3047) {
            return "fe";
        }
        if (second == 0x3049) {
            return "fo";
        }
        break;
    case 0x3066: // て
        if (second == 0x3043) {
            return "ti";
        }
        if (second == 0x3085) {
            return "tyu";
        }
        break;
    case 0x3067: // で
        if (second == 0x3043) {
            return "di";
        }
        if (second == 0x3085) {
            return "dyu";
        }
        break;
    case 0x3046: // う
        if (second == 0x3043) {
            return "wi";
        }
        if (second == 0x3047) {
            return "we";
        }
        if (second == 0x3049) {
            return "wo";
        }
        break;
    case 0x3094: // ゔ (ヴ)
        if (second == 0x3041) {
            return "va";
        }
        if (second == 0x3043) {
            return "vi";
        }
        if (second == 0x3047) {
            return "ve";
        }
        if (second == 0x3049) {
            return "vo";
        }
        break;
    case 0x3064: // つ
        if (second == 0x3041) {
            return "tsa";
        }
        if (second == 0x3043) {
            return "tsi";
        }
        if (second == 0x3047) {
            return "tse";
        }
        if (second == 0x3049) {
            return "tso";
        }
        break;
    default:
        break;
    }
    return {};
}

std::string_view kanaMonograph(char32_t h) {
    // Indexed from U+3041 ('ぁ') to U+3096 ('ゖ'), 86 entries.
    static constexpr std::array<std::string_view, 86> kTable = {
        "a",  "a",  "i",   "i",  "u",  "u",   "e",  "e",  "o",  "o",  // ぁあぃいぅうぇえぉお
        "ka", "ga", "ki",  "gi", "ku", "gu",  "ke", "ge", "ko", "go", // かがきぎくぐけげこご
        "sa", "za", "shi", "ji", "su", "zu",  "se", "ze", "so", "zo", // さざしじすずせぜそぞ
        "ta", "da", "chi", "ji", "",   "tsu", "zu", "te", "de", "to", // ただちぢっつづてでと
        "do", "na", "ni",  "nu", "ne", "no",  "ha", "ba", "pa", "hi", // どなにぬねのはばぱひ
        "bi", "pi", "fu",  "bu", "pu", "he",  "be", "pe", "ho", "bo", // びぴふぶぷへべぺほぼ
        "po", "ma", "mi",  "mu", "me", "mo",  "ya", "ya", "yu", "yu", // ぽまみむめもゃやゅゆ
        "yo", "yo", "ra",  "ri", "ru", "re",  "ro", "wa", "wa", "wi", // ょよらりるれろゎわゐ
        "we", "wo", "n",   "vu", "ka", "ke",                          // ゑをんゔゕゖ
    };
    if (h >= 0x3041u && h <= 0x3096u) {
        return kTable[static_cast<std::size_t>(h - 0x3041u)];
    }
    return {};
}

const char* lookupPinyin(char32_t cp) {
    const auto* begin = std::begin(kHanziPinyinTable);
    const auto* end = std::end(kHanziPinyinTable);
    const auto* it = std::lower_bound(begin, end, cp,
                                      [](const HanziPinyinEntry& e, char32_t v) { return e.codepoint < v; });
    if (it != end && it->codepoint == cp) {
        return it->pinyin;
    }
    return nullptr;
}

void appendToken(std::string& dst, std::string_view token) {
    if (token.empty()) {
        return;
    }
    if (!dst.empty() && dst.back() != ' ') {
        dst.push_back(' ');
    }
    dst.append(token);
}

bool isConsonant(char c) {
    return c >= 'a' && c <= 'z' && c != 'a' && c != 'e' && c != 'i' && c != 'o' && c != 'u';
}

} // namespace

std::string normalizeSearchText(std::string_view utf8) {
    const std::vector<char32_t> cps = decodeUtf8(utf8);
    std::string out;
    out.reserve(utf8.size());
    for (const char32_t cp : cps) {
        appendUtf8(out, foldLatinDiacritic(cp));
    }
    return out;
}

std::string toPhoneticTokens(std::string_view utf8) {
    const std::vector<char32_t> cps = decodeUtf8(utf8);
    std::string out;
    std::size_t i = 0;
    const std::size_t n = cps.size();

    while (i < n) {
        // 1. Japanese Kana run -> Hepburn Romaji.
        if (toHiragana(cps[i]) != 0) {
            std::string romaji;
            bool geminate = false;
            while (i < n) {
                const char32_t h = toHiragana(cps[i]);
                if (h == 0) {
                    break;
                }
                if (h == 0x3063u) { // Small tsu (っ / ッ) doubles the following consonant.
                    geminate = true;
                    ++i;
                    continue;
                }
                if (h == 0x30FCu) { // Prolonged sound mark (ー).
                    if (!romaji.empty()) {
                        const char last = romaji.back();
                        if (last == 'a' || last == 'i' || last == 'u' || last == 'e' || last == 'o') {
                            romaji.push_back(last);
                        }
                    }
                    ++i;
                    continue;
                }
                std::string_view syl;
                if (i + 1 < n) {
                    const char32_t nextH = toHiragana(cps[i + 1]);
                    if (nextH != 0) {
                        syl = kanaDigraph(h, nextH);
                        if (!syl.empty()) {
                            i += 2;
                        }
                    }
                }
                if (syl.empty()) {
                    syl = kanaMonograph(h);
                    ++i;
                }
                if (!syl.empty()) {
                    if (geminate && isConsonant(syl.front())) {
                        romaji.push_back(syl.front() == 'c' ? 't' : syl.front());
                    }
                    geminate = false;
                    romaji.append(syl);
                }
            }
            appendToken(out, romaji);
            continue;
        }

        // 2. Hanzi run -> concatenated full Pinyin + initials acronym.
        if (const char* firstPy = lookupPinyin(cps[i]); firstPy != nullptr) {
            std::string joined;
            std::string initials;
            int count = 0;
            while (i < n) {
                const char* py = lookupPinyin(cps[i]);
                if (py == nullptr) {
                    break;
                }
                joined.append(py);
                initials.push_back(py[0]);
                ++count;
                ++i;
            }
            appendToken(out, joined);
            if (count >= 2) {
                appendToken(out, initials);
            }
            continue;
        }

        ++i;
    }

    return out;
}

std::string buildSearchKey(std::string_view title, std::string_view artist, std::string_view album,
                           std::string_view mapper, std::string_view altTitle, std::string_view altArtist) {
    std::string key;
    auto addField = [&](std::string_view field) {
        if (field.empty()) {
            return;
        }
        appendToken(key, normalizeSearchText(field));
        const std::string phonetic = toPhoneticTokens(field);
        if (!phonetic.empty()) {
            appendToken(key, phonetic);
        }
    };
    addField(title);
    addField(artist);
    addField(album);
    addField(mapper);
    addField(altTitle);
    addField(altArtist);
    return key;
}

} // namespace opus::library
