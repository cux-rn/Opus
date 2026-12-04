// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/library/SmartQuery.h"

#include "opus/library/SearchText.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>

namespace opus::library {

namespace {

std::string asciiLower(std::string_view sv) {
    std::string out(sv);
    for (char& ch : out) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return out;
}

std::optional<double> parseNumber(std::string_view sv) {
    if (sv.empty()) {
        return std::nullopt;
    }
    double val = 0.0;
    const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), val);
    if (ec != std::errc{} || ptr != sv.data() + sv.size() || !std::isfinite(val)) {
        return std::nullopt;
    }
    return val;
}

std::optional<NumericRange> parseNumericRange(std::string_view val, double strictEps) {
    if (val.empty()) {
        return std::nullopt;
    }
    NumericRange r;
    if (val.starts_with(">=")) {
        auto n = parseNumber(val.substr(2));
        if (!n) {
            return std::nullopt;
        }
        r.minVal = *n;
        return r;
    }
    if (val.starts_with("<=")) {
        auto n = parseNumber(val.substr(2));
        if (!n) {
            return std::nullopt;
        }
        r.maxVal = *n;
        return r;
    }
    if (val.starts_with('>')) {
        auto n = parseNumber(val.substr(1));
        if (!n) {
            return std::nullopt;
        }
        r.minVal = *n + strictEps;
        return r;
    }
    if (val.starts_with('<')) {
        auto n = parseNumber(val.substr(1));
        if (!n) {
            return std::nullopt;
        }
        r.maxVal = *n - strictEps;
        return r;
    }
    // Check range "lo-hi" or "lo..hi"
    std::size_t sep = val.find("..");
    std::size_t sepLen = 2;
    if (sep == std::string_view::npos) {
        sep = val.find('-', 1);
        sepLen = 1;
    }
    if (sep != std::string_view::npos) {
        const auto lo = parseNumber(val.substr(0, sep));
        const auto hi = parseNumber(val.substr(sep + sepLen));
        if (!lo && !hi) {
            return std::nullopt;
        }
        r.minVal = lo;
        r.maxVal = hi;
        return r;
    }
    const auto exact = parseNumber(val);
    if (!exact) {
        return std::nullopt;
    }
    r.minVal = *exact;
    r.maxVal = *exact;
    return r;
}

std::optional<double> parseDurationAtom(std::string_view raw) {
    if (raw.empty()) {
        return std::nullopt;
    }
    const std::string low = asciiLower(raw);
    const std::string_view sv(low);
    // Support mm:ss or hh:mm:ss
    const std::size_t c1 = sv.find(':');
    if (c1 != std::string_view::npos) {
        const std::size_t c2 = sv.find(':', c1 + 1);
        if (c2 == std::string_view::npos) {
            const auto mins = parseNumber(sv.substr(0, c1));
            const auto secs = parseNumber(sv.substr(c1 + 1));
            if (!mins || !secs || *mins < 0.0 || *secs < 0.0) {
                return std::nullopt;
            }
            return (*mins) * 60.0 + (*secs);
        }
        const auto hrs = parseNumber(sv.substr(0, c1));
        const auto mins = parseNumber(sv.substr(c1 + 1, c2 - c1 - 1));
        const auto secs = parseNumber(sv.substr(c2 + 1));
        if (!hrs || !mins || !secs || *hrs < 0.0 || *mins < 0.0 || *secs < 0.0) {
            return std::nullopt;
        }
        return (*hrs) * 3600.0 + (*mins) * 60.0 + (*secs);
    }
    if (sv.size() >= 2 && sv.back() == 'm') {
        const auto m = parseNumber(sv.substr(0, sv.size() - 1));
        return (m && *m >= 0.0) ? std::optional<double>(*m * 60.0) : std::nullopt;
    }
    if (sv.size() >= 2 && sv.back() == 's') {
        const auto s = parseNumber(sv.substr(0, sv.size() - 1));
        return (s && *s >= 0.0) ? s : std::nullopt;
    }
    if (sv.size() >= 2 && sv.back() == 'h') {
        const auto h = parseNumber(sv.substr(0, sv.size() - 1));
        return (h && *h >= 0.0) ? std::optional<double>(*h * 3600.0) : std::nullopt;
    }
    const auto sec = parseNumber(sv);
    return (sec && *sec >= 0.0) ? sec : std::nullopt;
}

std::optional<NumericRange> parseDurationRange(std::string_view raw) {
    if (raw.empty()) {
        return std::nullopt;
    }
    if (raw.size() >= 2 && raw[0] == '>' && raw[1] == '=') {
        if (auto v = parseDurationAtom(raw.substr(2))) {
            return NumericRange{*v, std::nullopt};
        }
        return std::nullopt;
    }
    if (raw.size() >= 2 && raw[0] == '<' && raw[1] == '=') {
        if (auto v = parseDurationAtom(raw.substr(2))) {
            return NumericRange{std::nullopt, *v};
        }
        return std::nullopt;
    }
    if (raw[0] == '>') {
        if (auto v = parseDurationAtom(raw.substr(1))) {
            return NumericRange{*v + 0.01, std::nullopt};
        }
        return std::nullopt;
    }
    if (raw[0] == '<') {
        if (auto v = parseDurationAtom(raw.substr(1))) {
            return NumericRange{std::nullopt, *v - 0.01};
        }
        return std::nullopt;
    }
    if (const std::size_t dots = raw.find(".."); dots != std::string_view::npos && dots > 0) {
        const auto lo = parseDurationAtom(raw.substr(0, dots));
        const auto hi = parseDurationAtom(raw.substr(dots + 2));
        if (lo && hi) {
            return NumericRange{std::min(*lo, *hi), std::max(*lo, *hi)};
        }
        return std::nullopt;
    }
    if (const std::size_t dash = raw.find('-', 1); dash != std::string_view::npos) {
        const auto lo = parseDurationAtom(raw.substr(0, dash));
        const auto hi = parseDurationAtom(raw.substr(dash + 1));
        if (lo && hi) {
            return NumericRange{std::min(*lo, *hi), std::max(*lo, *hi)};
        }
        return std::nullopt;
    }
    if (auto v = parseDurationAtom(raw)) {
        return NumericRange{std::max(0.0, *v - 1.0), *v + 1.0};
    }
    return std::nullopt;
}

std::optional<double> parseSizeBytesAtom(std::string_view raw) {
    if (raw.empty()) {
        return std::nullopt;
    }
    const std::string low = asciiLower(raw);
    const std::string_view sv(low);
    double mul = 1024.0 * 1024.0; // Default unit: MB when bare number (e.g. size:>20 => >20 MB).
    std::string_view numPart = sv;
    if (sv.size() >= 3 && sv.ends_with("gb")) {
        mul = 1024.0 * 1024.0 * 1024.0;
        numPart = sv.substr(0, sv.size() - 2);
    } else if (sv.size() >= 2 && sv.ends_with("g")) {
        mul = 1024.0 * 1024.0 * 1024.0;
        numPart = sv.substr(0, sv.size() - 1);
    } else if (sv.size() >= 3 && sv.ends_with("mb")) {
        mul = 1024.0 * 1024.0;
        numPart = sv.substr(0, sv.size() - 2);
    } else if (sv.size() >= 2 && sv.ends_with("m")) {
        mul = 1024.0 * 1024.0;
        numPart = sv.substr(0, sv.size() - 1);
    } else if (sv.size() >= 3 && sv.ends_with("kb")) {
        mul = 1024.0;
        numPart = sv.substr(0, sv.size() - 2);
    } else if (sv.size() >= 2 && sv.ends_with("k")) {
        mul = 1024.0;
        numPart = sv.substr(0, sv.size() - 1);
    } else if (sv.size() >= 2 && sv.ends_with("b")) {
        mul = 1.0;
        numPart = sv.substr(0, sv.size() - 1);
    }
    const auto n = parseNumber(numPart);
    return (n && *n >= 0.0) ? std::optional<double>(*n * mul) : std::nullopt;
}

std::optional<NumericRange> parseSizeRange(std::string_view raw) {
    if (raw.empty()) {
        return std::nullopt;
    }
    if (raw.size() >= 2 && raw[0] == '>' && raw[1] == '=') {
        if (auto v = parseSizeBytesAtom(raw.substr(2))) {
            return NumericRange{*v, std::nullopt};
        }
        return std::nullopt;
    }
    if (raw.size() >= 2 && raw[0] == '<' && raw[1] == '=') {
        if (auto v = parseSizeBytesAtom(raw.substr(2))) {
            return NumericRange{std::nullopt, *v};
        }
        return std::nullopt;
    }
    if (raw[0] == '>') {
        if (auto v = parseSizeBytesAtom(raw.substr(1))) {
            return NumericRange{*v + 1.0, std::nullopt};
        }
        return std::nullopt;
    }
    if (raw[0] == '<') {
        if (auto v = parseSizeBytesAtom(raw.substr(1))) {
            return NumericRange{std::nullopt, *v - 1.0};
        }
        return std::nullopt;
    }
    if (const std::size_t dots = raw.find(".."); dots != std::string_view::npos && dots > 0) {
        const auto lo = parseSizeBytesAtom(raw.substr(0, dots));
        const auto hi = parseSizeBytesAtom(raw.substr(dots + 2));
        if (lo && hi) {
            return NumericRange{std::min(*lo, *hi), std::max(*lo, *hi)};
        }
        return std::nullopt;
    }
    if (const std::size_t dash = raw.find('-', 1); dash != std::string_view::npos) {
        const auto lo = parseSizeBytesAtom(raw.substr(0, dash));
        const auto hi = parseSizeBytesAtom(raw.substr(dash + 1));
        if (lo && hi) {
            return NumericRange{std::min(*lo, *hi), std::max(*lo, *hi)};
        }
        return std::nullopt;
    }
    if (auto v = parseSizeBytesAtom(raw)) {
        return NumericRange{std::max(0.0, *v * 0.9), *v * 1.1};
    }
    return std::nullopt;
}

std::optional<double> parseAgeSecondsAtom(std::string_view raw) {
    if (raw.empty()) {
        return std::nullopt;
    }
    const std::string low = asciiLower(raw);
    const std::string_view sv(low);
    double mul = 86400.0; // Default unit: days when bare number (e.g. added:7 => within 7 days).
    std::string_view numPart = sv;
    auto stripSuffix = [&](std::string_view sfx, double factor) -> bool {
        if (sv.size() > sfx.size() && sv.ends_with(sfx)) {
            mul = factor;
            numPart = sv.substr(0, sv.size() - sfx.size());
            return true;
        }
        return false;
    };
    (void)(stripSuffix("months", 30.0 * 86400.0) || stripSuffix("month", 30.0 * 86400.0) ||
           stripSuffix("mo", 30.0 * 86400.0) || stripSuffix("weeks", 7.0 * 86400.0) ||
           stripSuffix("week", 7.0 * 86400.0) || stripSuffix("wk", 7.0 * 86400.0) ||
           stripSuffix("w", 7.0 * 86400.0) || stripSuffix("years", 365.0 * 86400.0) ||
           stripSuffix("year", 365.0 * 86400.0) || stripSuffix("yr", 365.0 * 86400.0) ||
           stripSuffix("y", 365.0 * 86400.0) || stripSuffix("days", 86400.0) || stripSuffix("day", 86400.0) ||
           stripSuffix("d", 86400.0) || stripSuffix("hours", 3600.0) || stripSuffix("hour", 3600.0) ||
           stripSuffix("hr", 3600.0) || stripSuffix("h", 3600.0));
    const auto n = parseNumber(numPart);
    return (n && *n >= 0.0) ? std::optional<double>(*n * mul) : std::nullopt;
}

std::optional<NumericRange> parseAgeRange(std::string_view raw) {
    if (raw.empty()) {
        return std::nullopt;
    }
    if (raw.size() >= 2 && raw[0] == '>' && raw[1] == '=') {
        if (auto v = parseAgeSecondsAtom(raw.substr(2))) {
            return NumericRange{*v, std::nullopt};
        }
        return std::nullopt;
    }
    if (raw.size() >= 2 && raw[0] == '<' && raw[1] == '=') {
        if (auto v = parseAgeSecondsAtom(raw.substr(2))) {
            return NumericRange{0.0, *v};
        }
        return std::nullopt;
    }
    if (raw[0] == '>') {
        if (auto v = parseAgeSecondsAtom(raw.substr(1))) {
            return NumericRange{*v + 1.0, std::nullopt};
        }
        return std::nullopt;
    }
    if (raw[0] == '<') {
        if (auto v = parseAgeSecondsAtom(raw.substr(1))) {
            return NumericRange{0.0, std::max(0.0, *v - 1.0)};
        }
        return std::nullopt;
    }
    if (const std::size_t dots = raw.find(".."); dots != std::string_view::npos && dots > 0) {
        const auto lo = parseAgeSecondsAtom(raw.substr(0, dots));
        const auto hi = parseAgeSecondsAtom(raw.substr(dots + 2));
        if (lo && hi) {
            return NumericRange{std::min(*lo, *hi), std::max(*lo, *hi)};
        }
        return std::nullopt;
    }
    // Bare age like `added:7d` or `added:30d` means "within the last 7 / 30 days".
    if (auto v = parseAgeSecondsAtom(raw)) {
        return NumericRange{0.0, *v};
    }
    return std::nullopt;
}

std::optional<bool> parseBool(std::string_view val) {
    const std::string low = asciiLower(val);
    if (low == "true" || low == "yes" || low == "1" || low == "on") {
        return true;
    }
    if (low == "false" || low == "no" || low == "0" || low == "off") {
        return false;
    }
    return std::nullopt;
}

void pushNormalizedTerms(std::vector<std::string>& dst, std::string_view raw) {
    const std::string norm = normalizeSearchText(raw);
    std::size_t pos = 0;
    while (pos < norm.size()) {
        while (pos < norm.size() && norm[pos] == ' ') {
            ++pos;
        }
        if (pos >= norm.size()) {
            break;
        }
        const std::size_t end = norm.find(' ', pos);
        dst.emplace_back(norm.substr(pos, end == std::string::npos ? std::string::npos : end - pos));
        if (end == std::string::npos) {
            break;
        }
        pos = end + 1;
    }
}

} // namespace

SmartQuery parseSmartQuery(std::string_view query) {
    auto canonicalSource = [](std::string_view raw) -> std::string {
        const std::string low = asciiLower(raw);
        if (low == "osu" || low == "osu!") {
            return "osu";
        }
        if (low == "lazer" || low == "osulazer" || low == "osu!lazer") {
            return "lazer";
        }
        if (low == "malody") {
            return "malody";
        }
        if (low == "stepmania" || low == "sm" || low == "etterna" || low == "itg") {
            return "stepmania";
        }
        if (low == "quaver" || low == "qua") {
            return "quaver";
        }
        if (low == "taiko" || low == "tja") {
            return "taiko";
        }
        if (low == "gd" || low == "geometrydash") {
            return "gd";
        }
        if (low == "folder" || low == "local" || low == "music") {
            return "folder";
        }
        return {};
    };

    SmartQuery out;
    std::size_t pos = 0;
    while (pos < query.size()) {
        while (pos < query.size() &&
               (query[pos] == ' ' || query[pos] == '\t' || query[pos] == '\r' || query[pos] == '\n')) {
            ++pos;
        }
        if (pos >= query.size()) {
            break;
        }
        std::string rawToken;
        bool inQuotes = false;
        while (pos < query.size()) {
            const char ch = query[pos];
            if (ch == '"') {
                inQuotes = !inQuotes;
                ++pos;
                continue;
            }
            if (!inQuotes && (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n')) {
                break;
            }
            rawToken.push_back(ch);
            ++pos;
        }
        if (rawToken.empty()) {
            continue;
        }

        bool negated = false;
        std::string_view token = rawToken;
        if (token.size() > 1 && token.front() == '-') {
            negated = true;
            token = token.substr(1);
        }

        const std::size_t colon = token.find(':');
        bool consumed = false;
        if (token.size() > 1 && token.front() == '#') {
            const std::string tag = asciiLower(token.substr(1));
            if (!tag.empty()) {
                (negated ? out.excludedTagTerms : out.tagTerms).push_back(tag);
                consumed = true;
            }
        }
        if (!consumed && colon != std::string_view::npos && colon > 0 && colon + 1 < token.size()) {
            const std::string key = asciiLower(token.substr(0, colon));
            const std::string_view val = token.substr(colon + 1);
            if (!negated && key == "bpm") {
                if (auto r = parseNumericRange(val, 1e-4)) {
                    out.bpmRange = *r;
                    consumed = true;
                }
            } else if (key == "sr" || key == "diff") {
                if (auto r = parseNumericRange(val, 0.05)) {
                    (negated ? out.excludedSrRange : out.srRange) = *r;
                    consumed = true;
                }
            } else if (key == "mode") {
                const std::string low = asciiLower(val);
                std::string canon;
                if (low == "osu" || low == "std" || low == "standard") {
                    canon = "osu";
                } else if (low == "taiko") {
                    canon = "taiko";
                } else if (low == "catch" || low == "ctb" || low == "fruits") {
                    canon = "catch";
                } else if (low == "mania") {
                    canon = "mania";
                }
                if (!canon.empty()) {
                    if (negated) {
                        out.excludedModes.push_back(std::move(canon));
                    } else {
                        out.modeFilter = std::move(canon);
                    }
                    consumed = true;
                }
            } else if (!negated && (key == "dur" || key == "duration" || key == "len" || key == "length")) {
                if (auto r = parseDurationRange(val)) {
                    out.durationRange = *r;
                    consumed = true;
                }
            } else if (!negated && (key == "size" || key == "filesize")) {
                if (auto r = parseSizeRange(val)) {
                    out.sizeRange = *r;
                    consumed = true;
                }
            } else if (key == "added" || key == "age") {
                if (auto r = parseAgeRange(val)) {
                    (negated ? out.excludedAddedAgeRange : out.addedAgeRange) = *r;
                    consumed = true;
                }
            } else if (key == "tag" || key == "tags") {
                std::string low = asciiLower(val);
                if (!low.empty() && low.front() == '#') {
                    low.erase(low.begin());
                }
                if (!low.empty()) {
                    (negated ? out.excludedTagTerms : out.tagTerms).push_back(std::move(low));
                    consumed = true;
                }
            } else if (!negated && (key == "rating" || key == "star" || key == "stars")) {
                if (auto r = parseNumericRange(val, 0.5)) {
                    out.ratingRange = *r;
                    consumed = true;
                }
            } else if (!negated && (key == "plays" || key == "play" || key == "playcount")) {
                if (auto r = parseNumericRange(val, 0.5)) {
                    out.playCountRange = *r;
                    consumed = true;
                }
            } else if (key == "mapper") {
                const std::string low = asciiLower(val);
                if (!low.empty()) {
                    (negated ? out.excludedMapperTerms : out.mapperTerms).push_back(low);
                    consumed = true;
                }
            } else if (key == "title" || key == "song") {
                const std::string low = asciiLower(val);
                if (!low.empty()) {
                    (negated ? out.excludedTitleTerms : out.titleTerms).push_back(low);
                    consumed = true;
                }
            } else if (key == "artist" || key == "composer") {
                const std::string low = asciiLower(val);
                if (!low.empty()) {
                    (negated ? out.excludedArtistTerms : out.artistTerms).push_back(low);
                    consumed = true;
                }
            } else if (key == "album") {
                const std::string low = asciiLower(val);
                if (!low.empty()) {
                    (negated ? out.excludedAlbumTerms : out.albumTerms).push_back(low);
                    consumed = true;
                }
            } else if (key == "path" || key == "folder" || key == "dir") {
                std::string low = asciiLower(val);
                for (char& ch : low) {
                    if (ch == '\\') {
                        ch = '/';
                    }
                }
                if (!low.empty()) {
                    (negated ? out.excludedPathTerms : out.pathTerms).push_back(std::move(low));
                    consumed = true;
                }
            } else if (key == "source" || key == "src") {
                if (std::string src = canonicalSource(val); !src.empty()) {
                    if (negated) {
                        out.excludedSources.push_back(std::move(src));
                    } else {
                        out.sourceFilter = std::move(src);
                    }
                    consumed = true;
                }
            } else if (key == "ext" || key == "format" || key == "codec") {
                std::string low = asciiLower(val);
                if (!low.empty() && low.front() == '.') {
                    low.erase(low.begin());
                }
                if (!low.empty()) {
                    if (negated) {
                        out.excludedExts.push_back(std::move(low));
                    } else {
                        out.extFilter = std::move(low);
                    }
                    consumed = true;
                }
            } else if (key == "lossless") {
                if (auto b = parseBool(val)) {
                    out.losslessFilter = negated ? !*b : *b;
                    consumed = true;
                }
            } else if (key == "loved" || key == "fav" || key == "favorite") {
                if (auto b = parseBool(val)) {
                    out.lovedFilter = negated ? !*b : *b;
                    consumed = true;
                }
            } else if (key == "dup" || key == "duplicate" || key == "duplicates") {
                if (auto b = parseBool(val)) {
                    out.duplicateFilter = negated ? !*b : *b;
                    consumed = true;
                }
            } else if (key == "has" || key == "is" || key == "no" || key == "missing") {
                bool want = (key == "has" || key == "is");
                if (negated) {
                    want = !want;
                }
                const std::string low = asciiLower(val);
                if (low == "video" || low == "mv") {
                    out.videoFilter = want;
                    consumed = true;
                } else if (low == "sb" || low == "storyboard") {
                    out.storyboardFilter = want;
                    consumed = true;
                } else if (low == "lossless") {
                    out.losslessFilter = want;
                    consumed = true;
                } else if (low == "loved" || low == "fav") {
                    out.lovedFilter = want;
                    consumed = true;
                } else if (low == "dup" || low == "duplicate" || low == "duplicates") {
                    out.duplicateFilter = want;
                    consumed = true;
                } else if (low == "art" || low == "artwork" || low == "cover") {
                    out.artworkFilter = want;
                    consumed = true;
                } else if (low == "bpm") {
                    out.hasBpmFilter = want;
                    consumed = true;
                } else if (low == "rates" || low == "ratepack" || low == "speeds") {
                    out.ratesFilter = want;
                    consumed = true;
                } else if (low == "cue" || low == "cuesheet") {
                    out.cueFilter = want;
                    consumed = true;
                } else if (low == "unheard" || low == "unplayed") {
                    out.playCountRange = want ? NumericRange{0.0, 0.0} : NumericRange{1.0, std::nullopt};
                    consumed = true;
                } else if (low == "plays" || low == "played") {
                    out.playCountRange = want ? NumericRange{1.0, std::nullopt} : NumericRange{0.0, 0.0};
                    consumed = true;
                }
            }
        }

        if (!consumed) {
            if (negated) {
                pushNormalizedTerms(out.excludedTextTerms, token);
            } else {
                pushNormalizedTerms(out.textTerms, rawToken);
            }
        }
    }
    return out;
}

bool SmartQuery::matches(const SmartQueryTrackView& track) const noexcept {
    auto hasTag = [&](std::string_view tag) {
        std::size_t p = 0;
        while (p < track.tagsLower.size()) {
            while (p < track.tagsLower.size() && track.tagsLower[p] == ' ') {
                ++p;
            }
            const std::size_t q = track.tagsLower.find(' ', p);
            const std::string_view word =
                track.tagsLower.substr(p, q == std::string_view::npos ? std::string_view::npos : q - p);
            if (word == tag) {
                return true;
            }
            if (q == std::string_view::npos) {
                break;
            }
            p = q + 1;
        }
        return false;
    };

    if (bpmRange) {
        if (track.bpm <= 0.0 || !bpmRange->matches(track.bpm)) {
            return false;
        }
    }
    if (srRange) {
        if (track.starRating <= 0.0 || !srRange->matches(track.starRating)) {
            return false;
        }
    }
    if (excludedSrRange) {
        if (track.starRating > 0.0 && excludedSrRange->matches(track.starRating)) {
            return false;
        }
    }
    if (!modeFilter.empty() && track.modeLower != modeFilter) {
        return false;
    }
    for (const std::string& m : excludedModes) {
        if (track.modeLower == m) {
            return false;
        }
    }
    if (durationRange) {
        if (track.duration <= 0.0 || !durationRange->matches(track.duration)) {
            return false;
        }
    }
    if (addedAgeRange) {
        if (track.addedAgeSeconds < 0.0 || !addedAgeRange->matches(track.addedAgeSeconds)) {
            return false;
        }
    }
    if (excludedAddedAgeRange) {
        if (track.addedAgeSeconds >= 0.0 && excludedAddedAgeRange->matches(track.addedAgeSeconds)) {
            return false;
        }
    }
    if (sizeRange) {
        if (track.fileSize <= 0 || !sizeRange->matches(static_cast<double>(track.fileSize))) {
            return false;
        }
    }
    if (ratingRange) {
        if (!ratingRange->matches(static_cast<double>(track.rating))) {
            return false;
        }
    }
    if (playCountRange) {
        if (!playCountRange->matches(static_cast<double>(track.playCount))) {
            return false;
        }
    }
    auto sourceMatches = [](std::string_view trackSrc, std::string_view wanted) {
        if (wanted == "osu") {
            return trackSrc == "osu" || trackSrc == "lazer";
        }
        return trackSrc == wanted;
    };
    if (!sourceFilter.empty() && !sourceMatches(track.sourceLower, sourceFilter)) {
        return false;
    }
    for (const std::string& src : excludedSources) {
        if (sourceMatches(track.sourceLower, src)) {
            return false;
        }
    }
    if (!extFilter.empty() && track.extLower != extFilter) {
        return false;
    }
    for (const std::string& ext : excludedExts) {
        if (track.extLower == ext) {
            return false;
        }
    }
    if (losslessFilter && track.lossless != *losslessFilter) {
        return false;
    }
    if (lovedFilter && track.loved != *lovedFilter) {
        return false;
    }
    if (videoFilter && track.hasVideo != *videoFilter) {
        return false;
    }
    if (storyboardFilter && track.hasStoryboard != *storyboardFilter) {
        return false;
    }
    if (duplicateFilter && track.isDuplicate != *duplicateFilter) {
        return false;
    }
    if (artworkFilter && track.hasArtwork != *artworkFilter) {
        return false;
    }
    if (hasBpmFilter && (track.bpm > 0.0) != *hasBpmFilter) {
        return false;
    }
    if (ratesFilter && track.hasRates != *ratesFilter) {
        return false;
    }
    if (cueFilter && track.isCue != *cueFilter) {
        return false;
    }
    for (const std::string& m : mapperTerms) {
        if (track.mapperLower.find(m) == std::string_view::npos) {
            return false;
        }
    }
    for (const std::string& m : excludedMapperTerms) {
        if (track.mapperLower.find(m) != std::string_view::npos) {
            return false;
        }
    }
    for (const std::string& t : titleTerms) {
        if (track.titleLower.find(t) == std::string_view::npos) {
            return false;
        }
    }
    for (const std::string& t : excludedTitleTerms) {
        if (track.titleLower.find(t) != std::string_view::npos) {
            return false;
        }
    }
    for (const std::string& a : artistTerms) {
        if (track.artistLower.find(a) == std::string_view::npos) {
            return false;
        }
    }
    for (const std::string& a : excludedArtistTerms) {
        if (track.artistLower.find(a) != std::string_view::npos) {
            return false;
        }
    }
    for (const std::string& al : albumTerms) {
        if (track.albumLower.find(al) == std::string_view::npos) {
            return false;
        }
    }
    for (const std::string& al : excludedAlbumTerms) {
        if (track.albumLower.find(al) != std::string_view::npos) {
            return false;
        }
    }
    for (const std::string& p : pathTerms) {
        if (track.pathLower.find(p) == std::string_view::npos) {
            return false;
        }
    }
    for (const std::string& p : excludedPathTerms) {
        if (track.pathLower.find(p) != std::string_view::npos) {
            return false;
        }
    }
    for (const std::string& tag : tagTerms) {
        if (!hasTag(tag)) {
            return false;
        }
    }
    for (const std::string& tag : excludedTagTerms) {
        if (hasTag(tag)) {
            return false;
        }
    }
    for (const std::string& term : textTerms) {
        if (track.searchKey.find(term) == std::string_view::npos) {
            return false;
        }
    }
    for (const std::string& term : excludedTextTerms) {
        if (track.searchKey.find(term) != std::string_view::npos) {
            return false;
        }
    }
    return true;
}

} // namespace opus::library
