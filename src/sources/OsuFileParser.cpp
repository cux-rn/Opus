// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/sources/OsuFileParser.h"

#include "opus/sources/OsuCollectionParser.h"
#include "opus/sources/OsuLazerScanner.h"
#include "opus/sources/Text.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <limits>
#include <map>
#include <vector>

namespace opus::sources {

namespace {

constexpr std::uintmax_t kMaxOsuFileBytes = 64ull * 1024 * 1024; // heavy storyboards live in .osu too

enum class Section {
    None,
    General,
    Metadata,
    Events,
    TimingPoints,
    HitObjects,
    Other,
};

Section sectionFor(std::string_view name) {
    if (name == "General") {
        return Section::General;
    }
    if (name == "Metadata") {
        return Section::Metadata;
    }
    if (name == "Events") {
        return Section::Events;
    }
    if (name == "TimingPoints") {
        return Section::TimingPoints;
    }
    if (name == "HitObjects") {
        return Section::HitObjects;
    }
    return Section::Other;
}

struct TimingPoint {
    double timeMs = 0.0;
    double beatLengthMs = 0.0;
};

/// Splits "a,b,c" without allocating, respecting double-quoted fields so commas inside
/// filenames (e.g. `"sb/card,1.png"`) stay intact; at most `maxFields` fields, the last keeps the rest.
std::vector<std::string_view> splitCsv(std::string_view line, std::size_t maxFields) {
    std::vector<std::string_view> fields;
    std::size_t start = 0;
    bool inQuotes = false;
    for (std::size_t i = 0; i < line.size() && fields.size() + 1 < maxFields; ++i) {
        const char ch = line[i];
        if (ch == '"') {
            inQuotes = !inQuotes;
        } else if (ch == ',' && !inQuotes) {
            fields.push_back(line.substr(start, i - start));
            start = i + 1;
        }
    }
    fields.push_back(line.substr(start));
    return fields;
}

std::string unquote(std::string_view s) {
    s = text::trim(s);
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') {
        s = s.substr(1, s.size() - 2);
    }
    return std::string(s);
}

bool splitKeyValue(std::string_view line, std::string_view& key, std::string_view& value) {
    const std::size_t colon = line.find(':');
    if (colon == std::string_view::npos) {
        return false;
    }
    key = text::trim(line.substr(0, colon));
    value = text::trim(line.substr(colon + 1));
    return true;
}

void applyGeneral(Chart& chart, std::string_view key, std::string_view value) {
    if (key == "AudioFilename") {
        chart.audioFile = std::string(value);
    } else if (key == "PreviewTime") {
        chart.previewTimeMs = static_cast<std::int32_t>(text::parseInt(value).value_or(-1));
    } else if (key == "Mode") {
        chart.mode = static_cast<int>(text::parseInt(value).value_or(0));
    } else if (key == "WidescreenStoryboard") {
        chart.widescreenStoryboard = text::parseInt(value).value_or(0) != 0;
    }
}

void applyMetadata(Chart& chart, std::string_view key, std::string_view value) {
    if (key == "Title") {
        chart.title = std::string(value);
    } else if (key == "TitleUnicode") {
        chart.titleUnicode = std::string(value);
    } else if (key == "Artist") {
        chart.artist = std::string(value);
    } else if (key == "ArtistUnicode") {
        chart.artistUnicode = std::string(value);
    } else if (key == "Creator") {
        chart.creator = std::string(value);
    } else if (key == "Version") {
        chart.version = std::string(value);
    } else if (key == "Source") {
        chart.source = std::string(value);
    } else if (key == "Tags") {
        chart.tags = std::string(value);
    } else if (key == "BeatmapID") {
        chart.beatmapId = text::parseInt(value).value_or(0);
    } else if (key == "BeatmapSetID") {
        chart.beatmapSetId = text::parseInt(value).value_or(0);
    }
}

void applyEvent(Chart& chart, std::string_view line) {
    // Storyboard commands are indented with a space or underscore; only their presence matters.
    if (line.empty() || line.front() == ' ' || line.front() == '_') {
        return;
    }
    // Sprite has 6 fields (`Sprite,Layer,Origin,"file",x,y`); split at least 6 so `fields[3]`
    // holds only the filename and never trails `,x,y`.
    const auto fields = splitCsv(line, 6);
    const std::string_view type = text::trim(fields[0]);
    if ((type == "0" || type == "Background") && fields.size() >= 3) {
        if (chart.background.empty()) {
            chart.background = unquote(fields[2]);
        }
    } else if ((type == "1" || type == "Video") && fields.size() >= 3) {
        chart.video = unquote(fields[2]);
        chart.videoOffsetMs = static_cast<std::int32_t>(text::parseInt(fields[1]).value_or(0));
    } else if ((type == "Sprite" || type == "Animation" || type == "4" || type == "6") &&
               fields.size() >= 4 && !unquote(fields[3]).empty()) {
        // Only visual Sprite (4) and Animation (6) elements represent a visual storyboard.
        // `Sample` (5) lines are audio hitsounds (e.g. snare.wav) and must not flag visual storyboards!
        chart.hasStoryboardEvents = true;
    }
}

void applyTimingPoint(std::vector<TimingPoint>& points, std::string_view line) {
    const auto fields = splitCsv(line, 8);
    if (fields.size() < 2) {
        return;
    }
    const auto time = text::parseDouble(fields[0]);
    const auto beatLength = text::parseDouble(fields[1]);
    // Before v6 every point was uninherited; afterwards field 7 says so explicitly.
    const bool uninherited = fields.size() < 7 || text::trim(fields[6]) == "1";
    if (time && beatLength && uninherited && *beatLength > 0.0) {
        points.push_back({*time, *beatLength});
    }
}

/// Time of the last hit object: the third field of the last non-empty line.
double lastObjectTime(std::string_view hitObjects) {
    hitObjects = text::trim(hitObjects);
    const std::size_t lineStart = hitObjects.find_last_of('\n');
    const std::string_view last =
        lineStart == std::string_view::npos ? hitObjects : hitObjects.substr(lineStart + 1);
    const auto fields = splitCsv(text::trim(last), 4);
    if (fields.size() < 3) {
        return -1.0;
    }
    return text::parseDouble(fields[2]).value_or(-1.0);
}

/// osu!'s "most common beat length": each uninherited point counts for as long as it lasts
/// (until the next point, the last one until the last object).
double mainBpm(const std::vector<TimingPoint>& points, double lastObjectMs) {
    if (points.empty()) {
        return 0.0;
    }
    std::map<long long, double> durationByBeat;
    for (std::size_t i = 0; i < points.size(); ++i) {
        const double start = points[i].timeMs;
        const double end = i + 1 < points.size() ? points[i + 1].timeMs : std::max(lastObjectMs, start);
        const auto key = static_cast<long long>(std::llround(points[i].beatLengthMs * 1000.0));
        durationByBeat[key] += std::max(0.0, end - start);
    }
    long long bestKey = static_cast<long long>(std::llround(points.front().beatLengthMs * 1000.0));
    double bestDuration = 0.0;
    for (const auto& [key, duration] : durationByBeat) {
        if (duration > bestDuration) {
            bestDuration = duration;
            bestKey = key;
        }
    }
    return 60000.0 / (static_cast<double>(bestKey) / 1000.0);
}

} // namespace

Result<Chart> parseOsuText(std::string_view input) {
    std::string_view rest = text::trim(text::stripUtf8Bom(input));
    if (!text::startsWith(rest, "osu file format")) {
        return makeError(ErrorCode::Corrupt, "missing 'osu file format' header");
    }

    Chart chart;
    chart.format = ChartFormat::Osu;
    std::vector<TimingPoint> timing;
    double lastObjectMs = -1.0;
    Section section = Section::None;

    while (!rest.empty()) {
        const std::size_t newline = rest.find('\n');
        std::string_view raw = rest.substr(0, newline);
        rest = newline == std::string_view::npos ? std::string_view{} : rest.substr(newline + 1);
        if (!raw.empty() && raw.back() == '\r') {
            raw.remove_suffix(1);
        }

        const std::string_view line = section == Section::Events ? raw : text::trim(raw);
        const std::string_view trimmed = text::trim(line);
        if (trimmed.empty() || text::startsWith(trimmed, "//")) {
            continue;
        }
        if (trimmed.front() == '[' && trimmed.back() == ']') {
            section = sectionFor(trimmed.substr(1, trimmed.size() - 2));
            if (section == Section::HitObjects) {
                lastObjectMs = lastObjectTime(rest);
                break;
            }
            continue;
        }

        std::string_view key;
        std::string_view value;
        switch (section) {
        case Section::General:
            if (splitKeyValue(trimmed, key, value)) {
                applyGeneral(chart, key, value);
            }
            break;
        case Section::Metadata:
            if (splitKeyValue(trimmed, key, value)) {
                applyMetadata(chart, key, value);
            }
            break;
        case Section::Events:
            applyEvent(chart, line);
            break;
        case Section::TimingPoints:
            applyTimingPoint(timing, trimmed);
            break;
        default:
            break;
        }
    }

    chart.mainBpm = mainBpm(timing, lastObjectMs);
    if (lastObjectMs > 0.0) {
        chart.durationSeconds = lastObjectMs / 1000.0;
    }
    return chart;
}

Result<Chart> parseOsuFile(const std::filesystem::path& path) {
    auto data = text::readFile(path, kMaxOsuFileBytes);
    if (!data) {
        return tl::unexpected(data.error());
    }
    auto chart = parseOsuText(*data);
    if (chart) {
        chart->file = path;
        chart->md5 = md5Hex(*data);
    }
    return chart;
}

OsbInspection inspectOsbText(std::string_view input) {
    OsbInspection out;
    std::string_view rest = text::stripUtf8Bom(input);
    bool inEvents = false;
    while (!rest.empty()) {
        const std::size_t nl = rest.find('\n');
        std::string_view raw = rest.substr(0, nl);
        rest = (nl == std::string_view::npos) ? std::string_view{} : rest.substr(nl + 1);
        if (!raw.empty() && raw.back() == '\r') {
            raw.remove_suffix(1);
        }
        const std::string_view trimmed = text::trim(raw);
        if (trimmed.empty() || text::startsWith(trimmed, "//")) {
            continue;
        }
        if (trimmed.front() == '[' && trimmed.back() == ']') {
            inEvents = (text::trim(trimmed.substr(1, trimmed.size() - 2)) == "Events");
            continue;
        }
        if (!inEvents || raw.front() == ' ' || raw.front() == '_') {
            continue;
        }
        const auto fields = splitCsv(raw, 6);
        const std::string_view type = text::trim(fields[0]);
        if (out.video.empty() && (type == "1" || type == "Video") && fields.size() >= 3) {
            const std::string file = unquote(fields[2]);
            if (!file.empty()) {
                out.video = file;
                out.videoOffsetMs = static_cast<std::int32_t>(text::parseInt(fields[1]).value_or(0));
            }
        } else if (!out.hasVisualSprites &&
                   (type == "Sprite" || type == "Animation" || type == "4" || type == "6") &&
                   fields.size() >= 4 && !unquote(fields[3]).empty()) {
            out.hasVisualSprites = true;
        }
        if (out.hasVisualSprites && !out.video.empty()) {
            break;
        }
    }
    return out;
}

OsbInspection inspectOsbFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return {};
    }
    // Stream line-by-line (up to 4 MiB scanned) so huge [Variables] sections never hide sprites
    // while avoiding loading multi-megabyte `.osb` files into memory during library scans.
    OsbInspection out;
    bool inEvents = false;
    bool firstLine = true;
    std::size_t bytesRead = 0;
    constexpr std::size_t kMaxInspectBytes = 4u * 1024u * 1024u;
    std::string lineBuf;
    while (bytesRead < kMaxInspectBytes && std::getline(in, lineBuf)) {
        bytesRead += lineBuf.size() + 1;
        std::string_view raw = lineBuf;
        if (firstLine) {
            raw = text::stripUtf8Bom(raw);
            firstLine = false;
        }
        if (!raw.empty() && raw.back() == '\r') {
            raw.remove_suffix(1);
        }
        const std::string_view trimmed = text::trim(raw);
        if (trimmed.empty() || text::startsWith(trimmed, "//")) {
            continue;
        }
        if (trimmed.front() == '[' && trimmed.back() == ']') {
            inEvents = (text::trim(trimmed.substr(1, trimmed.size() - 2)) == "Events");
            continue;
        }
        if (!inEvents || raw.front() == ' ' || raw.front() == '_') {
            continue;
        }
        const auto fields = splitCsv(raw, 6);
        const std::string_view type = text::trim(fields[0]);
        if (out.video.empty() && (type == "1" || type == "Video") && fields.size() >= 3) {
            const std::string file = unquote(fields[2]);
            if (!file.empty()) {
                out.video = file;
                out.videoOffsetMs = static_cast<std::int32_t>(text::parseInt(fields[1]).value_or(0));
            }
        } else if (!out.hasVisualSprites &&
                   (type == "Sprite" || type == "Animation" || type == "4" || type == "6") &&
                   fields.size() >= 4 && !unquote(fields[3]).empty()) {
            out.hasVisualSprites = true;
        }
        if (out.hasVisualSprites && !out.video.empty()) {
            break;
        }
    }
    return out;
}

std::optional<std::pair<std::string, std::int32_t>> extractOsbVideoEvent(const std::filesystem::path& path) {
    const OsbInspection info = inspectOsbFile(path);
    if (info.video.empty()) {
        return std::nullopt;
    }
    return std::pair<std::string, std::int32_t>{info.video, info.videoOffsetMs};
}

bool storyboardHasPlayableAsset(const std::filesystem::path& chartFile, const std::filesystem::path& folder,
                                const std::unordered_map<std::string, std::filesystem::path>& fileOverrides) {
    auto normalizeRel = [](std::string_view rel) {
        std::string out;
        out.reserve(rel.size());
        for (char c : rel) {
            if (c == '\\') {
                c = '/';
            }
            if (c >= 'A' && c <= 'Z') {
                c = static_cast<char>(c - 'A' + 'a');
            }
            out.push_back(c);
        }
        while (!out.empty() && out.front() == '/') {
            out.erase(out.begin());
        }
        return out;
    };

    auto existsAsset = [&](const std::string& rawRel, bool isAnim) -> bool {
        if (rawRel.empty()) {
            return false;
        }
        auto checkOne = [&](const std::string& rel) -> bool {
            if (!fileOverrides.empty()) {
                const auto it = fileOverrides.find(normalizeRel(rel));
                if (it != fileOverrides.end()) {
                    std::error_code ec;
                    return std::filesystem::is_regular_file(it->second, ec);
                }
                return false;
            }
            if (folder.empty()) {
                return false;
            }
            std::string clean = rel;
            for (char& c : clean) {
                if (c == '\\') {
                    c = '/';
                }
            }
            std::error_code ec;
            const std::filesystem::path full = folder / text::fromUtf8(clean);
            return std::filesystem::is_regular_file(full, ec);
        };
        if (checkOne(rawRel)) {
            return true;
        }
        // osu! allows omitting the image extension in Sprite/Animation paths (e.g. "sb/dot" -> "sb/dot.png").
        static constexpr std::array<const char*, 4> kImageExts{".png", ".jpg", ".jpeg", ".bmp"};
        for (const char* ext : kImageExts) {
            if (checkOne(rawRel + ext)) {
                return true;
            }
        }
        if (isAnim) {
            const std::size_t dot = rawRel.find_last_of('.');
            if (dot != std::string::npos) {
                const std::string frame0 = rawRel.substr(0, dot) + "0" + rawRel.substr(dot);
                if (checkOne(frame0)) {
                    return true;
                }
            } else {
                for (const char* ext : kImageExts) {
                    if (checkOne(rawRel + "0" + ext)) {
                        return true;
                    }
                }
            }
        }
        return false;
    };

    std::vector<std::filesystem::path> sourcesToCheck;
    if (!chartFile.empty()) {
        sourcesToCheck.push_back(chartFile);
    }
    if (!fileOverrides.empty()) {
        for (const auto& [k, p] : fileOverrides) {
            if (k.size() >= 4 && k.compare(k.size() - 4, 4, ".osb") == 0) {
                sourcesToCheck.push_back(p);
            }
        }
    } else if (!folder.empty()) {
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(folder, ec)) {
            if (ec) {
                break;
            }
            if (entry.is_regular_file(ec) &&
                text::toLowerAscii(text::toUtf8(entry.path().extension())) == ".osb") {
                sourcesToCheck.push_back(entry.path());
            }
        }
    }

    std::vector<std::pair<std::string, std::string>> vars;
    for (const auto& srcPath : sourcesToCheck) {
        std::ifstream in(srcPath, std::ios::binary);
        if (!in) {
            continue;
        }
        bool inVars = false;
        bool inEvents = false;
        bool firstLine = true;
        std::size_t bytesRead = 0;
        constexpr std::size_t kMaxBytes = 4u * 1024u * 1024u;
        std::string lineBuf;
        while (bytesRead < kMaxBytes && std::getline(in, lineBuf)) {
            bytesRead += lineBuf.size() + 1;
            std::string_view raw = lineBuf;
            if (firstLine) {
                raw = text::stripUtf8Bom(raw);
                firstLine = false;
            }
            if (!raw.empty() && raw.back() == '\r') {
                raw.remove_suffix(1);
            }
            const std::string_view trimmed = text::trim(raw);
            if (trimmed.empty() || text::startsWith(trimmed, "//")) {
                continue;
            }
            if (trimmed.front() == '[' && trimmed.back() == ']') {
                const std::string_view sec = text::trim(trimmed.substr(1, trimmed.size() - 2));
                inVars = (sec == "Variables");
                inEvents = (sec == "Events");
                continue;
            }
            if (inVars) {
                const std::size_t eq = trimmed.find('=');
                if (eq != std::string_view::npos) {
                    const std::string_view k = text::trim(trimmed.substr(0, eq));
                    const std::string_view v = text::trim(trimmed.substr(eq + 1));
                    if (!k.empty()) {
                        vars.emplace_back(std::string(k), std::string(v));
                    }
                }
                continue;
            }
            if (!inEvents || raw.front() == ' ' || raw.front() == '_') {
                continue;
            }
            const auto fields = splitCsv(raw, 6);
            const std::string_view type = text::trim(fields[0]);
            const bool isSprite = (type == "Sprite" || type == "4");
            const bool isAnim = (type == "Animation" || type == "6");
            if ((isSprite || isAnim) && fields.size() >= 4) {
                std::string file = unquote(fields[3]);
                for (const auto& [vk, vv] : vars) {
                    std::size_t pos = 0;
                    while ((pos = file.find(vk, pos)) != std::string::npos) {
                        file.replace(pos, vk.size(), vv);
                        pos += vv.size();
                    }
                }
                if (existsAsset(file, isAnim)) {
                    return true;
                }
            }
        }
    }
    return false;
}

std::vector<KiaiInterval> parseOsuKiaiText(std::string_view input) {
    std::string_view rest = text::trim(text::stripUtf8Bom(input));
    if (!text::startsWith(rest, "osu file format")) {
        return {};
    }

    struct RawPoint {
        double timeSec = 0.0;
        bool kiai = false;
    };
    std::vector<RawPoint> points;
    Section section = Section::None;

    while (!rest.empty()) {
        const std::size_t newline = rest.find('\n');
        std::string_view raw = rest.substr(0, newline);
        rest = newline == std::string_view::npos ? std::string_view{} : rest.substr(newline + 1);
        if (!raw.empty() && raw.back() == '\r') {
            raw.remove_suffix(1);
        }
        const std::string_view trimmed = text::trim(raw);
        if (trimmed.empty() || text::startsWith(trimmed, "//")) {
            continue;
        }
        if (trimmed.front() == '[' && trimmed.back() == ']') {
            section = sectionFor(trimmed.substr(1, trimmed.size() - 2));
            if (section == Section::HitObjects) {
                break;
            }
            continue;
        }
        if (section != Section::TimingPoints) {
            continue;
        }
        const auto fields = splitCsv(trimmed, 8);
        if (fields.size() < 2) {
            continue;
        }
        const auto timeMs = text::parseDouble(fields[0]);
        if (!timeMs) {
            continue;
        }
        const std::int64_t effects = fields.size() >= 8 ? text::parseInt(fields[7]).value_or(0) : 0;
        points.push_back(RawPoint{*timeMs * 0.001, (effects & 1) != 0});
    }

    if (points.empty()) {
        return {};
    }

    std::stable_sort(points.begin(), points.end(),
                     [](const RawPoint& a, const RawPoint& b) { return a.timeSec < b.timeSec; });

    std::vector<KiaiInterval> intervals;
    bool inKiai = false;
    double currentStart = 0.0;
    for (const RawPoint& pt : points) {
        if (pt.kiai && !inKiai) {
            currentStart = std::max(0.0, pt.timeSec);
            inKiai = true;
        } else if (!pt.kiai && inKiai) {
            const double endSec = std::max(currentStart, pt.timeSec);
            if (endSec > currentStart + 0.05) {
                if (!intervals.empty() && currentStart <= intervals.back().endSec + 0.05) {
                    intervals.back().endSec = std::max(intervals.back().endSec, endSec);
                } else {
                    intervals.push_back(KiaiInterval{currentStart, endSec});
                }
            }
            inKiai = false;
        }
    }
    if (inKiai) {
        constexpr double kOpenEnd = 1e9;
        if (!intervals.empty() && currentStart <= intervals.back().endSec + 0.05) {
            intervals.back().endSec = kOpenEnd;
        } else {
            intervals.push_back(KiaiInterval{currentStart, kOpenEnd});
        }
    }
    return intervals;
}

std::vector<BeatTimingPoint> parseOsuTimingPointsText(std::string_view input) {
    std::string_view rest = text::trim(text::stripUtf8Bom(input));
    if (!text::startsWith(rest, "osu file format")) {
        return {};
    }

    std::vector<BeatTimingPoint> points;
    Section section = Section::None;

    while (!rest.empty()) {
        const std::size_t newline = rest.find('\n');
        std::string_view raw = rest.substr(0, newline);
        rest = newline == std::string_view::npos ? std::string_view{} : rest.substr(newline + 1);
        if (!raw.empty() && raw.back() == '\r') {
            raw.remove_suffix(1);
        }
        const std::string_view trimmed = text::trim(raw);
        if (trimmed.empty() || text::startsWith(trimmed, "//")) {
            continue;
        }
        if (trimmed.front() == '[' && trimmed.back() == ']') {
            section = sectionFor(trimmed.substr(1, trimmed.size() - 2));
            if (section == Section::HitObjects) {
                break;
            }
            continue;
        }
        if (section != Section::TimingPoints) {
            continue;
        }
        const auto fields = splitCsv(trimmed, 8);
        if (fields.size() < 2) {
            continue;
        }
        const auto timeMs = text::parseDouble(fields[0]);
        const auto beatLengthMs = text::parseDouble(fields[1]);
        const bool uninherited = fields.size() < 7 || text::parseInt(fields[6]).value_or(1) != 0;
        if (!timeMs || !beatLengthMs || !uninherited || !std::isfinite(*timeMs) ||
            !std::isfinite(*beatLengthMs) || *beatLengthMs <= 0.0 || *beatLengthMs > 10000.0) {
            continue;
        }
        const int meter = fields.size() >= 3
                              ? std::clamp(static_cast<int>(text::parseInt(fields[2]).value_or(4)), 1, 16)
                              : 4;
        points.push_back(BeatTimingPoint{*timeMs, *beatLengthMs, meter});
    }

    if (points.empty()) {
        return {};
    }

    std::stable_sort(points.begin(), points.end(),
                     [](const BeatTimingPoint& a, const BeatTimingPoint& b) { return a.timeMs < b.timeMs; });
    // Collapse identical-timestamp red lines, keeping the latest declaration at that timestamp.
    std::vector<BeatTimingPoint> deduped;
    deduped.reserve(points.size());
    for (const BeatTimingPoint& pt : points) {
        if (!deduped.empty() && std::abs(deduped.back().timeMs - pt.timeMs) < 0.01) {
            deduped.back() = pt;
        } else {
            deduped.push_back(pt);
        }
    }
    return deduped;
}

OsuBeatmapTimingData findOsuTimingAndKiaiForAudio(const std::filesystem::path& audioPath) {
    OsuBeatmapTimingData out;
    if (audioPath.empty()) {
        return out;
    }

    auto lowerAscii = [](std::string s) {
        for (char& ch : s) {
            if (ch >= 'A' && ch <= 'Z') {
                ch = static_cast<char>(ch - 'A' + 'a');
            }
        }
        return s;
    };

    // 1. Check osu! lazer content-addressed layout: `<lazerRoot>/files/<h[0]>/<h[0..1]>/<sha256>`.
    {
        const auto p1 = audioPath.parent_path();
        const auto p2 = p1.parent_path();
        const auto filesDir = p2.parent_path();
        const auto lazerRoot = filesDir.parent_path();
        if (!lazerRoot.empty() && lowerAscii(text::toUtf8(filesDir.filename())) == "files" &&
            isOsuLazerRoot(lazerRoot)) {
            const std::string targetHash = lowerAscii(text::toUtf8(audioPath.filename()));
            const std::filesystem::path realmPath = lazerRoot / "client.realm";
            std::error_code ec;
            constexpr std::uintmax_t kMaxRealmBytes = 512ull * 1024 * 1024;
            const std::uintmax_t size = std::filesystem::file_size(realmPath, ec);
            if (!ec && size > 0 && size <= kMaxRealmBytes && targetHash.size() >= 4) {
                std::ifstream in(realmPath, std::ios::binary);
                std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
                if (in && in.read(reinterpret_cast<char*>(bytes.data()),
                                  static_cast<std::streamsize>(bytes.size()))) {
                    if (const auto parsed = parseOsuLazerRealmBytes(bytes)) {
                        for (const auto& set : *parsed) {
                            std::string audioRelLower;
                            for (const auto& [rel, hash] : set.files) {
                                if (lowerAscii(hash) == targetHash) {
                                    audioRelLower = lowerAscii(rel);
                                    break;
                                }
                            }
                            if (audioRelLower.empty()) {
                                continue;
                            }
                            const std::size_t slash = audioRelLower.find_last_of("/\\");
                            const std::string audioBaseLower =
                                slash == std::string::npos ? audioRelLower : audioRelLower.substr(slash + 1);
                            for (const auto& [rel, hash] : set.files) {
                                const std::string relLow = lowerAscii(rel);
                                if (!relLow.ends_with(".osu") || hash.size() < 2) {
                                    continue;
                                }
                                const std::string hLow = lowerAscii(hash);
                                const std::filesystem::path osuPath =
                                    lazerRoot / "files" / hLow.substr(0, 1) / hLow.substr(0, 2) / hLow;
                                auto data = text::readFile(osuPath, kMaxOsuFileBytes);
                                if (!data) {
                                    continue;
                                }
                                auto parsedChart = parseOsuText(*data);
                                if (!parsedChart) {
                                    continue;
                                }
                                const std::filesystem::path afPath(std::u8string(
                                    reinterpret_cast<const char8_t*>(parsedChart->audioFile.data()),
                                    parsedChart->audioFile.size()));
                                const std::string afName = lowerAscii(text::toUtf8(afPath.filename()));
                                if (!audioBaseLower.empty() && !afName.empty() && afName != audioBaseLower) {
                                    continue;
                                }
                                auto kiai = parseOsuKiaiText(*data);
                                if (kiai.size() > out.kiai.size()) {
                                    out.kiai = std::move(kiai);
                                }
                                auto tp = parseOsuTimingPointsText(*data);
                                if (tp.size() > out.timingPoints.size()) {
                                    out.timingPoints = std::move(tp);
                                }
                            }
                            return out;
                        }
                    }
                }
            }
        }
    }

    // 2. osu! stable folder: sibling .osu files next to the audio file.
    std::error_code ec;
    const std::filesystem::path dir = audioPath.parent_path();
    if (dir.empty() || !std::filesystem::is_directory(dir, ec)) {
        return out;
    }
    const std::string targetFile = lowerAscii(text::toUtf8(audioPath.filename()));
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (ec || !entry.is_regular_file(ec)) {
            continue;
        }
        if (lowerAscii(text::toUtf8(entry.path().extension())) != ".osu") {
            continue;
        }
        auto data = text::readFile(entry.path(), kMaxOsuFileBytes);
        if (!data) {
            continue;
        }
        auto parsed = parseOsuText(*data);
        if (!parsed) {
            continue;
        }
        const std::filesystem::path afPath(std::u8string(
            reinterpret_cast<const char8_t*>(parsed->audioFile.data()), parsed->audioFile.size()));
        const std::string afName = lowerAscii(text::toUtf8(afPath.filename()));
        if (!targetFile.empty() && !afName.empty() && afName != targetFile) {
            continue;
        }
        auto kiai = parseOsuKiaiText(*data);
        if (kiai.size() > out.kiai.size()) {
            out.kiai = std::move(kiai);
        }
        auto tp = parseOsuTimingPointsText(*data);
        if (tp.size() > out.timingPoints.size()) {
            out.timingPoints = std::move(tp);
        }
    }
    return out;
}

std::vector<KiaiInterval> findOsuKiaiForAudio(const std::filesystem::path& audioPath) {
    return findOsuTimingAndKiaiForAudio(audioPath).kiai;
}

bool isKiaiAt(const std::vector<KiaiInterval>& intervals, double positionSec) noexcept {
    if (intervals.empty() || positionSec < 0.0) {
        return false;
    }
    auto it = std::upper_bound(intervals.begin(), intervals.end(), positionSec,
                               [](double pos, const KiaiInterval& iv) { return pos < iv.startSec; });
    if (it == intervals.begin()) {
        return false;
    }
    --it;
    return positionSec >= it->startSec && positionSec < it->endSec;
}

} // namespace opus::sources
