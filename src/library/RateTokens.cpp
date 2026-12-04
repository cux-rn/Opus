// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/library/RateTokens.h"

#include <array>
#include <charconv>
#include <cstddef>
#include <span>
#include <string>

namespace opus::library {

namespace {

constexpr double kMinRate = 0.25;
constexpr double kMaxRate = 4.0;

constexpr char toLowerAscii(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

constexpr bool isDigit(char c) noexcept {
    return c >= '0' && c <= '9';
}

constexpr bool isAlpha(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

constexpr bool isWord(char c) noexcept {
    return isAlpha(c) || isDigit(c) || c == '_';
}

constexpr bool isSpace(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
}

constexpr bool isDecSep(char c) noexcept {
    return c == '.' || c == ',';
}

bool isWordBoundary(std::string_view s, std::size_t pos) noexcept {
    const bool left = pos > 0 && isWord(s[pos - 1]);
    const bool right = pos < s.size() && isWord(s[pos]);
    return left != right;
}

bool startsWithIcase(std::string_view s, std::size_t pos, std::string_view lit) noexcept {
    if (pos + lit.size() > s.size()) {
        return false;
    }
    for (std::size_t i = 0; i < lit.size(); ++i) {
        if (toLowerAscii(s[pos + i]) != lit[i]) {
            return false;
        }
    }
    return true;
}

bool equalsIcase(std::string_view s, std::string_view lit) noexcept {
    return s.size() == lit.size() && startsWithIcase(s, 0, lit);
}

std::size_t skipSpaces(std::string_view s, std::size_t pos) noexcept {
    while (pos < s.size() && isSpace(s[pos])) {
        ++pos;
    }
    return pos;
}

double parseNumber(std::string_view num) noexcept {
    char buf[48];
    const std::size_t len = num.size() < sizeof(buf) - 1 ? num.size() : sizeof(buf) - 1;
    for (std::size_t i = 0; i < len; ++i) {
        buf[i] = num[i] == ',' ? '.' : num[i];
    }
    buf[len] = '\0';
    double value = 0.0;
    const auto [ptr, ec] = std::from_chars(buf, buf + len, value);
    return ec == std::errc() ? value : 0.0;
}

/// Scans `\d+(?:[.,]\d+)?` starting at `pos`. Returns `pos` on failure.
std::size_t scanDecimal(std::string_view s, std::size_t pos) noexcept {
    if (pos >= s.size() || !isDigit(s[pos])) {
        return pos;
    }
    std::size_t i = pos;
    while (i < s.size() && isDigit(s[i])) {
        ++i;
    }
    if (i + 1 < s.size() && isDecSep(s[i]) && isDigit(s[i + 1])) {
        ++i;
        while (i < s.size() && isDigit(s[i])) {
            ++i;
        }
    }
    return i;
}

std::optional<RateToken> accept(double rate, int rule) noexcept {
    if (rate >= kMinRate && rate <= kMaxRate) {
        return RateToken{rate, rule};
    }
    return std::nullopt;
}

/// Rule 3: `^audio[ _-]?(\d{2,3})\.\w+$` (scale 0.01)
std::optional<RateToken> matchRule3(std::string_view s) noexcept {
    if (!startsWithIcase(s, 0, "audio")) {
        return std::nullopt;
    }
    std::size_t i = 5;
    if (i < s.size() && (s[i] == ' ' || s[i] == '_' || s[i] == '-')) {
        ++i;
    }
    const std::size_t numStart = i;
    while (i < s.size() && isDigit(s[i])) {
        ++i;
    }
    const std::size_t digits = i - numStart;
    if (digits < 2 || digits > 3 || i >= s.size() || s[i] != '.') {
        return std::nullopt;
    }
    ++i;
    if (i >= s.size()) {
        return std::nullopt;
    }
    for (std::size_t k = i; k < s.size(); ++k) {
        if (!isWord(s[k])) {
            return std::nullopt;
        }
    }
    return accept(parseNumber(s.substr(numStart, digits)) * 0.01, 3);
}

/// Rule 4: `^(\d(?:[.,]\d+)?)\.(?:ogg|mp3|wav|flac|m4a|opus)$` (scale 1.0)
std::optional<RateToken> matchRule4(std::string_view s) noexcept {
    if (s.empty() || !isDigit(s[0])) {
        return std::nullopt;
    }
    std::size_t i = 1;
    if (i + 1 < s.size() && isDecSep(s[i]) && isDigit(s[i + 1])) {
        ++i;
        while (i < s.size() && isDigit(s[i])) {
            ++i;
        }
    }
    if (i >= s.size() || s[i] != '.') {
        return std::nullopt;
    }
    const std::string_view ext = s.substr(i + 1);
    static constexpr std::array<std::string_view, 6> kExts{"ogg", "mp3", "wav", "flac", "m4a", "opus"};
    bool extOk = false;
    for (std::string_view candidate : kExts) {
        if (equalsIcase(ext, candidate)) {
            extOk = true;
            break;
        }
    }
    if (!extOk) {
        return std::nullopt;
    }
    return accept(parseNumber(s.substr(0, i)), 4);
}

/// Rule 1: `(?:^|[^\w.])(\d+(?:[.,]\d+)?)\s*x(?![a-z])` (scale 1.0)
std::optional<RateToken> matchRule1(std::string_view s) noexcept {
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (!isDigit(s[i])) {
            continue;
        }
        if (i > 0 && (isWord(s[i - 1]) || s[i - 1] == '.')) {
            continue;
        }
        const std::size_t numEnd = scanDecimal(s, i);
        const std::size_t xPos = skipSpaces(s, numEnd);
        if (xPos < s.size() && toLowerAscii(s[xPos]) == 'x' &&
            (xPos + 1 == s.size() || !isAlpha(s[xPos + 1]))) {
            // Preserve exact regex_search behavior: first match wins or falls through to next rule.
            return accept(parseNumber(s.substr(i, numEnd - i)), 1);
        }
    }
    return std::nullopt;
}

/// Rule 2: `(?:^|[^a-z])x\s*(\d+(?:[.,]\d+)?)(?![\d.,])` (scale 1.0)
std::optional<RateToken> matchRule2(std::string_view s) noexcept {
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (toLowerAscii(s[i]) != 'x') {
            continue;
        }
        if (i > 0 && isAlpha(s[i - 1])) {
            continue;
        }
        const std::size_t numStart = skipSpaces(s, i + 1);
        if (numStart >= s.size() || !isDigit(s[numStart])) {
            continue;
        }
        const std::size_t numEnd = scanDecimal(s, numStart);
        if (numEnd == s.size() || (!isDigit(s[numEnd]) && !isDecSep(s[numEnd]))) {
            return accept(parseNumber(s.substr(numStart, numEnd - numStart)), 2);
        }
    }
    return std::nullopt;
}

/// Rule 5: `[_ ](\d[.,]\d+)(?:_p)?\.\w+$` (scale 1.0)
std::optional<RateToken> matchRule5(std::string_view s) noexcept {
    const std::size_t dot = s.rfind('.');
    if (dot == std::string_view::npos || dot == 0 || dot + 1 >= s.size()) {
        return std::nullopt;
    }
    for (std::size_t k = dot + 1; k < s.size(); ++k) {
        if (!isWord(s[k])) {
            return std::nullopt;
        }
    }
    std::size_t end = dot;
    if (end >= 2 && s[end - 2] == '_' && toLowerAscii(s[end - 1]) == 'p') {
        end -= 2;
    }
    std::size_t fracStart = end;
    while (fracStart > 0 && isDigit(s[fracStart - 1])) {
        --fracStart;
    }
    if (fracStart == end || fracStart < 3) {
        return std::nullopt;
    }
    if (!isDecSep(s[fracStart - 1]) || !isDigit(s[fracStart - 2])) {
        return std::nullopt;
    }
    const char prefix = s[fracStart - 3];
    if (prefix != '_' && prefix != ' ') {
        return std::nullopt;
    }
    const std::size_t numStart = fracStart - 2;
    return accept(parseNumber(s.substr(numStart, end - numStart)), 5);
}

/// Rule 6: `\[(\d(?:[.,]\d+)?)\]` (scale 1.0)
std::optional<RateToken> matchRule6(std::string_view s) noexcept {
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '[' || i + 2 >= s.size() || !isDigit(s[i + 1])) {
            continue;
        }
        std::size_t j = i + 2;
        if (j + 1 < s.size() && isDecSep(s[j]) && isDigit(s[j + 1])) {
            ++j;
            while (j < s.size() && isDigit(s[j])) {
                ++j;
            }
        }
        if (j < s.size() && s[j] == ']') {
            return accept(parseNumber(s.substr(i + 1, j - (i + 1))), 6);
        }
    }
    return std::nullopt;
}

bool hasWordIcase(std::string_view s, std::string_view word) noexcept {
    for (std::size_t i = 0; i + word.size() <= s.size(); ++i) {
        if (startsWithIcase(s, i, word) && isWordBoundary(s, i) && isWordBoundary(s, i + word.size())) {
            return true;
        }
    }
    return false;
}

bool containsIcase(std::string_view s, std::string_view needle) noexcept {
    for (std::size_t i = 0; i + needle.size() <= s.size(); ++i) {
        if (startsWithIcase(s, i, needle)) {
            return true;
        }
    }
    return false;
}

bool matchOptionalWordSuffix(std::string_view s, std::size_t start,
                             std::span<const std::string_view> prefixes,
                             std::span<const std::string_view> suffixes, bool suffixRequired) noexcept {
    for (std::size_t i = start; i < s.size(); ++i) {
        if (!isWordBoundary(s, i)) {
            continue;
        }
        for (std::string_view pre : prefixes) {
            if (!startsWithIcase(s, i, pre)) {
                continue;
            }
            const std::size_t afterPre = i + pre.size();
            const std::size_t afterSpace = skipSpaces(s, afterPre);
            for (std::string_view suf : suffixes) {
                if (startsWithIcase(s, afterSpace, suf)) {
                    const std::size_t endPos = afterSpace + suf.size();
                    if (endPos < s.size() && suf == "ver" && s[endPos] == '.') {
                        if (isWordBoundary(s, endPos + 1)) {
                            return true;
                        }
                    }
                    if (isWordBoundary(s, endPos)) {
                        return true;
                    }
                }
            }
            if (!suffixRequired && isWordBoundary(s, afterPre)) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

std::optional<RateToken> rateFromAudioName(std::string_view fileName) {
    if (auto r = matchRule3(fileName)) {
        return r;
    }
    if (auto r = matchRule4(fileName)) {
        return r;
    }
    if (auto r = matchRule1(fileName)) {
        return r;
    }
    if (auto r = matchRule2(fileName)) {
        return r;
    }
    return matchRule5(fileName);
}

std::optional<RateToken> rateFromVersion(std::string_view version) {
    if (auto r = matchRule1(version)) {
        return r;
    }
    if (auto r = matchRule2(version)) {
        return r;
    }
    return matchRule6(version);
}

std::optional<double> bpmFromName(std::string_view text) {
    // `(\d{2,3}(?:[.,]\d+)?)\s*bpm`
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (!isDigit(text[i])) {
            continue;
        }
        for (std::size_t len = 3; len >= 2; --len) {
            if (i + len > text.size()) {
                continue;
            }
            bool allDigits = true;
            for (std::size_t k = 0; k < len; ++k) {
                if (!isDigit(text[i + k])) {
                    allDigits = false;
                    break;
                }
            }
            if (!allDigits) {
                continue;
            }
            std::size_t numEnd = i + len;
            if (numEnd + 1 < text.size() && isDecSep(text[numEnd]) && isDigit(text[numEnd + 1])) {
                ++numEnd;
                while (numEnd < text.size() && isDigit(text[numEnd])) {
                    ++numEnd;
                }
            }
            const std::size_t bpmPos = skipSpaces(text, numEnd);
            if (startsWithIcase(text, bpmPos, "bpm")) {
                return parseNumber(text.substr(i, numEnd - i));
            }
        }
    }
    return std::nullopt;
}

PitchMode pitchHint(std::string_view text) {
    // Raised: `pitch\s*(raised|up|shifted)|_p\.\w+$|\bnc\b|nightcore`
    if (containsIcase(text, "nightcore") || hasWordIcase(text, "nc")) {
        return PitchMode::Raised;
    }
    if (const std::size_t dot = text.rfind('.'); dot != std::string_view::npos && dot >= 2 &&
                                                 dot + 1 < text.size() && text[dot - 2] == '_' &&
                                                 toLowerAscii(text[dot - 1]) == 'p') {
        bool allWord = true;
        for (std::size_t k = dot + 1; k < text.size(); ++k) {
            if (!isWord(text[k])) {
                allWord = false;
                break;
            }
        }
        if (allWord) {
            return PitchMode::Raised;
        }
    }
    for (std::size_t i = 0; i + 5 <= text.size(); ++i) {
        if (startsWithIcase(text, i, "pitch")) {
            const std::size_t p = skipSpaces(text, i + 5);
            if (startsWithIcase(text, p, "raised") || startsWithIcase(text, p, "up") ||
                startsWithIcase(text, p, "shifted")) {
                return PitchMode::Raised;
            }
        }
    }

    // Preserved: `\bdt\b|pitch\s*(kept|preserved|unchanged)|no\s*pitch`
    if (hasWordIcase(text, "dt")) {
        return PitchMode::Preserved;
    }
    for (std::size_t i = 0; i + 2 <= text.size(); ++i) {
        if (startsWithIcase(text, i, "pitch")) {
            const std::size_t p = skipSpaces(text, i + 5);
            if (startsWithIcase(text, p, "kept") || startsWithIcase(text, p, "preserved") ||
                startsWithIcase(text, p, "unchanged")) {
                return PitchMode::Preserved;
            }
        } else if (startsWithIcase(text, i, "no")) {
            const std::size_t p = skipSpaces(text, i + 2);
            if (startsWithIcase(text, p, "pitch")) {
                return PitchMode::Preserved;
            }
        }
    }
    return PitchMode::Unknown;
}

CutHint cutHint(std::string_view text) {
    static constexpr std::array<std::string_view, 1> kTvPre{"tv"};
    static constexpr std::array<std::string_view, 4> kTvSuf{"size", "version", "ver", "edit"};
    if (matchOptionalWordSuffix(text, 0, kTvPre, kTvSuf, true)) {
        return CutHint::TvSize;
    }

    static constexpr std::array<std::string_view, 3> kExtPre{"extended", "long", "full"};
    static constexpr std::array<std::string_view, 3> kExtSuf{"version", "ver", "mix"};
    if (matchOptionalWordSuffix(text, 0, kExtPre, kExtSuf, false)) {
        return CutHint::Extended;
    }

    static constexpr std::array<std::string_view, 4> kCutPre{"cut", "short", "game", "radio"};
    static constexpr std::array<std::string_view, 3> kCutSuf{"version", "ver", "edit"};
    if (matchOptionalWordSuffix(text, 0, kCutPre, kCutSuf, false)) {
        return CutHint::Cut;
    }

    return CutHint::None;
}

} // namespace opus::library
