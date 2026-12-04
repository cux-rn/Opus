// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/library/ChartSetAnalyzer.h"

#include "opus/sources/Text.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>

namespace opus::library {

namespace {

using sources::Chart;
using sources::ChartFormat;
using sources::ChartSet;
namespace text = sources::text;

constexpr double kRateTolerance = 0.015; // 1.5 %, LIBRARY_MODEL §5.2
constexpr double kMinSpeedRate = 0.5;
constexpr double kMaxSpeedRate = 2.0;
constexpr std::size_t kMinPackSize = 3;

struct Group {
    std::string audioFile;
    std::vector<std::size_t> charts;
    std::string title;
    std::string titleUnicode;
    std::string artist;
    std::string artistUnicode;
    std::string versionsText; ///< All version names (and Malody chart file stems), space-joined.
    std::string firstVersion;
    double mainBpm = 0.0;
    std::optional<RateToken> audioRate;
    std::optional<RateToken> versionRate;
    PitchMode pitch = PitchMode::Unknown;
    CutHint cut = CutHint::None;
};

std::string mostCommon(const std::vector<std::string>& values) {
    std::map<std::string, int> counts;
    for (const auto& v : values) {
        if (!v.empty()) {
            ++counts[v];
        }
    }
    std::string best;
    int bestCount = 0;
    for (const auto& [value, count] : counts) {
        if (count > bestCount) {
            best = value;
            bestCount = count;
        }
    }
    return best;
}

double median(std::vector<double> values) {
    values.erase(std::remove_if(values.begin(), values.end(), [](double v) { return !(v > 0.0); }),
                 values.end());
    if (values.empty()) {
        return 0.0;
    }
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
}

std::string fileStem(const std::filesystem::path& path) {
    return text::toUtf8(path.stem());
}

constexpr char toLowerAsciiChar(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

constexpr bool isAsciiDigit(char c) noexcept {
    return c >= '0' && c <= '9';
}

constexpr bool isAsciiWord(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || isAsciiDigit(c) || c == '_';
}

constexpr bool isAsciiSpace(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
}

bool startsWithAsciiIcase(std::string_view s, std::size_t pos, std::string_view lit) noexcept {
    if (pos + lit.size() > s.size()) {
        return false;
    }
    for (std::size_t i = 0; i < lit.size(); ++i) {
        if (toLowerAsciiChar(s[pos + i]) != lit[i]) {
            return false;
        }
    }
    return true;
}

bool atWordBoundary(std::string_view s, std::size_t pos) noexcept {
    const bool left = pos > 0 && isAsciiWord(s[pos - 1]);
    const bool right = pos < s.size() && isAsciiWord(s[pos]);
    return left != right;
}

std::size_t skipAsciiSpaces(std::string_view s, std::size_t pos) noexcept {
    while (pos < s.size() && isAsciiSpace(s[pos])) {
        ++pos;
    }
    return pos;
}

std::size_t scanAsciiDecimal(std::string_view s, std::size_t pos) noexcept {
    if (pos >= s.size() || !isAsciiDigit(s[pos])) {
        return pos;
    }
    std::size_t i = pos;
    while (i < s.size() && isAsciiDigit(s[i])) {
        ++i;
    }
    if (i + 1 < s.size() && (s[i] == '.' || s[i] == ',') && isAsciiDigit(s[i + 1])) {
        ++i;
        while (i < s.size() && isAsciiDigit(s[i])) {
            ++i;
        }
    }
    return i;
}

bool hasDecorationKeyword(std::string_view inner) noexcept {
    // Matches `(\d\s*x|x\s*\d|bpm|tv\s*size|ver\.?|cut|speed|nightcore|sped\s*up|rate)` (icase).
    for (std::size_t i = 0; i < inner.size(); ++i) {
        const char c = toLowerAsciiChar(inner[i]);
        if (isAsciiDigit(c)) {
            const std::size_t p = skipAsciiSpaces(inner, i + 1);
            if (p < inner.size() && toLowerAsciiChar(inner[p]) == 'x') {
                return true;
            }
        } else if (c == 'x') {
            const std::size_t p = skipAsciiSpaces(inner, i + 1);
            if (p < inner.size() && isAsciiDigit(inner[p])) {
                return true;
            }
        } else if (c == 'b' && startsWithAsciiIcase(inner, i, "bpm")) {
            return true;
        } else if (c == 't' && startsWithAsciiIcase(inner, i, "tv")) {
            const std::size_t p = skipAsciiSpaces(inner, i + 2);
            if (startsWithAsciiIcase(inner, p, "size")) {
                return true;
            }
        } else if (c == 'v' && startsWithAsciiIcase(inner, i, "ver")) {
            return true;
        } else if (c == 'c' && startsWithAsciiIcase(inner, i, "cut")) {
            return true;
        } else if (c == 's') {
            if (startsWithAsciiIcase(inner, i, "speed")) {
                return true;
            }
            if (startsWithAsciiIcase(inner, i, "sped")) {
                const std::size_t p = skipAsciiSpaces(inner, i + 4);
                if (startsWithAsciiIcase(inner, p, "up")) {
                    return true;
                }
            }
        } else if (c == 'n' && startsWithAsciiIcase(inner, i, "nightcore")) {
            return true;
        } else if (c == 'r' && startsWithAsciiIcase(inner, i, "rate")) {
            return true;
        }
    }
    return false;
}

/// Lower-case title with rate, BPM and cut decorations removed, for "same song?" comparisons.
std::string comparableTitle(std::string_view title) {
    // Equivalent to removing `\s*[\(\[\{][^\)\]\}]*(<keywords>)[^\)\]\}]*[\)\]\}]`.
    std::string stripped;
    stripped.reserve(title.size());
    std::size_t i = 0;
    while (i < title.size()) {
        std::size_t wsEnd = i;
        while (wsEnd < title.size() && isAsciiSpace(title[wsEnd])) {
            ++wsEnd;
        }
        if (wsEnd < title.size() && (title[wsEnd] == '(' || title[wsEnd] == '[' || title[wsEnd] == '{')) {
            std::size_t close = wsEnd + 1;
            while (close < title.size() && title[close] != ')' && title[close] != ']' &&
                   title[close] != '}') {
                ++close;
            }
            if (close < title.size() && hasDecorationKeyword(title.substr(wsEnd + 1, close - (wsEnd + 1)))) {
                i = close + 1;
                continue;
            }
        }
        stripped.push_back(title[i++]);
    }

    const std::string result = text::toLowerAscii(text::trim(stripped));
    std::string collapsed;
    collapsed.reserve(result.size());
    for (char c : result) {
        if (c == ' ' && !collapsed.empty() && collapsed.back() == ' ') {
            continue;
        }
        collapsed.push_back(c);
    }
    return collapsed;
}

bool isRateOrNumericOnly(std::string_view text) {
    const std::string s = text::toLowerAscii(text::trim(text));
    if (s.empty()) {
        return true;
    }
    const std::string_view sv(s);
    // `^x\s*\d+(?:[.,]\d+)?$`
    if (sv[0] == 'x') {
        const std::size_t p = skipAsciiSpaces(sv, 1);
        const std::size_t end = scanAsciiDecimal(sv, p);
        return end > p && end == sv.size();
    }
    // `^rate\s*\d+(?:[.,]\d+)?$`
    if (startsWithAsciiIcase(sv, 0, "rate")) {
        const std::size_t p = skipAsciiSpaces(sv, 4);
        const std::size_t end = scanAsciiDecimal(sv, p);
        return end > p && end == sv.size();
    }
    // `^\d+(?:[.,]\d+)?\s*(?:x|bpm)$` or `^\d+$`
    if (isAsciiDigit(sv[0])) {
        bool allDigits = true;
        for (char c : sv) {
            if (!isAsciiDigit(c)) {
                allDigits = false;
                break;
            }
        }
        if (allDigits) {
            return true;
        }
        const std::size_t numEnd = scanAsciiDecimal(sv, 0);
        const std::size_t tail = skipAsciiSpaces(sv, numEnd);
        return sv.substr(tail) == "x" || sv.substr(tail) == "bpm";
    }
    return false;
}

bool isNumberedPrefix(std::string_view text) {
    const std::string s = text::toLowerAscii(text::trim(text));
    if (s.empty()) {
        return false;
    }
    const std::string_view sv(s);
    auto allDigitsFrom = [&](std::size_t pos) {
        if (pos >= sv.size()) {
            return false;
        }
        for (std::size_t i = pos; i < sv.size(); ++i) {
            if (!isAsciiDigit(sv[i])) {
                return false;
            }
        }
        return true;
    };
    // `^#?\d+$`
    if (sv[0] == '#') {
        return allDigitsFrom(1);
    }
    if (isAsciiDigit(sv[0])) {
        return allDigitsFrom(0);
    }
    // `^(?:stage|track|part)\s*\d+$`
    static constexpr std::array<std::string_view, 3> kPrefixes{"stage", "track", "part"};
    for (std::string_view pre : kPrefixes) {
        if (startsWithAsciiIcase(sv, 0, pre)) {
            return allDigitsFrom(skipAsciiSpaces(sv, pre.size()));
        }
    }
    // `^lv\.?\s*\d+$`
    if (startsWithAsciiIcase(sv, 0, "lv")) {
        std::size_t pos = 2;
        if (pos < sv.size() && sv[pos] == '.') {
            ++pos;
        }
        return allDigitsFrom(skipAsciiSpaces(sv, pos));
    }
    return false;
}

bool isGenericDifficultyName(std::string_view name) {
    const std::string lower = text::toLowerAscii(text::trim(name));
    if (lower.empty() || isRateOrNumericOnly(lower) || isNumberedPrefix(lower)) {
        return true;
    }
    static constexpr std::array<std::string_view, 27> kGeneric{
        "easy",     "normal",   "hard",    "insane",   "expert", "extra",   "mx",    "shd",     "hd",
        "nm",       "ez",       "4k",      "5k",       "6k",     "7k",      "8k",    "9k",      "10k",
        "marathon", "beginner", "regular", "advanced", "master", "special", "hyper", "another", "oni"};
    return std::find(kGeneric.begin(), kGeneric.end(), lower) != kGeneric.end();
}

/// True when the left side of a `"Left - Right"` difficulty string is a key-mode, slot, ordinal
/// Dan, difficulty tier, or pattern-style prefix rather than a musical artist name
/// (e.g. `"4K"`, `"7K"`, `"14th Dan"`, `"~ FINAL"`, `"Chordjack"`, `"HighDensity"`, `"1"`).
bool isNonArtistPrefix(std::string_view text) {
    std::string trimmed(text::trim(text));
    // Strip outer decorative punctuation (~, [], ()) used in dan / mode labels like "~ FINAL".
    while (!trimmed.empty() && (trimmed.front() == '~' || trimmed.front() == '[' || trimmed.front() == '(')) {
        trimmed.erase(trimmed.begin());
        trimmed = std::string(text::trim(trimmed));
    }
    while (!trimmed.empty() && (trimmed.back() == '~' || trimmed.back() == ']' || trimmed.back() == ')')) {
        trimmed.pop_back();
        trimmed = std::string(text::trim(trimmed));
    }
    const std::string lower = text::toLowerAscii(trimmed);
    if (lower.empty() || isNumberedPrefix(lower) || isGenericDifficultyName(lower)) {
        return true;
    }
    const std::string_view sv(lower);

    // Key-mode prefixes: `4k`, `7k`, `10k`, `4k+1`, `4key`, `7keys`, or `4k <anything>` (e.g. "4k extra").
    if (isAsciiDigit(sv[0])) {
        std::size_t p = 0;
        while (p < sv.size() && isAsciiDigit(sv[p])) {
            ++p;
        }
        const std::string_view rest = sv.substr(p);
        if (rest == "k" || rest == "key" || rest == "keys" || rest == "k+1" ||
            startsWithAsciiIcase(rest, 0, "k ") || startsWithAsciiIcase(rest, 0, "key ")) {
            return true;
        }
        // Ordinal / Dan prefixes: `1st`, `2nd`, `3rd`, `14th`, `14th dan`, etc.
        if (rest == "st" || rest == "nd" || rest == "rd" || rest == "th" ||
            startsWithAsciiIcase(rest, 0, "st ") || startsWithAsciiIcase(rest, 0, "nd ") ||
            startsWithAsciiIcase(rest, 0, "rd ") || startsWithAsciiIcase(rest, 0, "th ")) {
            return true;
        }
    }

    // `dan <...>` or `sp<digits>`
    if (startsWithAsciiIcase(sv, 0, "dan ") || startsWithAsciiIcase(sv, 0, "extra dan")) {
        return true;
    }

    static constexpr std::array<std::string_view, 36> kNonArtistTokens{
        "mania",     "taiko", "catch",     "ctb",        "osu",    "std",        "standard", "pad",
        "ring",      "slide", "live",      "cube",       "key",    "final",      "alpha",    "beta",
        "gamma",     "delta", "epsilon",   "zeta",       "eta",    "overjoy",    "dan",      "boss",
        "challenge", "jack",  "chordjack", "cj",         "stream", "jumpstream", "js",       "handstream",
        "hs",        "tech",  "technical", "highdensity"};
    if (std::find(kNonArtistTokens.begin(), kNonArtistTokens.end(), sv) != kNonArtistTokens.end()) {
        return true;
    }
    return sv == "high density" || sv == "longnote" || sv == "long note" || sv == "ln" || sv == "rice" ||
           sv == "hybrid" || sv == "vibro" || sv == "speed" || sv == "stamina" || sv == "sv" ||
           sv == "dump" || sv == "dense" || sv == "novice" || sv == "exhaust" || sv == "lunatic";
}

bool looksLikeSongName(std::string_view version) {
    const std::string cleaned = cleanSongName(version);
    const std::size_t dash = cleaned.find(" - ");
    if (dash == std::string::npos || dash == 0 || dash + 3 >= cleaned.size()) {
        return false;
    }
    const std::string_view left = text::trim(std::string_view(cleaned).substr(0, dash));
    const std::string_view right = text::trim(std::string_view(cleaned).substr(dash + 3));
    return !left.empty() && !right.empty() && !isNonArtistPrefix(left) && !isGenericDifficultyName(right);
}

bool nearlyEqual(double a, double b, double tolerance) {
    return std::abs(a - b) <= tolerance * std::max(std::abs(a), std::abs(b));
}

double roundRate(double rate) {
    return std::round(rate * 100.0) / 100.0;
}

std::vector<Group> groupByAudio(const ChartSet& set) {
    std::vector<Group> groups;
    std::map<std::string, std::size_t> byKey;
    std::vector<std::vector<std::string>> titles;
    std::vector<std::vector<std::string>> titlesUnicode;
    std::vector<std::vector<std::string>> artists;
    std::vector<std::vector<std::string>> artistsUnicode;
    std::vector<std::vector<double>> bpms;

    for (std::size_t i = 0; i < set.charts.size(); ++i) {
        const Chart& chart = set.charts[i];
        if (chart.audioFile.empty()) {
            continue;
        }
        const std::string key = text::toLowerAscii(chart.audioFile);
        auto [it, inserted] = byKey.try_emplace(key, groups.size());
        if (inserted) {
            groups.push_back({});
            groups.back().audioFile = chart.audioFile;
            groups.back().firstVersion = chart.version;
            titles.emplace_back();
            titlesUnicode.emplace_back();
            artists.emplace_back();
            artistsUnicode.emplace_back();
            bpms.emplace_back();
        }
        Group& g = groups[it->second];
        g.charts.push_back(i);
        g.versionsText += chart.version + ' ';
        if (chart.format == ChartFormat::Malody) {
            g.versionsText += fileStem(chart.file) + ' ';
        }
        titles[it->second].push_back(chart.title);
        titlesUnicode[it->second].push_back(chart.titleUnicode);
        artists[it->second].push_back(chart.artist);
        artistsUnicode[it->second].push_back(chart.artistUnicode);
        bpms[it->second].push_back(chart.mainBpm);
    }

    for (std::size_t i = 0; i < groups.size(); ++i) {
        Group& g = groups[i];
        g.title = mostCommon(titles[i]);
        g.titleUnicode = mostCommon(titlesUnicode[i]);
        g.artist = mostCommon(artists[i]);
        g.artistUnicode = mostCommon(artistsUnicode[i]);
        g.mainBpm = median(bpms[i]);
        g.audioRate = rateFromAudioName(g.audioFile);
        g.versionRate = rateFromVersion(g.versionsText);
        g.pitch = pitchHint(g.audioFile + ' ' + g.versionsText);
        g.cut = cutHint(g.audioFile + ' ' + g.title + ' ' + g.versionsText);
    }
    return groups;
}

AnalyzedTrack baseTrackFrom(const Group& g) {
    AnalyzedTrack t;
    t.audioFile = g.audioFile;
    t.charts = g.charts;
    t.title = g.title;
    t.titleUnicode = g.titleUnicode;
    t.artist = g.artist;
    t.artistUnicode = g.artistUnicode;
    t.mainBpm = g.mainBpm;
    return t;
}

std::optional<RateToken> rateOf(const Group& g) {
    if (g.audioRate) {
        return g.audioRate;
    }
    // Rule 6 ("[0.8]") is too weak on its own; it is only used together with a BPM ratio.
    if (g.versionRate && g.versionRate->rule != 6) {
        return g.versionRate;
    }
    return std::nullopt;
}

void addRateEvidence(AnalyzedTrack& t, const Group& g) {
    if (g.audioRate) {
        t.evidence.push_back({Signal::AudioNameRate, g.audioRate->rate, g.audioRate->rule});
    }
    if (g.versionRate) {
        t.evidence.push_back({Signal::VersionRate, g.versionRate->rate, g.versionRate->rule});
    }
}

VersionKind kindForCut(CutHint cut) {
    switch (cut) {
    case CutHint::TvSize:
        return VersionKind::TvSize;
    case CutHint::Cut:
        return VersionKind::Cut;
    case CutHint::Extended:
        return VersionKind::Extended;
    case CutHint::None:
        break;
    }
    return VersionKind::Alt;
}

bool hasPackWordsInText(std::string_view s, bool allowLeadingVa) noexcept {
    // Equivalent to `\bpacks?\b|various\s*artists?|\bv\.\s?a\.?|^va\s*-|\bcompilation\b|\bmappool\b`.
    if (allowLeadingVa && startsWithAsciiIcase(s, 0, "va")) {
        const std::size_t p = skipAsciiSpaces(s, 2);
        if (p < s.size() && s[p] == '-') {
            return true;
        }
    }
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = toLowerAsciiChar(s[i]);
        if (c == 'p' && atWordBoundary(s, i) && startsWithAsciiIcase(s, i, "pack")) {
            std::size_t end = i + 4;
            if (end < s.size() && toLowerAsciiChar(s[end]) == 's') {
                ++end;
            }
            if (atWordBoundary(s, end)) {
                return true;
            }
        } else if (c == 'v') {
            if (startsWithAsciiIcase(s, i, "various")) {
                const std::size_t p = skipAsciiSpaces(s, i + 7);
                if (startsWithAsciiIcase(s, p, "artist")) {
                    return true;
                }
            }
            if (atWordBoundary(s, i) && i + 1 < s.size() && s[i + 1] == '.') {
                std::size_t p = i + 2;
                if (p < s.size() && isAsciiSpace(s[p])) {
                    ++p;
                }
                if (p < s.size() && toLowerAsciiChar(s[p]) == 'a') {
                    return true;
                }
            }
        } else if (c == 'c' && atWordBoundary(s, i) && startsWithAsciiIcase(s, i, "compilation") &&
                   atWordBoundary(s, i + 11)) {
            return true;
        } else if (c == 'm' && atWordBoundary(s, i) && startsWithAsciiIcase(s, i, "mappool") &&
                   atWordBoundary(s, i + 7)) {
            return true;
        }
    }
    return false;
}

bool hasPackWords(const ChartSet& set, const std::vector<Group>& groups) {
    std::string folderName = text::percentDecode(text::toUtf8(set.folder.filename()));
    for (char& c : folderName) {
        if (c == '_') {
            c = ' ';
        }
    }
    if (hasPackWordsInText(folderName, true)) {
        return true;
    }
    for (const Group& g : groups) {
        if (hasPackWordsInText(g.title, false) || hasPackWordsInText(g.artist, false)) {
            return true;
        }
    }
    return false;
}

bool isPack(const ChartSet& set, const std::vector<Group>& groups, std::vector<Evidence>& evidence) {
    if (groups.size() < 2) {
        return false;
    }
    std::set<std::string> distinctTitles;
    std::set<std::string> distinctVersions;
    std::size_t songNamed = 0;
    for (const Group& g : groups) {
        distinctTitles.insert(comparableTitle(g.title));
        // Rate decorations stripped: a speed pack repeats one name ("4K - Jake [0.8]", "4K - Jake [1.2]").
        distinctVersions.insert(text::toLowerAscii(cleanSongName(g.firstVersion)));
        if (looksLikeSongName(g.firstVersion)) {
            ++songNamed;
        }
    }
    const double n = static_cast<double>(groups.size());
    // (a) different titles for most audio files
    if (distinctTitles.size() >= 2 && static_cast<double>(distinctTitles.size()) >= 0.5 * n) {
        evidence.push_back({Signal::TitlesDiffer, static_cast<double>(distinctTitles.size()), 0});
        return true;
    }
    // (b) one container title, but the difficulty names carry different "Artist - Title"s
    if (groups.size() >= kMinPackSize && static_cast<double>(songNamed) >= 0.5 * n &&
        static_cast<double>(distinctVersions.size()) >= 0.5 * n) {
        evidence.push_back({Signal::SongNamesInVersions, static_cast<double>(songNamed) / n, 0});
        return true;
    }
    // (c) the folder calls itself a pack. A single song (or marathon compilation) released in speed
    // variants ("Marathon", "Marathon 1.05x", or bare "1.0x" / "1.1x" / "0.9x") stays a speed set.
    if (hasPackWords(set, groups)) {
        std::size_t withRate = 0;
        std::set<std::string> nonRateVersions;
        for (const Group& g : groups) {
            if (rateOf(g) || g.versionRate) {
                ++withRate;
            }
            const std::string cleaned = text::toLowerAscii(cleanSongName(g.firstVersion));
            if (!isRateOrNumericOnly(cleaned)) {
                nonRateVersions.insert(cleaned);
            }
        }
        const bool sameTitleSpeedPack = distinctTitles.size() == 1 &&
                                        static_cast<double>(withRate) >= 0.6 * (n - 1) && songNamed == 0 &&
                                        nonRateVersions.size() <= std::max<std::size_t>(1, groups.size() / 5);
        if (!sameTitleSpeedPack) {
            evidence.push_back({Signal::PackWords, 0.0, 0});
            return true;
        }
    }
    return false;
}

bool isVariousArtist(std::string_view artist) {
    const std::string lower = text::toLowerAscii(text::trim(artist));
    return lower == "various artists" || lower == "various artist" || lower == "various" || lower == "va" ||
           lower == "v.a." || lower == "v.a";
}

AnalyzedTrack packTrack(const Group& g, const std::string& setArtist, bool sharedContainerTitle,
                        bool mixedMultiSongFolder) {
    AnalyzedTrack t = baseTrackFrom(g);
    t.fromPack = true;
    const std::string fallbackArtist =
        (!g.artist.empty() && !isVariousArtist(g.artist)) ? g.artist : setArtist;

    auto fromName = [&](std::string_view source, Signal signal, double confidence) {
        const std::string cleaned = cleanSongName(source);
        const std::size_t dash = cleaned.find(" - ");
        if (dash == std::string::npos || dash == 0 || dash + 3 >= cleaned.size()) {
            return false;
        }
        const std::string left = std::string(text::trim(std::string_view(cleaned).substr(0, dash)));
        const std::string right = std::string(text::trim(std::string_view(cleaned).substr(dash + 3)));
        if (right.empty() || isGenericDifficultyName(right)) {
            return false;
        }
        if (isNonArtistPrefix(left)) {
            // "1 - Vista", "4K - [Dark Angel] Lv.36", "Chordjack - Hand in Hand": leading token
            // is a slot / key-mode / pattern tag, not an artist.
            t.artist = fallbackArtist;
            t.title = right;
        } else {
            t.artist = left;
            t.title = right;
        }
        t.artistUnicode.clear();
        t.titleUnicode.clear();
        t.confidence = confidence;
        t.evidence.push_back({signal, 0.0, 0});
        return true;
    };

    const bool titleLooksLikePack = hasPackWordsInText(g.title, false);
    const bool versionIsRealSongName = looksLikeSongName(g.firstVersion);
    const bool titleIsContainer = comparableTitle(g.title).empty() || isVariousArtist(g.artist) ||
                                  titleLooksLikePack ||
                                  (sharedContainerTitle && (!mixedMultiSongFolder || versionIsRealSongName));
    if (titleIsContainer) {
        if (!g.title.empty()) {
            t.packTitle = g.title;
        }
        if (!fromName(g.firstVersion, Signal::MetadataFromVersion, 0.75) &&
            !fromName(fileStem(std::filesystem::path(text::fromUtf8(g.audioFile))),
                      Signal::MetadataFromFileName, 0.6)) {
            const std::string cleanedVer = cleanSongName(g.firstVersion);
            const std::string cleanedFile =
                cleanSongName(fileStem(std::filesystem::path(text::fromUtf8(g.audioFile))));
            if (!isGenericDifficultyName(cleanedVer)) {
                t.title = cleanedVer;
                t.titleUnicode.clear();
                t.artist = fallbackArtist;
                t.artistUnicode.clear();
                t.confidence = 0.55;
                t.evidence.push_back({Signal::MetadataFromVersion, 0.0, 0});
            } else if (!cleanedFile.empty() && !isRateOrNumericOnly(cleanedFile)) {
                t.title = cleanedFile;
                t.titleUnicode.clear();
                t.artist = fallbackArtist;
                t.artistUnicode.clear();
                t.confidence = 0.45;
                t.evidence.push_back({Signal::MetadataFromFileName, 0.0, 0});
            } else {
                const std::string suffix = !cleanedVer.empty() ? cleanedVer : cleanedFile;
                t.title = (!g.title.empty() && !suffix.empty()) ? (g.title + " #" + suffix) : g.title;
                t.titleUnicode.clear();
                t.artist = fallbackArtist;
                t.artistUnicode.clear();
                t.confidence = 0.4;
                t.evidence.push_back({Signal::MetadataFallback, 0.0, 0});
            }
        }
    } else {
        t.confidence = 0.8; // each audio already carries its own title
    }

    if (const auto rate = rateOf(g)) {
        t.kind = VersionKind::Speed;
        t.rate = rate->rate;
        t.pitch = g.pitch;
        t.evidence.push_back({Signal::NoBaseInFolder, 0.0, 0});
        addRateEvidence(t, g);
        t.confidence = std::min(t.confidence, 0.7);
    } else if (g.cut != CutHint::None) {
        t.kind = kindForCut(g.cut);
        t.evidence.push_back({Signal::CutWord, static_cast<double>(g.cut), 0});
    }
    return t;
}

bool isPlainAudioFile(std::string_view fileName) noexcept {
    if (!startsWithAsciiIcase(fileName, 0, "audio.") || fileName.size() <= 6) {
        return false;
    }
    for (std::size_t i = 6; i < fileName.size(); ++i) {
        if (!isAsciiWord(fileName[i])) {
            return false;
        }
    }
    return true;
}

std::size_t chooseBase(const std::vector<Group>& groups, bool& found) {
    std::optional<std::size_t> best;
    auto score = [&](const Group& g) {
        int s = static_cast<int>(g.charts.size());
        if (isPlainAudioFile(g.audioFile)) {
            s += 1000;
        }
        return s;
    };
    for (std::size_t i = 0; i < groups.size(); ++i) {
        const auto rate = rateOf(groups[i]);
        const bool unscaled = !rate || nearlyEqual(rate->rate, 1.0, 0.005);
        if (!unscaled) {
            continue;
        }
        if (!best || score(groups[i]) > score(groups[*best])) {
            best = i;
        }
    }
    found = best.has_value();
    return best.value_or(0);
}

} // namespace

namespace {

char matchingClose(char open) {
    if (open == '(') {
        return ')';
    }
    if (open == '[') {
        return ']';
    }
    if (open == '{') {
        return '}';
    }
    return '\0';
}

char matchingOpen(char close) {
    if (close == ')') {
        return '(';
    }
    if (close == ']') {
        return '[';
    }
    if (close == '}') {
        return '{';
    }
    return '\0';
}

/// Strips one balanced leading bracket group `(..)` / `[..]` / `{..}` if it does not consume all text.
bool stripLeadingBracket(std::string& s) {
    s = std::string(text::trim(s));
    if (s.empty()) {
        return false;
    }
    const char open = s.front();
    const char close = matchingClose(open);
    if (close == '\0') {
        return false;
    }
    int depth = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == open) {
            ++depth;
        } else if (s[i] == close) {
            --depth;
            if (depth == 0) {
                const std::string rest(text::trim(std::string_view(s).substr(i + 1)));
                if (rest.empty()) {
                    return false; // Don't wipe the whole string if it's only a bracketed name.
                }
                s = rest;
                return true;
            }
        }
    }
    return false;
}

/// Strips one balanced trailing bracket group `(..)` / `[..]` / `{..}` (supports arbitrary nesting
/// like `(Thunderstorm [1.15x Rate])` or `[[Crz]name]`) without ever touching brackets in the
/// middle of the string (such as `Camellia (feat. Hatsune Miku)`).
bool stripTrailingBracket(std::string& s) {
    s = std::string(text::trim(s));
    if (s.empty()) {
        return false;
    }
    const char close = s.back();
    const char open = matchingOpen(close);
    if (open == '\0') {
        return false;
    }
    int depth = 0;
    for (std::size_t i = s.size(); i-- > 0;) {
        if (s[i] == close) {
            ++depth;
        } else if (s[i] == open) {
            --depth;
            if (depth == 0) {
                const std::string head(text::trim(std::string_view(s).substr(0, i)));
                if (head.empty()) {
                    return false;
                }
                s = head;
                return true;
            }
        }
    }
    return false;
}

/// Strips one trailing rate suffix matching
/// `(?:[\s_]+(?:x\s*\d+(?:[.,]\d+)?|\d+(?:[.,]\d+)?\s*x|\d+[.,]\d+))\s*$`.
void stripTrailingRateSuffix(std::string& s) {
    s = std::string(text::trim(s));
    if (s.empty()) {
        return;
    }
    const std::string_view sv(s);
    // Find the leftmost `[\s_]+` separator whose remainder is a valid trailing rate token.
    for (std::size_t i = 0; i < sv.size(); ++i) {
        if (!isAsciiSpace(sv[i]) && sv[i] != '_') {
            continue;
        }
        std::size_t tokenStart = i;
        while (tokenStart < sv.size() && (isAsciiSpace(sv[tokenStart]) || sv[tokenStart] == '_')) {
            ++tokenStart;
        }
        if (tokenStart >= sv.size()) {
            break;
        }
        const std::string_view tok = sv.substr(tokenStart);
        bool matches = false;
        if (toLowerAsciiChar(tok[0]) == 'x') {
            const std::size_t p = skipAsciiSpaces(tok, 1);
            const std::size_t end = scanAsciiDecimal(tok, p);
            matches = end > p && end == tok.size();
        } else if (isAsciiDigit(tok[0])) {
            const std::size_t numEnd = scanAsciiDecimal(tok, 0);
            const std::size_t tail = skipAsciiSpaces(tok, numEnd);
            if (tail + 1 == tok.size() && toLowerAsciiChar(tok[tail]) == 'x') {
                matches = true;
            } else if (numEnd == tok.size()) {
                // Plain decimal like `1.18` or `1,15` (must contain decimal separator).
                for (std::size_t k = 0; k < numEnd; ++k) {
                    if (tok[k] == '.' || tok[k] == ',') {
                        matches = true;
                        break;
                    }
                }
            }
        }
        if (matches) {
            s = std::string(text::trim(sv.substr(0, i)));
            return;
        }
        i = tokenStart - 1;
    }
}

} // namespace

std::string cleanSongName(std::string_view input) {
    // Only strip explicit rate suffixes (with 'x' or a decimal separator like 1.18 / 1,1x) so plain
    // numeric titles such as "DASU - 8 6" are never truncated.
    std::string s(text::trim(input));
    for (int i = 0; i < 6; ++i) {
        if (!stripLeadingBracket(s)) {
            break;
        }
    }
    for (int i = 0; i < 8; ++i) {
        const std::string before = s;
        (void)stripTrailingBracket(s);
        stripTrailingRateSuffix(s);
        if (s == before) {
            break;
        }
    }
    return std::string(text::trim(s));
}

ChartSetAnalysis analyzeChartSet(const ChartSet& set) {
    ChartSetAnalysis analysis;
    const std::vector<Group> groups = groupByAudio(set);
    if (groups.empty()) {
        return analysis;
    }

    if (groups.size() == 1) {
        const Group& g = groups.front();
        AnalyzedTrack t = baseTrackFrom(g);
        if (const auto rate = rateOf(g); rate && !nearlyEqual(rate->rate, 1.0, 0.005)) {
            t.kind = VersionKind::Speed;
            t.rate = rate->rate;
            t.pitch = g.pitch;
            t.confidence = 0.7;
            addRateEvidence(t, g);
            t.evidence.push_back({Signal::NoBaseInFolder, 0.0, 0});
        } else if (g.cut != CutHint::None) {
            t.kind = kindForCut(g.cut);
            t.confidence = 0.8;
            t.evidence.push_back({Signal::CutWord, static_cast<double>(g.cut), 0});
        }
        analysis.tracks.push_back(std::move(t));
        return analysis;
    }

    std::vector<Evidence> packEvidence;
    if (isPack(set, groups, packEvidence)) {
        analysis.kind = SetKind::Pack;
        const std::string setArtist = mostCommon([&] {
            std::vector<std::string> a;
            for (const Group& g : groups) {
                a.push_back(g.artist);
            }
            return a;
        }());
        std::map<std::string, int> titleCounts;
        for (const Group& g : groups) {
            const std::string ct = comparableTitle(g.title);
            if (!ct.empty()) {
                ++titleCounts[ct];
            }
        }
        const bool mixedMultiSongFolder =
            titleCounts.size() >= 3 &&
            static_cast<double>(titleCounts.size()) >= 0.5 * static_cast<double>(groups.size());
        for (const Group& g : groups) {
            const std::string ct = comparableTitle(g.title);
            const bool sharedTitle = !ct.empty() && titleCounts[ct] >= 2;
            AnalyzedTrack t = packTrack(g, setArtist, sharedTitle, mixedMultiSongFolder);
            t.evidence.insert(t.evidence.begin(), packEvidence.begin(), packEvidence.end());
            analysis.tracks.push_back(std::move(t));
        }
        return analysis;
    }

    analysis.kind = SetKind::Versions;
    bool hasBase = false;
    const std::size_t baseIndex = chooseBase(groups, hasBase);
    const Group* base = hasBase ? &groups[baseIndex] : nullptr;

    for (std::size_t i = 0; i < groups.size(); ++i) {
        const Group& g = groups[i];
        AnalyzedTrack t = baseTrackFrom(g);
        if (base == &g) {
            t.kind = g.cut == CutHint::TvSize ? VersionKind::TvSize : VersionKind::Original;
            t.confidence = 0.95;
            analysis.tracks.push_back(std::move(t));
            continue;
        }

        const auto token = rateOf(g);
        const std::optional<double> weakToken = g.versionRate && g.versionRate->rule == 6
                                                    ? std::optional<double>(g.versionRate->rate)
                                                    : std::nullopt;
        std::optional<double> bpmRatio;
        if (base != nullptr && g.mainBpm > 0.0 && base->mainBpm > 0.0) {
            bpmRatio = g.mainBpm / base->mainBpm;
            t.evidence.push_back({Signal::BpmRatio, *bpmRatio, 0});
        }
        addRateEvidence(t, g);

        if (token && bpmRatio && nearlyEqual(token->rate, *bpmRatio, kRateTolerance)) {
            t.kind = VersionKind::Speed;
            t.rate = token->rate;
            t.confidence = 0.95;
        } else if (weakToken && bpmRatio && nearlyEqual(*weakToken, *bpmRatio, kRateTolerance)) {
            t.kind = VersionKind::Speed;
            t.rate = *weakToken;
            t.confidence = 0.9;
        } else if (token && bpmRatio) {
            // Name and BPM disagree. A BPM ratio far from 1 still means a speed change.
            t.evidence.push_back({Signal::BpmRatioConflict, *bpmRatio, 0});
            if (!nearlyEqual(*bpmRatio, 1.0, kRateTolerance) && *bpmRatio >= kMinSpeedRate &&
                *bpmRatio <= kMaxSpeedRate) {
                t.kind = VersionKind::Speed;
                t.rate = roundRate(*bpmRatio);
                t.confidence = 0.6;
            } else {
                t.kind = VersionKind::Alt;
                t.confidence = 0.5;
            }
        } else if (token) {
            t.kind = VersionKind::Speed;
            t.rate = token->rate;
            t.confidence = 0.7;
            if (base == nullptr) {
                t.evidence.push_back({Signal::NoBaseInFolder, 0.0, 0});
            }
        } else if (bpmRatio && !nearlyEqual(*bpmRatio, 1.0, kRateTolerance) && *bpmRatio >= kMinSpeedRate &&
                   *bpmRatio <= kMaxSpeedRate) {
            t.kind = VersionKind::Speed;
            t.rate = roundRate(*bpmRatio);
            t.confidence = 0.75;
        } else if (g.cut != CutHint::None) {
            t.kind = kindForCut(g.cut);
            t.confidence = 0.8;
            t.evidence.push_back({Signal::CutWord, static_cast<double>(g.cut), 0});
        } else {
            t.kind = VersionKind::Alt;
            t.confidence = 0.6;
        }

        if (t.kind == VersionKind::Speed) {
            t.pitch = g.pitch;
        }
        if (base != nullptr) {
            t.baseTrack = baseIndex;
        }
        analysis.tracks.push_back(std::move(t));
    }
    return analysis;
}

} // namespace opus::library
