// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/lyrics/LrcParser.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace opus::lyrics {

namespace {

constexpr std::int64_t kInterludeMinGapMs = 4000;
constexpr std::int64_t kDefaultTailDurationMs = 5000;

std::string_view trim(std::string_view sv) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r')) {
        sv.remove_suffix(1);
    }
    return sv;
}

bool isDigit(char c) noexcept {
    return c >= '0' && c <= '9';
}

/// Parses `mm:ss`, `mm:ss.xx`, `mm:ss.xxx`, or `mm:ss:xx` into milliseconds.
std::optional<std::int64_t> parseTimestamp(std::string_view body) noexcept {
    const std::size_t colon = body.find(':');
    if (colon == std::string_view::npos || colon == 0 || colon + 1 >= body.size()) {
        return std::nullopt;
    }
    std::int64_t minutes = 0;
    for (std::size_t i = 0; i < colon; ++i) {
        if (!isDigit(body[i])) {
            return std::nullopt;
        }
        minutes = minutes * 10 + (body[i] - '0');
        if (minutes > 100000) {
            return std::nullopt;
        }
    }

    const std::string_view rest = body.substr(colon + 1);
    std::size_t fracPos = rest.find('.');
    if (fracPos == std::string_view::npos) {
        fracPos = rest.find(':');
    }
    const std::string_view secPart = fracPos == std::string_view::npos ? rest : rest.substr(0, fracPos);
    if (secPart.empty() || secPart.size() > 2) {
        return std::nullopt;
    }
    std::int64_t seconds = 0;
    for (const char c : secPart) {
        if (!isDigit(c)) {
            return std::nullopt;
        }
        seconds = seconds * 10 + (c - '0');
    }

    std::int64_t millis = 0;
    if (fracPos != std::string_view::npos) {
        const std::string_view frac = rest.substr(fracPos + 1);
        if (frac.empty()) {
            return std::nullopt;
        }
        std::int64_t scale = 100;
        for (std::size_t i = 0; i < frac.size(); ++i) {
            if (!isDigit(frac[i])) {
                return std::nullopt;
            }
            if (scale > 0) {
                millis += (frac[i] - '0') * scale;
                scale /= 10;
            }
        }
    }
    return (minutes * 60 + seconds) * 1000 + millis;
}

/// Checks for `[offset:+/-ms]` metadata tag.
std::optional<std::int64_t> parseOffsetTag(std::string_view body) noexcept {
    if (body.size() < 8) {
        return std::nullopt;
    }
    auto eqLower = [](char a, char b) noexcept {
        return std::tolower(static_cast<unsigned char>(a)) == b;
    };
    constexpr std::string_view kPrefix = "offset:";
    for (std::size_t i = 0; i < kPrefix.size(); ++i) {
        if (!eqLower(body[i], kPrefix[i])) {
            return std::nullopt;
        }
    }
    const std::string_view val = trim(body.substr(kPrefix.size()));
    if (val.empty()) {
        return std::nullopt;
    }
    std::size_t idx = 0;
    bool negative = false;
    if (val[0] == '-' || val[0] == '+') {
        negative = (val[0] == '-');
        idx = 1;
    }
    if (idx >= val.size()) {
        return std::nullopt;
    }
    std::int64_t number = 0;
    for (; idx < val.size(); ++idx) {
        if (!isDigit(val[idx])) {
            return std::nullopt;
        }
        number = number * 10 + (val[idx] - '0');
        if (number > 3600000) {
            return std::nullopt;
        }
    }
    return negative ? -number : number;
}

/// Returns true for known LRC metadata tags like `[ti:...]`, `[ar:...]`, `[al:...]`, `[by:...]`.
bool isMetadataTag(std::string_view body) noexcept {
    const std::size_t colon = body.find(':');
    if (colon == std::string_view::npos || colon == 0 || colon > 8) {
        return false;
    }
    for (std::size_t i = 0; i < colon; ++i) {
        const unsigned char c = static_cast<unsigned char>(body[i]);
        if (!std::isalpha(c)) {
            return false;
        }
    }
    return true;
}

/// Parses enhanced LRC inline word timestamps (`<mm:ss.xx>word`), returning stripped plain text and
/// word entries. If no valid inline tags appear, `words` stays empty.
void parseEnhancedWords(std::string_view raw, std::int64_t lineStartMs, std::string& plainOut,
                        std::vector<LyricWord>& wordsOut) {
    struct Span {
        std::int64_t startMs = 0;
        std::string text;
    };
    std::vector<Span> spans;
    std::string prefix;
    std::size_t pos = 0;
    bool foundTag = false;

    while (pos < raw.size()) {
        const std::size_t open = raw.find('<', pos);
        if (open == std::string_view::npos) {
            const std::string_view chunk = raw.substr(pos);
            if (spans.empty()) {
                prefix.append(chunk);
            } else {
                spans.back().text.append(chunk);
            }
            break;
        }
        const std::size_t close = raw.find('>', open + 1);
        if (close == std::string_view::npos) {
            const std::string_view chunk = raw.substr(pos);
            if (spans.empty()) {
                prefix.append(chunk);
            } else {
                spans.back().text.append(chunk);
            }
            break;
        }
        const auto ts = parseTimestamp(raw.substr(open + 1, close - open - 1));
        if (!ts) {
            const std::string_view chunk = raw.substr(pos, close - pos + 1);
            if (spans.empty()) {
                prefix.append(chunk);
            } else {
                spans.back().text.append(chunk);
            }
            pos = close + 1;
            continue;
        }
        const std::string_view before = raw.substr(pos, open - pos);
        if (!before.empty()) {
            if (spans.empty()) {
                prefix.append(before);
            } else {
                spans.back().text.append(before);
            }
        }
        foundTag = true;
        spans.push_back({*ts, {}});
        pos = close + 1;
    }

    if (!foundTag) {
        plainOut = std::string(trim(raw));
        return;
    }

    if (!prefix.empty()) {
        spans.insert(spans.begin(), {lineStartMs, std::move(prefix)});
    }
    plainOut.clear();
    wordsOut.clear();
    for (std::size_t i = 0; i < spans.size(); ++i) {
        if (spans[i].text.empty()) {
            // Trailing end-marker timestamp (e.g. `<00:15.00>` at end of line) closes previous word.
            if (!wordsOut.empty() && wordsOut.back().endMs == 0) {
                wordsOut.back().endMs = spans[i].startMs;
            }
            continue;
        }
        const std::int64_t nextStart =
            (i + 1 < spans.size()) ? spans[i + 1].startMs : (spans[i].startMs + 400);
        plainOut.append(spans[i].text);
        wordsOut.push_back(
            {spans[i].startMs, std::max(spans[i].startMs, nextStart), std::move(spans[i].text)});
    }
    plainOut = std::string(trim(plainOut));
}

void appendUtf8(std::string& out, std::uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

/// Decodes UTF-8 (with optional BOM) or UTF-16LE/BE (with BOM) bytes to UTF-8.
std::string decodeTextBytes(const std::string& raw) {
    if (raw.size() >= 3 && static_cast<unsigned char>(raw[0]) == 0xEF &&
        static_cast<unsigned char>(raw[1]) == 0xBB && static_cast<unsigned char>(raw[2]) == 0xBF) {
        return raw.substr(3);
    }
    const bool utf16Le = raw.size() >= 2 && static_cast<unsigned char>(raw[0]) == 0xFF &&
                         static_cast<unsigned char>(raw[1]) == 0xFE;
    const bool utf16Be = raw.size() >= 2 && static_cast<unsigned char>(raw[0]) == 0xFE &&
                         static_cast<unsigned char>(raw[1]) == 0xFF;
    if (!utf16Le && !utf16Be) {
        return raw;
    }
    auto readUnit = [&](std::size_t offset) noexcept -> std::uint16_t {
        const auto b0 = static_cast<unsigned char>(raw[offset]);
        const auto b1 = static_cast<unsigned char>(raw[offset + 1]);
        return utf16Le ? static_cast<std::uint16_t>(b0 | (b1 << 8))
                       : static_cast<std::uint16_t>((b0 << 8) | b1);
    };
    std::string out;
    out.reserve(raw.size() / 2);
    for (std::size_t i = 2; i + 1 < raw.size(); i += 2) {
        const std::uint16_t u1 = readUnit(i);
        if (u1 >= 0xD800 && u1 <= 0xDBFF && i + 3 < raw.size()) {
            const std::uint16_t u2 = readUnit(i + 2);
            if (u2 >= 0xDC00 && u2 <= 0xDFFF) {
                const std::uint32_t cp =
                    0x10000u + ((static_cast<std::uint32_t>(u1 - 0xD800) << 10) | (u2 - 0xDC00));
                appendUtf8(out, cp);
                i += 2;
                continue;
            }
        }
        appendUtf8(out, u1);
    }
    return out;
}

} // namespace

int Lyrics::lineIndexAt(double positionSeconds, double leadSeconds) const noexcept {
    if (!synced || lines.empty()) {
        return -1;
    }
    const double targetMs = (positionSeconds + leadSeconds) * 1000.0;
    int active = -1;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (static_cast<double>(lines[i].startMs) <= targetMs) {
            active = static_cast<int>(i);
        } else {
            break;
        }
    }
    return active;
}

Lyrics parseLrc(std::string_view text) {
    Lyrics result;
    // Strip UTF-8 BOM if present in an embedded string.
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) {
        text.remove_prefix(3);
    }

    struct RawEntry {
        std::int64_t startMs = 0;
        std::size_t order = 0;
        std::string text;
        std::vector<LyricWord> words;
    };
    std::vector<RawEntry> timed;
    std::vector<std::string> plainLines;
    std::size_t order = 0;

    std::size_t pos = 0;
    while (pos <= text.size()) {
        const std::size_t nl = text.find('\n', pos);
        const std::string_view rawLine =
            nl == std::string_view::npos ? text.substr(pos) : text.substr(pos, nl - pos);
        const std::string_view line = trim(rawLine);

        std::vector<std::int64_t> lineTimestamps;
        std::size_t cursor = 0;
        bool skippedMetaOnly = false;
        while (cursor < line.size() && line[cursor] == '[') {
            const std::size_t close = line.find(']', cursor + 1);
            if (close == std::string_view::npos) {
                break;
            }
            const std::string_view inside = line.substr(cursor + 1, close - cursor - 1);
            if (const auto ts = parseTimestamp(inside)) {
                lineTimestamps.push_back(*ts);
                cursor = close + 1;
            } else if (const auto offset = parseOffsetTag(inside)) {
                result.offsetMs = *offset;
                cursor = close + 1;
                skippedMetaOnly = true;
            } else if (isMetadataTag(inside)) {
                cursor = close + 1;
                skippedMetaOnly = true;
            } else {
                break;
            }
        }

        const std::string_view content = trim(line.substr(cursor));
        if (!lineTimestamps.empty()) {
            for (const std::int64_t ts : lineTimestamps) {
                std::string plain;
                std::vector<LyricWord> words;
                parseEnhancedWords(content, ts, plain, words);
                if (!words.empty()) {
                    result.wordSynced = true;
                }
                timed.push_back({ts, order++, std::move(plain), std::move(words)});
            }
        } else if (!skippedMetaOnly && !content.empty()) {
            plainLines.emplace_back(content);
        }

        if (nl == std::string_view::npos) {
            break;
        }
        pos = nl + 1;
    }

    if (timed.empty()) {
        // Unsynced plain-text lyrics fallback.
        result.synced = false;
        result.lines.reserve(plainLines.size());
        for (std::string& line : plainLines) {
            LyricLine entry;
            entry.text = std::move(line);
            result.lines.push_back(std::move(entry));
        }
        return result;
    }

    // Apply LRC offset: positive [offset:+N] means lyrics appear earlier (subtract N from timestamps).
    for (RawEntry& entry : timed) {
        entry.startMs = std::max<std::int64_t>(0, entry.startMs - result.offsetMs);
        for (LyricWord& w : entry.words) {
            w.startMs = std::max<std::int64_t>(0, w.startMs - result.offsetMs);
            w.endMs = std::max<std::int64_t>(w.startMs, w.endMs - result.offsetMs);
        }
    }

    std::stable_sort(timed.begin(), timed.end(), [](const RawEntry& a, const RawEntry& b) {
        return a.startMs != b.startMs ? a.startMs < b.startMs : a.order < b.order;
    });

    // Collapse identical-timestamp pairs into primary + translation (+ optional [roma] Romaji),
    // keeping empty timestamps as explicit section/instrumental breaks so endMs stays accurate.
    struct Merged {
        std::int64_t startMs = 0;
        std::string text;
        std::string translation;
        std::string romaji;
        std::vector<LyricWord> words;
    };
    std::vector<Merged> merged;
    merged.reserve(timed.size());
    for (RawEntry& entry : timed) {
        constexpr std::string_view kRomaTag = "[roma]";
        const bool explicitRoma = entry.text.starts_with(kRomaTag);
        if (!merged.empty() && std::abs(entry.startMs - merged.back().startMs) <= 50 &&
            !merged.back().text.empty() && !entry.text.empty()) {
            if (explicitRoma) {
                if (merged.back().romaji.empty()) {
                    merged.back().romaji =
                        std::string(trim(std::string_view(entry.text).substr(kRomaTag.size())));
                }
                continue;
            }
            if (merged.back().translation.empty()) {
                merged.back().translation = std::move(entry.text);
                continue;
            }
            if (merged.back().romaji.empty()) {
                const bool pureAscii = std::all_of(entry.text.begin(), entry.text.end(),
                                                   [](unsigned char c) { return c < 0x80; });
                if (pureAscii) {
                    merged.back().romaji = std::move(entry.text);
                    continue;
                }
            }
        }
        if (explicitRoma) {
            continue;
        }
        merged.push_back({entry.startMs, std::move(entry.text), {}, {}, std::move(entry.words)});
    }

    // Compute end times and drop blank break markers after they cap the preceding line.
    std::vector<LyricLine> spoken;
    spoken.reserve(merged.size());
    for (std::size_t i = 0; i < merged.size(); ++i) {
        if (merged[i].text.empty()) {
            continue;
        }
        LyricLine line;
        line.startMs = merged[i].startMs;
        line.endMs =
            (i + 1 < merged.size()) ? merged[i + 1].startMs : (merged[i].startMs + kDefaultTailDurationMs);
        line.text = std::move(merged[i].text);
        line.translation = std::move(merged[i].translation);
        line.romaji = std::move(merged[i].romaji);
        line.words = std::move(merged[i].words);
        spoken.push_back(std::move(line));
    }

    if (spoken.empty()) {
        return result;
    }

    // Insert interlude markers where there is >= 4 s of silence before a lyric line (DESIGN_SYSTEM §9.3).
    result.synced = true;
    std::int64_t prevEnd = 0;
    for (LyricLine& line : spoken) {
        if (line.startMs - prevEnd >= kInterludeMinGapMs) {
            LyricLine dots;
            dots.startMs = prevEnd;
            dots.endMs = line.startMs;
            dots.isInterlude = true;
            result.lines.push_back(std::move(dots));
        }
        prevEnd = line.endMs;
        result.lines.push_back(std::move(line));
    }
    return result;
}

namespace {

/// Parses a non-negative integer from `sv`.
std::optional<std::int64_t> parseInt64(std::string_view sv) noexcept {
    sv = trim(sv);
    if (sv.empty()) {
        return std::nullopt;
    }
    std::int64_t val = 0;
    for (const char c : sv) {
        if (!isDigit(c)) {
            return std::nullopt;
        }
        val = val * 10 + (c - '0');
        if (val > 864000000LL) {
            return std::nullopt;
        }
    }
    return val;
}

/// Parses a non-negative floating-point number (e.g. "12.345") into scaled milliseconds.
std::optional<std::int64_t> parseSecondsToMs(std::string_view sv) noexcept {
    sv = trim(sv);
    if (sv.empty()) {
        return std::nullopt;
    }
    const std::size_t dot = sv.find('.');
    const std::string_view intPart = dot == std::string_view::npos ? sv : sv.substr(0, dot);
    std::int64_t sec = 0;
    if (!intPart.empty()) {
        const auto parsedInt = parseInt64(intPart);
        if (!parsedInt) {
            return std::nullopt;
        }
        sec = *parsedInt;
    } else if (dot == std::string_view::npos) {
        return std::nullopt;
    }

    std::int64_t millis = 0;
    if (dot != std::string_view::npos) {
        const std::string_view frac = sv.substr(dot + 1);
        if (frac.empty()) {
            return std::nullopt;
        }
        std::int64_t scale = 100;
        for (const char c : frac) {
            if (!isDigit(c)) {
                return std::nullopt;
            }
            if (scale > 0) {
                millis += (c - '0') * scale;
                scale /= 10;
            }
        }
    }
    return sec * 1000 + millis;
}

/// Parses a TTML timestamp: `HH:MM:SS.fff`, `MM:SS.fff`, `SS.fff`, `12.3s`, `1234ms`, `1.5m`.
std::optional<std::int64_t> parseTtmlTime(std::string_view sv) noexcept {
    sv = trim(sv);
    if (sv.empty()) {
        return std::nullopt;
    }
    if (sv.size() > 2 && sv.substr(sv.size() - 2) == "ms") {
        const auto val = parseSecondsToMs(sv.substr(0, sv.size() - 2));
        return val ? std::optional<std::int64_t>(*val / 1000) : std::nullopt;
    }
    if (sv.back() == 's') {
        return parseSecondsToMs(sv.substr(0, sv.size() - 1));
    }
    if (sv.back() == 'm') {
        const auto val = parseSecondsToMs(sv.substr(0, sv.size() - 1));
        return val ? std::optional<std::int64_t>(*val * 60) : std::nullopt;
    }

    const std::size_t firstColon = sv.find(':');
    if (firstColon == std::string_view::npos) {
        return parseSecondsToMs(sv);
    }
    const std::size_t secondColon = sv.find(':', firstColon + 1);
    if (secondColon == std::string_view::npos) {
        const auto mins = parseInt64(sv.substr(0, firstColon));
        const auto secMs = parseSecondsToMs(sv.substr(firstColon + 1));
        if (!mins || !secMs) {
            return std::nullopt;
        }
        return *mins * 60000 + *secMs;
    }
    const auto hrs = parseInt64(sv.substr(0, firstColon));
    const auto mins = parseInt64(sv.substr(firstColon + 1, secondColon - firstColon - 1));
    const auto secMs = parseSecondsToMs(sv.substr(secondColon + 1));
    if (!hrs || !mins || !secMs) {
        return std::nullopt;
    }
    return (*hrs * 3600 + *mins * 60) * 1000 + *secMs;
}

/// Unescapes standard XML entities (`&amp;`, `&lt;`, `&gt;`, `&quot;`, `&apos;`, `&#N;`, `&#xH;`).
std::string unescapeXml(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    std::size_t i = 0;
    while (i < sv.size()) {
        if (sv[i] != '&') {
            out.push_back(sv[i++]);
            continue;
        }
        const std::size_t semi = sv.find(';', i + 1);
        if (semi == std::string_view::npos || semi - i > 12) {
            out.push_back(sv[i++]);
            continue;
        }
        const std::string_view ent = sv.substr(i + 1, semi - i - 1);
        if (ent == "amp") {
            out.push_back('&');
        } else if (ent == "lt") {
            out.push_back('<');
        } else if (ent == "gt") {
            out.push_back('>');
        } else if (ent == "quot") {
            out.push_back('"');
        } else if (ent == "apos") {
            out.push_back('\'');
        } else if (ent.size() >= 2 && ent[0] == '#') {
            std::uint32_t cp = 0;
            bool ok = true;
            if (ent[1] == 'x' || ent[1] == 'X') {
                if (ent.size() < 3) {
                    ok = false;
                }
                for (std::size_t k = 2; k < ent.size() && ok; ++k) {
                    const char c = ent[k];
                    cp *= 16;
                    if (c >= '0' && c <= '9') {
                        cp += static_cast<std::uint32_t>(c - '0');
                    } else if (c >= 'a' && c <= 'f') {
                        cp += static_cast<std::uint32_t>(10 + c - 'a');
                    } else if (c >= 'A' && c <= 'F') {
                        cp += static_cast<std::uint32_t>(10 + c - 'A');
                    } else {
                        ok = false;
                    }
                }
            } else {
                for (std::size_t k = 1; k < ent.size() && ok; ++k) {
                    if (!isDigit(ent[k])) {
                        ok = false;
                    } else {
                        cp = cp * 10 + static_cast<std::uint32_t>(ent[k] - '0');
                    }
                }
            }
            if (ok && cp > 0 && cp <= 0x10FFFF) {
                appendUtf8(out, cp);
            } else {
                out.append(sv.substr(i, semi - i + 1));
            }
        } else {
            out.append(sv.substr(i, semi - i + 1));
        }
        i = semi + 1;
    }
    return out;
}

/// Extracts an XML attribute value (single- or double-quoted) from a tag header slice.
std::string_view xmlAttr(std::string_view attrs, std::string_view name) noexcept {
    std::size_t pos = 0;
    while (pos < attrs.size()) {
        const std::size_t found = attrs.find(name, pos);
        if (found == std::string_view::npos) {
            return {};
        }
        // Require whitespace boundary before attribute name.
        if (found > 0) {
            const char prev = attrs[found - 1];
            if (prev != ' ' && prev != '\t' && prev != '\n' && prev != '\r') {
                pos = found + 1;
                continue;
            }
        }
        std::size_t eq = found + name.size();
        while (eq < attrs.size() && (attrs[eq] == ' ' || attrs[eq] == '\t')) {
            ++eq;
        }
        if (eq >= attrs.size() || attrs[eq] != '=') {
            pos = found + 1;
            continue;
        }
        ++eq;
        while (eq < attrs.size() && (attrs[eq] == ' ' || attrs[eq] == '\t')) {
            ++eq;
        }
        if (eq >= attrs.size() || (attrs[eq] != '"' && attrs[eq] != '\'')) {
            pos = found + 1;
            continue;
        }
        const char quote = attrs[eq++];
        const std::size_t endQuote = attrs.find(quote, eq);
        if (endQuote == std::string_view::npos) {
            return {};
        }
        return attrs.substr(eq, endQuote - eq);
    }
    return {};
}

/// Strips XML tags from a slice and unescapes XML entities.
std::string stripXmlTags(std::string_view sv) {
    std::string raw;
    raw.reserve(sv.size());
    bool inTag = false;
    for (const char c : sv) {
        if (c == '<') {
            inTag = true;
        } else if (c == '>') {
            inTag = false;
        } else if (!inTag) {
            raw.push_back(c);
        }
    }
    return unescapeXml(raw);
}

/// Finalizes sorted spoken lines by filling missing endMs and inserting >= 4s interludes.
Lyrics finalizeTimedLines(std::vector<LyricLine>& spoken, bool wordSynced) {
    Lyrics result;
    if (spoken.empty()) {
        return result;
    }
    std::stable_sort(spoken.begin(), spoken.end(),
                     [](const LyricLine& a, const LyricLine& b) { return a.startMs < b.startMs; });

    for (std::size_t i = 0; i < spoken.size(); ++i) {
        if (spoken[i].endMs <= spoken[i].startMs) {
            spoken[i].endMs = (i + 1 < spoken.size()) ? std::max(spoken[i].startMs, spoken[i + 1].startMs)
                                                      : (spoken[i].startMs + kDefaultTailDurationMs);
        }
    }

    result.synced = true;
    result.wordSynced = wordSynced;
    std::int64_t prevEnd = 0;
    for (LyricLine& line : spoken) {
        if (line.startMs - prevEnd >= kInterludeMinGapMs) {
            LyricLine dots;
            dots.startMs = prevEnd;
            dots.endMs = line.startMs;
            dots.isInterlude = true;
            result.lines.push_back(std::move(dots));
        }
        prevEnd = line.endMs;
        result.lines.push_back(std::move(line));
    }
    return result;
}

/// Parses a `(startMs,durMs,unused)` YRC word token starting at `pos`.
bool parseYrcWordHeader(std::string_view line, std::size_t pos, std::int64_t& startMs, std::int64_t& durMs,
                        std::size_t& afterParen) noexcept {
    if (pos >= line.size() || line[pos] != '(') {
        return false;
    }
    const std::size_t close = line.find(')', pos + 1);
    if (close == std::string_view::npos) {
        return false;
    }
    const std::string_view inside = line.substr(pos + 1, close - pos - 1);
    const std::size_t c1 = inside.find(',');
    if (c1 == std::string_view::npos) {
        return false;
    }
    const std::size_t c2 = inside.find(',', c1 + 1);
    const auto s = parseInt64(inside.substr(0, c1));
    const auto d =
        parseInt64(c2 == std::string_view::npos ? inside.substr(c1 + 1) : inside.substr(c1 + 1, c2 - c1 - 1));
    if (!s || !d) {
        return false;
    }
    if (c2 != std::string_view::npos && !parseInt64(inside.substr(c2 + 1))) {
        return false;
    }
    startMs = *s;
    durMs = *d;
    afterParen = close + 1;
    return true;
}

} // namespace

Lyrics parseTtml(std::string_view xml) {
    if (xml.size() >= 3 && static_cast<unsigned char>(xml[0]) == 0xEF &&
        static_cast<unsigned char>(xml[1]) == 0xBB && static_cast<unsigned char>(xml[2]) == 0xBF) {
        xml.remove_prefix(3);
    }

    std::vector<LyricLine> spoken;
    bool hasWordSync = false;
    std::size_t pos = 0;

    while (pos < xml.size()) {
        const std::size_t pOpen = xml.find("<p", pos);
        if (pOpen == std::string_view::npos) {
            break;
        }
        if (pOpen + 2 >= xml.size()) {
            break;
        }
        const char afterP = xml[pOpen + 2];
        if (afterP != ' ' && afterP != '\t' && afterP != '\n' && afterP != '\r' && afterP != '>') {
            pos = pOpen + 2;
            continue;
        }
        const std::size_t tagEnd = xml.find('>', pOpen + 2);
        if (tagEnd == std::string_view::npos) {
            break;
        }
        if (tagEnd > pOpen && xml[tagEnd - 1] == '/') {
            pos = tagEnd + 1;
            continue;
        }
        const std::size_t pClose = xml.find("</p>", tagEnd + 1);
        if (pClose == std::string_view::npos) {
            break;
        }

        const std::string_view pAttrs = xml.substr(pOpen + 2, tagEnd - pOpen - 2);
        const std::string_view inner = xml.substr(tagEnd + 1, pClose - tagEnd - 1);
        pos = pClose + 4;

        const auto pBegin = parseTtmlTime(xmlAttr(pAttrs, "begin"));
        if (!pBegin) {
            continue;
        }
        std::int64_t pEnd = 0;
        if (const auto endVal = parseTtmlTime(xmlAttr(pAttrs, "end"))) {
            pEnd = *endVal;
        } else if (const auto durVal = parseTtmlTime(xmlAttr(pAttrs, "dur"))) {
            pEnd = *pBegin + *durVal;
        }

        LyricLine line;
        line.startMs = *pBegin;
        line.endMs = pEnd;

        std::string plainText;
        std::string translation;
        std::string roman;

        // Walk child <span> elements inside <p>.
        std::size_t cur = 0;
        while (cur < inner.size()) {
            const std::size_t nextTag = inner.find('<', cur);
            if (nextTag == std::string_view::npos) {
                const std::string tail = unescapeXml(inner.substr(cur));
                if (!line.words.empty()) {
                    if (!tail.empty() && std::all_of(tail.begin(), tail.end(),
                                                     [](unsigned char c) { return c == ' ' || c == '\t'; })) {
                        line.words.back().text.push_back(' ');
                        plainText.push_back(' ');
                    }
                } else {
                    plainText.append(tail);
                }
                break;
            }

            if (nextTag > cur) {
                const std::string between = unescapeXml(inner.substr(cur, nextTag - cur));
                if (!line.words.empty()) {
                    if (!between.empty() && std::all_of(between.begin(), between.end(), [](unsigned char c) {
                            return c == ' ' || c == '\t' || c == '\r' || c == '\n';
                        })) {
                        line.words.back().text.push_back(' ');
                        plainText.push_back(' ');
                    }
                } else {
                    plainText.append(between);
                }
            }

            const std::size_t closeBracket = inner.find('>', nextTag + 1);
            if (closeBracket == std::string_view::npos) {
                break;
            }
            const std::string_view tagContent = inner.substr(nextTag + 1, closeBracket - nextTag - 1);
            const bool isSpanOpen =
                tagContent.size() >= 4 && tagContent.substr(0, 4) == "span" &&
                (tagContent.size() == 4 || tagContent[4] == ' ' || tagContent[4] == '\t' ||
                 tagContent[4] == '\n' || tagContent[4] == '\r') &&
                tagContent.back() != '/';

            if (!isSpanOpen) {
                cur = closeBracket + 1;
                continue;
            }

            // Find matching </span> accounting for nested <span> tags.
            int depth = 1;
            std::size_t scan = closeBracket + 1;
            std::size_t spanClose = std::string_view::npos;
            while (scan < inner.size() && depth > 0) {
                const std::size_t lt = inner.find('<', scan);
                if (lt == std::string_view::npos) {
                    break;
                }
                const std::size_t gt = inner.find('>', lt + 1);
                if (gt == std::string_view::npos) {
                    break;
                }
                const std::string_view sub = inner.substr(lt + 1, gt - lt - 1);
                if (sub.size() >= 5 && sub.substr(0, 5) == "/span") {
                    --depth;
                    if (depth == 0) {
                        spanClose = lt;
                        cur = gt + 1;
                        break;
                    }
                } else if (sub.size() >= 4 && sub.substr(0, 4) == "span" &&
                           (sub.size() == 4 || sub[4] == ' ' || sub[4] == '\t') && sub.back() != '/') {
                    ++depth;
                }
                scan = gt + 1;
            }
            if (spanClose == std::string_view::npos) {
                cur = closeBracket + 1;
                continue;
            }

            const std::string_view spanAttrs = tagContent.substr(4);
            const std::string_view spanBody = inner.substr(closeBracket + 1, spanClose - closeBracket - 1);
            std::string_view role = xmlAttr(spanAttrs, "ttm:role");
            if (role.empty()) {
                role = xmlAttr(spanAttrs, "role");
            }

            if (role == "x-translation") {
                const std::string tr = std::string(trim(stripXmlTags(spanBody)));
                if (!tr.empty()) {
                    if (!translation.empty()) {
                        translation.push_back(' ');
                    }
                    translation.append(tr);
                }
            } else if (role == "x-roman") {
                const std::string rm = std::string(trim(stripXmlTags(spanBody)));
                if (!rm.empty()) {
                    if (!roman.empty()) {
                        roman.push_back(' ');
                    }
                    roman.append(rm);
                }
            } else if (const auto wBegin = parseTtmlTime(xmlAttr(spanAttrs, "begin"))) {
                std::int64_t wEnd = *wBegin + 300;
                if (const auto wEndAttr = parseTtmlTime(xmlAttr(spanAttrs, "end"))) {
                    wEnd = std::max(*wBegin, *wEndAttr);
                } else if (const auto wDurAttr = parseTtmlTime(xmlAttr(spanAttrs, "dur"))) {
                    wEnd = *wBegin + *wDurAttr;
                }
                const std::string wordText = stripXmlTags(spanBody);
                if (!wordText.empty()) {
                    hasWordSync = true;
                    plainText.append(wordText);
                    line.words.push_back({*wBegin, wEnd, wordText});
                }
            } else if (role != "x-bg") {
                plainText.append(stripXmlTags(spanBody));
            }
        }

        // Collapse newlines inside plain text and trim edges (and trailing space on final word).
        for (char& c : plainText) {
            if (c == '\r' || c == '\n') {
                c = ' ';
            }
        }
        if (!line.words.empty()) {
            std::string& lastWord = line.words.back().text;
            while (!lastWord.empty() && (lastWord.back() == ' ' || lastWord.back() == '\t')) {
                lastWord.pop_back();
            }
        }
        line.text = std::string(trim(plainText));
        line.translation = !translation.empty() ? std::move(translation) : std::move(roman);
        if (!line.text.empty()) {
            spoken.push_back(std::move(line));
        }
    }

    return finalizeTimedLines(spoken, hasWordSync);
}

Lyrics parseYrc(std::string_view text) {
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) {
        text.remove_prefix(3);
    }

    std::vector<LyricLine> spoken;
    bool hasWordSync = false;
    std::size_t pos = 0;

    while (pos <= text.size()) {
        const std::size_t nl = text.find('\n', pos);
        const std::string_view rawLine =
            nl == std::string_view::npos ? text.substr(pos) : text.substr(pos, nl - pos);
        const std::string_view line = trim(rawLine);

        if (!line.empty() && line.front() == '[') {
            const std::size_t close = line.find(']');
            if (close != std::string_view::npos) {
                const std::string_view header = line.substr(1, close - 1);
                const std::size_t comma = header.find(',');
                if (comma != std::string_view::npos) {
                    const auto lineStart = parseInt64(header.substr(0, comma));
                    const auto lineDur = parseInt64(header.substr(comma + 1));
                    if (lineStart && lineDur) {
                        const std::string_view body = line.substr(close + 1);
                        LyricLine entry;
                        entry.startMs = *lineStart;
                        entry.endMs = *lineStart + *lineDur;

                        std::size_t cur = 0;
                        while (cur < body.size()) {
                            std::int64_t wStart = 0;
                            std::int64_t wDur = 0;
                            std::size_t afterParen = 0;
                            if (!parseYrcWordHeader(body, cur, wStart, wDur, afterParen)) {
                                break;
                            }
                            // Find next valid YRC word header to delimit this word's text.
                            std::size_t nextWord = afterParen;
                            while (nextWord < body.size()) {
                                const std::size_t paren = body.find('(', nextWord);
                                if (paren == std::string_view::npos) {
                                    nextWord = body.size();
                                    break;
                                }
                                std::int64_t dummyS = 0;
                                std::int64_t dummyD = 0;
                                std::size_t dummyAfter = 0;
                                if (parseYrcWordHeader(body, paren, dummyS, dummyD, dummyAfter)) {
                                    nextWord = paren;
                                    break;
                                }
                                nextWord = paren + 1;
                            }
                            const std::string wordText(body.substr(afterParen, nextWord - afterParen));
                            if (!wordText.empty()) {
                                hasWordSync = true;
                                entry.text.append(wordText);
                                entry.words.push_back(
                                    {wStart, wStart + std::max<std::int64_t>(0, wDur), wordText});
                            }
                            cur = nextWord;
                        }

                        if (entry.words.empty()) {
                            entry.text = std::string(trim(body));
                        } else {
                            entry.text = std::string(trim(entry.text));
                        }
                        if (!entry.text.empty()) {
                            spoken.push_back(std::move(entry));
                        }
                    }
                }
            }
        }

        if (nl == std::string_view::npos) {
            break;
        }
        pos = nl + 1;
    }

    return finalizeTimedLines(spoken, hasWordSync);
}

Lyrics parseLyrics(std::string_view text) {
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) {
        text.remove_prefix(3);
    }

    // 1. Detect TTML XML.
    if (text.find("<tt") != std::string_view::npos ||
        (text.find("<p ") != std::string_view::npos && text.find("begin=") != std::string_view::npos)) {
        if (Lyrics ttml = parseTtml(text); !ttml.empty()) {
            return ttml;
        }
    }

    // 2. Detect NetEase YRC (`[startMs,durMs](wordMs,durMs,0)...`).
    std::size_t scanPos = 0;
    int scannedLines = 0;
    bool looksLikeYrc = false;
    while (scanPos < text.size() && scannedLines < 24) {
        const std::size_t nl = text.find('\n', scanPos);
        const std::string_view line =
            trim(nl == std::string_view::npos ? text.substr(scanPos) : text.substr(scanPos, nl - scanPos));
        if (!line.empty() && line.front() == '[') {
            const std::size_t close = line.find(']');
            if (close != std::string_view::npos && close + 1 < line.size() && line[close + 1] == '(') {
                const std::string_view hdr = line.substr(1, close - 1);
                const std::size_t comma = hdr.find(',');
                if (comma != std::string_view::npos && parseInt64(hdr.substr(0, comma)) &&
                    parseInt64(hdr.substr(comma + 1))) {
                    looksLikeYrc = true;
                    break;
                }
            }
        }
        ++scannedLines;
        if (nl == std::string_view::npos) {
            break;
        }
        scanPos = nl + 1;
    }
    if (looksLikeYrc) {
        if (Lyrics yrc = parseYrc(text); !yrc.empty()) {
            return yrc;
        }
    }

    // 3. Standard / enhanced LRC or plain text.
    return parseLrc(text);
}

Result<std::string> readLyricsFileText(const std::filesystem::path& lyricPath) {
    if (lyricPath.empty()) {
        return makeError(ErrorCode::NotFound, "empty lyric path");
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(lyricPath, ec)) {
        return makeError(ErrorCode::NotFound, "lyric file not found");
    }
    constexpr std::uintmax_t kMaxLyricFileBytes = 4ull * 1024 * 1024; // 4 MiB safety cap
    const std::uintmax_t fileSize = std::filesystem::file_size(lyricPath, ec);
    if (ec || fileSize == 0 || fileSize > kMaxLyricFileBytes) {
        return makeError(ErrorCode::Corrupt, "lyric file empty or exceeds 4 MiB safety limit");
    }
    std::ifstream file(lyricPath, std::ios::binary);
    if (!file) {
        return makeError(ErrorCode::IoError, "cannot open lyric file");
    }
    std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const bool hasUtf16Bom =
        bytes.size() >= 2 &&
        ((static_cast<unsigned char>(bytes[0]) == 0xFF && static_cast<unsigned char>(bytes[1]) == 0xFE) ||
         (static_cast<unsigned char>(bytes[0]) == 0xFE && static_cast<unsigned char>(bytes[1]) == 0xFF));
    if (!hasUtf16Bom && bytes.find('\0') != std::string::npos) {
        return makeError(ErrorCode::Corrupt, "binary NUL bytes detected in lyric file");
    }
    return decodeTextBytes(bytes);
}

Result<std::string> readSidecarLyricsText(const std::filesystem::path& audioPath) {
    if (audioPath.empty()) {
        return makeError(ErrorCode::NotFound, "empty audio path");
    }
    // Prefer richer word-synced formats (.ttml, .yrc) before falling back to .lrc.
    static constexpr const char* kExtensions[] = {".ttml", ".yrc", ".lrc"};
    for (const char* ext : kExtensions) {
        std::filesystem::path candidate = audioPath;
        candidate.replace_extension(ext);
        if (auto text = readLyricsFileText(candidate); text && !parseLyrics(*text).empty()) {
            return text;
        }
    }
    return makeError(ErrorCode::NotFound, "no sidecar lyric file found");
}

Result<Lyrics> loadLyricsFile(const std::filesystem::path& lyricPath) {
    auto text = readLyricsFileText(lyricPath);
    if (!text) {
        return makeError(text.error().code, text.error().message);
    }
    Lyrics parsed = parseLyrics(*text);
    if (parsed.empty()) {
        return makeError(ErrorCode::NotFound, "lyric file has no lyrics");
    }
    return parsed;
}

Result<Lyrics> loadSidecarLyrics(const std::filesystem::path& audioPath) {
    if (audioPath.empty()) {
        return makeError(ErrorCode::NotFound, "empty audio path");
    }
    // Prefer richer word-synced formats (.ttml, .yrc) before falling back to .lrc.
    static constexpr const char* kExtensions[] = {".ttml", ".yrc", ".lrc"};
    for (const char* ext : kExtensions) {
        std::filesystem::path candidate = audioPath;
        candidate.replace_extension(ext);
        if (auto loaded = loadLyricsFile(candidate); loaded) {
            return loaded;
        }
    }
    return makeError(ErrorCode::NotFound, "no sidecar lyric file found");
}

} // namespace opus::lyrics
