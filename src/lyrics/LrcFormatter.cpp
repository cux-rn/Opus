// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/lyrics/LrcFormatter.h"

#include <algorithm>
#include <charconv>
#include <cstdio>

namespace opus::lyrics {

namespace {

bool parseLeadingTimestamp(std::string_view line, std::int64_t& outMs, std::string_view& remainder) {
    if (line.size() < 7 || line.front() != '[') {
        return false;
    }
    const std::size_t close = line.find(']');
    if (close == std::string_view::npos || close < 5) {
        return false;
    }
    const std::string_view inside = line.substr(1, close - 1);
    const std::size_t colon = inside.find(':');
    if (colon == std::string_view::npos || colon == 0 || colon + 1 >= inside.size()) {
        return false;
    }
    int mins = 0;
    const auto [mPtr, mEc] = std::from_chars(inside.data(), inside.data() + colon, mins);
    if (mEc != std::errc{} || mPtr != inside.data() + colon || mins < 0) {
        return false;
    }
    const std::string_view secPart = inside.substr(colon + 1);
    const std::size_t dot = secPart.find('.');
    int secs = 0;
    int fracMs = 0;
    if (dot == std::string_view::npos) {
        const auto [sPtr, sEc] = std::from_chars(secPart.data(), secPart.data() + secPart.size(), secs);
        if (sEc != std::errc{} || sPtr != secPart.data() + secPart.size() || secs < 0) {
            return false;
        }
    } else {
        const auto [sPtr, sEc] = std::from_chars(secPart.data(), secPart.data() + dot, secs);
        if (sEc != std::errc{} || sPtr != secPart.data() + dot || secs < 0) {
            return false;
        }
        const std::string_view frac = secPart.substr(dot + 1);
        if (!frac.empty()) {
            int rawFrac = 0;
            const auto [fPtr, fEc] = std::from_chars(frac.data(), frac.data() + frac.size(), rawFrac);
            if (fEc != std::errc{} || fPtr != frac.data() + frac.size() || rawFrac < 0) {
                return false;
            }
            if (frac.size() == 1) {
                fracMs = rawFrac * 100;
            } else if (frac.size() == 2) {
                fracMs = rawFrac * 10;
            } else {
                int div = 1;
                for (std::size_t i = 3; i < frac.size(); ++i) {
                    div *= 10;
                }
                fracMs = rawFrac / div;
            }
        }
    }
    outMs = static_cast<std::int64_t>(mins) * 60000 + static_cast<std::int64_t>(secs) * 1000 + fracMs;
    remainder = line.substr(close + 1);
    while (!remainder.empty() && remainder.front() == ' ') {
        remainder.remove_prefix(1);
    }
    return true;
}

std::string_view trimLine(std::string_view sv) {
    while (!sv.empty() && (sv.back() == '\r' || sv.back() == '\n' || sv.back() == ' ' || sv.back() == '\t')) {
        sv.remove_suffix(1);
    }
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) {
        sv.remove_prefix(1);
    }
    return sv;
}

} // namespace

std::string formatLrcTimestamp(std::int64_t ms) {
    const std::int64_t clamped = std::max<std::int64_t>(0, ms);
    const std::int64_t totalCentis = (clamped + 5) / 10;
    const std::int64_t centis = totalCentis % 100;
    const std::int64_t totalSecs = totalCentis / 100;
    const std::int64_t secs = totalSecs % 60;
    const std::int64_t mins = totalSecs / 60;
    char buf[24] = {};
    std::snprintf(buf, sizeof(buf), "[%02lld:%02lld.%02lld]", static_cast<long long>(mins),
                  static_cast<long long>(secs), static_cast<long long>(centis));
    return buf;
}

std::string serializeLrc(const Lyrics& lyrics) {
    std::string out;
    for (const LyricLine& line : lyrics.lines) {
        if (line.isInterlude || line.text.empty()) {
            continue;
        }
        if (lyrics.synced && line.startMs >= 0) {
            const std::string ts = formatLrcTimestamp(line.startMs);
            out += ts;
            out += line.text;
            out += '\n';
            if (!line.translation.empty()) {
                out += ts;
                out += line.translation;
                out += '\n';
            }
        } else {
            out += line.text;
            out += '\n';
            if (!line.translation.empty()) {
                out += line.translation;
                out += '\n';
            }
        }
    }
    return out;
}

std::vector<DraftLyricLine> parseDraftLines(std::string_view text) {
    std::vector<DraftLyricLine> out;
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t nl = text.find('\n', pos);
        const std::string_view raw =
            text.substr(pos, nl == std::string_view::npos ? std::string_view::npos : nl - pos);
        pos = (nl == std::string_view::npos) ? text.size() : nl + 1;

        const std::string_view trimmed = trimLine(raw);
        if (trimmed.empty()) {
            continue;
        }
        std::int64_t ms = -1;
        std::string_view body = trimmed;
        if (parseLeadingTimestamp(trimmed, ms, body)) {
            if (!body.empty()) {
                out.push_back({std::string(body), ms});
            }
        } else if (trimmed.front() == '[' && trimmed.back() == ']' &&
                   trimmed.find(':') != std::string_view::npos) {
            // Skip LRC metadata header lines like [ar:...], [ti:...], [by:...]
            continue;
        } else {
            out.push_back({std::string(trimmed), -1});
        }
    }
    return out;
}

std::string formatDraftLines(const std::vector<DraftLyricLine>& lines) {
    std::string out;
    for (const DraftLyricLine& line : lines) {
        const std::string_view body = trimLine(line.text);
        if (body.empty()) {
            continue;
        }
        if (line.timeMs >= 0) {
            out += formatLrcTimestamp(line.timeMs);
        }
        out.append(body.data(), body.size());
        out += '\n';
    }
    return out;
}

} // namespace opus::lyrics
