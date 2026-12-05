// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/sources/MalodyChartParser.h"

#include "opus/sources/Text.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <vector>

namespace opus::sources {

namespace {

using nlohmann::json;

constexpr std::uintmax_t kMaxMcFileBytes = 32ull * 1024 * 1024;

// Type-checked accessors: nlohmann::json::value() throws on type mismatch, and charts in the
// wild do contain odd types, so never call it on untrusted input.
const json* member(const json& object, const char* key) {
    if (!object.is_object()) {
        return nullptr;
    }
    const auto it = object.find(key);
    return it == object.end() ? nullptr : &*it;
}

std::string stringOf(const json& object, const char* key) {
    const json* v = member(object, key);
    return v != nullptr && v->is_string() ? v->get<std::string>() : std::string();
}

double numberOf(const json& object, const char* key, double fallback) {
    const json* v = member(object, key);
    return v != nullptr && v->is_number() ? v->get<double>() : fallback;
}

std::string soundFromNotes(const json& root) {
    const json* notes = member(root, "note");
    if (notes == nullptr || !notes->is_array()) {
        return {};
    }
    for (const json& note : *notes) {
        if (numberOf(note, "type", 0.0) == 1.0) {
            std::string sound = stringOf(note, "sound");
            if (!sound.empty()) {
                return sound;
            }
        }
    }
    return {};
}

double firstBpm(const json& root) {
    const json* times = member(root, "time");
    if (times == nullptr || !times->is_array() || times->empty()) {
        return 0.0;
    }
    return numberOf((*times)[0], "bpm", 0.0);
}

double parseBeat(const json& obj, const char* key) {
    const json* arr = member(obj, key);
    if (arr == nullptr || !arr->is_array() || arr->empty() || !(*arr)[0].is_number()) {
        return -1.0;
    }
    double beat = (*arr)[0].get<double>();
    if (arr->size() >= 3 && (*arr)[1].is_number() && (*arr)[2].is_number()) {
        const double den = (*arr)[2].get<double>();
        if (den > 0.0) {
            beat += (*arr)[1].get<double>() / den;
        }
    }
    return beat;
}

double estimateDurationSeconds(const json& root, double fallbackBpm) {
    const json* notes = member(root, "note");
    if (notes == nullptr || !notes->is_array()) {
        return 0.0;
    }
    double maxBeat = 0.0;
    for (const json& note : *notes) {
        if (!note.is_object() || numberOf(note, "type", 0.0) == 1.0) {
            continue;
        }
        const double b = parseBeat(note, "beat");
        if (b > maxBeat) {
            maxBeat = b;
        }
        const double eb = parseBeat(note, "endbeat");
        if (eb > maxBeat) {
            maxBeat = eb;
        }
    }
    if (maxBeat <= 0.0) {
        return 0.0;
    }
    struct BpmPoint {
        double beat = 0.0;
        double bpm = 0.0;
    };
    std::vector<BpmPoint> points;
    if (const json* times = member(root, "time"); times != nullptr && times->is_array()) {
        for (const json& tp : *times) {
            const double b = parseBeat(tp, "beat");
            const double bpm = numberOf(tp, "bpm", 0.0);
            if (b >= 0.0 && bpm > 0.0) {
                points.push_back({b, bpm});
            }
        }
    }
    if (points.empty()) {
        return fallbackBpm > 0.0 ? (maxBeat * 60.0 / fallbackBpm) : 0.0;
    }
    std::stable_sort(points.begin(), points.end(),
                     [](const BpmPoint& a, const BpmPoint& b) { return a.beat < b.beat; });
    double seconds = 0.0;
    double curBeat = 0.0;
    double curBpm = points.front().bpm;
    for (const BpmPoint& pt : points) {
        if (pt.beat >= maxBeat) {
            break;
        }
        if (pt.beat > curBeat) {
            seconds += (pt.beat - curBeat) * 60.0 / curBpm;
            curBeat = pt.beat;
        }
        curBpm = pt.bpm;
    }
    if (maxBeat > curBeat && curBpm > 0.0) {
        seconds += (maxBeat - curBeat) * 60.0 / curBpm;
    }
    return seconds > 0.0 && seconds < 86400.0 ? seconds : 0.0;
}

} // namespace

Result<Chart> parseMalodyText(std::string_view input) {
    const std::string_view body = text::stripUtf8Bom(input);
    const json root = json::parse(body.begin(), body.end(), nullptr, /*allow_exceptions=*/false);
    if (root.is_discarded() || !root.is_object()) {
        return makeError(ErrorCode::Corrupt, "not a JSON object");
    }
    const json* meta = member(root, "meta");
    if (meta == nullptr || !meta->is_object()) {
        return makeError(ErrorCode::Corrupt, "missing meta");
    }
    static const json kEmpty = json::object();
    const json* songPtr = member(*meta, "song");
    const json& song = songPtr != nullptr && songPtr->is_object() ? *songPtr : kEmpty;

    Chart chart;
    chart.format = ChartFormat::Malody;
    chart.title = stringOf(song, "title");
    chart.titleUnicode = stringOf(song, "titleorg");
    chart.artist = stringOf(song, "artist");
    chart.artistUnicode = stringOf(song, "artistorg");
    chart.creator = stringOf(*meta, "creator");
    chart.version = stringOf(*meta, "version");
    chart.background = text::percentDecode(stringOf(*meta, "background"));
    chart.mode = static_cast<int>(numberOf(*meta, "mode", 0.0));
    chart.beatmapId = static_cast<std::int64_t>(numberOf(*meta, "id", 0.0));
    chart.beatmapSetId = static_cast<std::int64_t>(numberOf(song, "id", 0.0));
    chart.previewTimeMs = static_cast<std::int32_t>(numberOf(*meta, "preview", -1.0));

    chart.audioFile = stringOf(song, "file");
    if (chart.audioFile.empty()) {
        chart.audioFile = soundFromNotes(root);
    }
    chart.audioFile = text::percentDecode(chart.audioFile);

    chart.mainBpm = numberOf(song, "bpm", 0.0);
    if (chart.mainBpm <= 0.0) {
        chart.mainBpm = firstBpm(root);
    }
    chart.durationSeconds = estimateDurationSeconds(root, chart.mainBpm);
    return chart;
}

Result<Chart> parseMalodyFile(const std::filesystem::path& path) {
    auto data = text::readFile(path, kMaxMcFileBytes);
    if (!data) {
        return tl::unexpected(data.error());
    }
    auto chart = parseMalodyText(*data);
    if (chart) {
        chart->file = path;
    }
    return chart;
}

std::vector<BeatTimingPoint> parseMalodyTimingPointsText(std::string_view input) {
    const std::string_view body = text::stripUtf8Bom(input);
    const json root = json::parse(body.begin(), body.end(), nullptr, /*allow_exceptions=*/false);
    if (root.is_discarded() || !root.is_object()) {
        return {};
    }

    struct RawTimePt {
        double beat = 0.0;
        double bpm = 0.0;
    };
    std::vector<RawTimePt> raw;
    if (const json* times = member(root, "time"); times != nullptr && times->is_array()) {
        for (const json& tp : *times) {
            if (!tp.is_object()) {
                continue;
            }
            const double b = parseBeat(tp, "beat");
            const double bpm = numberOf(tp, "bpm", 0.0);
            if (b >= 0.0 && bpm > 0.0 && bpm < 10000.0) {
                raw.push_back({b, bpm});
            }
        }
    }
    if (raw.empty()) {
        return {};
    }
    std::stable_sort(raw.begin(), raw.end(),
                     [](const RawTimePt& a, const RawTimePt& b) { return a.beat < b.beat; });

    // Compute chart-timeline milliseconds for each BPM change starting from beat 0.
    std::vector<double> chartMs(raw.size(), 0.0);
    double curBeat = 0.0;
    double curMs = 0.0;
    double curBpm = raw.front().bpm;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (raw[i].beat > curBeat) {
            curMs += (raw[i].beat - curBeat) * (60000.0 / curBpm);
            curBeat = raw[i].beat;
        }
        chartMs[i] = curMs;
        curBpm = raw[i].bpm;
    }

    auto beatToChartMs = [&](double targetBeat) -> double {
        double b = 0.0;
        double ms = 0.0;
        double bpm = raw.front().bpm;
        for (const RawTimePt& pt : raw) {
            if (pt.beat >= targetBeat) {
                break;
            }
            if (pt.beat > b) {
                ms += (pt.beat - b) * (60000.0 / bpm);
                b = pt.beat;
            }
            bpm = pt.bpm;
        }
        if (targetBeat > b) {
            ms += (targetBeat - b) * (60000.0 / bpm);
        }
        return ms;
    };

    // Align chart time to audio playback time via the Malody `type: 1` sound note.
    double soundBeat = 0.0;
    double soundOffsetMs = 0.0;
    if (const json* notes = member(root, "note"); notes != nullptr && notes->is_array()) {
        for (const json& note : *notes) {
            if (note.is_object() && numberOf(note, "type", 0.0) == 1.0) {
                const double b = parseBeat(note, "beat");
                if (b >= 0.0) {
                    soundBeat = b;
                }
                soundOffsetMs = numberOf(note, "offset", 0.0);
                break;
            }
        }
    }
    // In Malody `.mc` charts, `note.offset` on the `type: 1` sound note uses the StepMania sign
    // convention: positive offset shifts the audio earlier (beat 0 occurs at `-soundOffsetMs` in
    // audio time), while negative offset (e.g. `-3926`) means audio lead-in before beat 0 (`+3926 ms`).
    const double audioShiftMs = -soundOffsetMs - beatToChartMs(soundBeat);

    std::vector<BeatTimingPoint> points;
    points.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const double beatLen = 60000.0 / raw[i].bpm;
        if (beatLen > 0.0) {
            points.push_back({chartMs[i] + audioShiftMs, beatLen, 4});
        }
    }
    return points;
}

std::vector<BeatTimingPoint> findMalodyTimingPointsForAudio(const std::filesystem::path& audioPath) {
    if (audioPath.empty()) {
        return {};
    }
    std::error_code ec;
    const std::filesystem::path dir = audioPath.parent_path();
    if (dir.empty() || !std::filesystem::is_directory(dir, ec)) {
        return {};
    }

    const std::string targetLower = text::toLowerAscii(text::toUtf8(audioPath.filename()));
    if (targetLower.empty()) {
        return {};
    }

    std::vector<BeatTimingPoint> fallbackPoints;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (ec) {
            break;
        }
        if (!entry.is_regular_file(ec)) {
            continue;
        }
        if (text::toLowerAscii(text::toUtf8(entry.path().extension())) != ".mc") {
            continue;
        }
        auto data = text::readFile(entry.path(), kMaxMcFileBytes);
        if (!data) {
            continue;
        }
        auto chart = parseMalodyText(*data);
        if (!chart) {
            continue;
        }
        auto pts = parseMalodyTimingPointsText(*data);
        if (pts.empty()) {
            continue;
        }
        const std::filesystem::path chartAudio = text::fromUtf8(chart->audioFile);
        const std::string chartLower = text::toLowerAscii(text::toUtf8(chartAudio.filename()));
        if (chartLower == targetLower) {
            return pts;
        }
        if (fallbackPoints.empty()) {
            fallbackPoints = std::move(pts);
        }
    }
    return fallbackPoints;
}

} // namespace opus::sources
