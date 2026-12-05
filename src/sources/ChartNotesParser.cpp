// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/sources/ChartNotesParser.h"

#include "opus/sources/OsuFileParser.h"
#include "opus/sources/OsuLazerScanner.h"
#include "opus/sources/Text.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

namespace opus::sources {

namespace {

constexpr std::uintmax_t kMaxChartFileBytes = 32ull * 1024 * 1024;
constexpr std::size_t kMaxNotes = 32000;
constexpr std::size_t kMaxBarlines = 4000;

std::string lowerAscii(std::string s) {
    for (char& ch : s) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return s;
}

bool parseDouble(std::string_view sv, double& out) {
    sv = text::trim(sv);
    if (sv.empty()) {
        return false;
    }
    double val = 0.0;
    const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), val);
    if (ec != std::errc{} || !std::isfinite(val)) {
        return false;
    }
    out = val;
    return true;
}

bool parseInt(std::string_view sv, int& out) {
    sv = text::trim(sv);
    if (sv.empty()) {
        return false;
    }
    int val = 0;
    const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), val);
    if (ec != std::errc{}) {
        return false;
    }
    out = val;
    return true;
}

void splitBy(std::string_view sv, char sep, std::vector<std::string_view>& parts) {
    parts.clear();
    std::size_t start = 0;
    while (start <= sv.size()) {
        const std::size_t pos = sv.find(sep, start);
        if (pos == std::string_view::npos) {
            parts.push_back(sv.substr(start));
            break;
        }
        parts.push_back(sv.substr(start, pos - start));
        start = pos + 1;
    }
}

struct RedPoint {
    double timeMs = 0.0;
    double beatLengthMs = 500.0;
    int meter = 4;
};

void generateBarlinesFromRedPoints(const std::vector<RedPoint>& tps, double maxTimeMs,
                                   std::vector<double>& outBarlines) {
    outBarlines.clear();
    if (tps.empty() || maxTimeMs <= 0.0) {
        return;
    }
    for (std::size_t i = 0; i < tps.size(); ++i) {
        const double beatMs = tps[i].beatLengthMs;
        if (!(beatMs >= 60.0 && beatMs <= 4000.0)) {
            continue;
        }
        const int meter = std::clamp(tps[i].meter, 1, 12);
        const double measureMs = beatMs * static_cast<double>(meter);
        const double endMs = (i + 1 < tps.size()) ? std::min(maxTimeMs + measureMs, tps[i + 1].timeMs)
                                                  : (maxTimeMs + measureMs);
        for (double t = tps[i].timeMs; t < endMs - 1.0 && outBarlines.size() < kMaxBarlines; t += measureMs) {
            if (t >= -5000.0) {
                outBarlines.push_back(t);
            }
        }
    }
}

void sortAndFinalize(ChartNotesTimeline& tl) {
    std::sort(tl.notes.begin(), tl.notes.end(), [](const ChartNote& a, const ChartNote& b) {
        if (a.timeMs != b.timeMs) {
            return a.timeMs < b.timeMs;
        }
        return a.column < b.column;
    });
    std::sort(tl.barlineTimesMs.begin(), tl.barlineTimesMs.end());
}

/// Scores a candidate chart when multiple difficulties exist for the same audio file:
/// strongly prefers Mania/Key charts (native vertical lanes), and picks a lively upper-middle
/// difficulty (~400..2600 notes) so the display feels musical and readable.
double scoreCandidate(const ChartNotesTimeline& tl, bool isKeyMode) {
    if (tl.notes.empty()) {
        return -1.0;
    }
    double score = isKeyMode ? 1000.0 : 400.0;
    const double n = static_cast<double>(tl.notes.size());
    // Sweet spot around 500..2400 notes; avoid sparse 20-note Easy diffs or 10k-note LN dumps.
    if (n >= 350.0 && n <= 2600.0) {
        score += 300.0 + std::min(200.0, n * 0.12);
    } else if (n < 350.0) {
        score += n * 0.8;
    } else {
        score += std::max(50.0, 450.0 - (n - 2600.0) * 0.04);
    }
    return score;
}

} // namespace

ChartNotesTimeline parseOsuChartNotes(std::string_view osuText) {
    ChartNotesTimeline out;
    const std::string_view body = text::stripUtf8Bom(osuText);

    enum class Section {
        None,
        General,
        Metadata,
        Difficulty,
        TimingPoints,
        HitObjects
    };
    Section sec = Section::None;

    int mode = 0;
    double circleSize = 4.0;
    double sliderMultiplier = 1.4;

    struct RawTp {
        double timeMs = 0.0;
        double beatLength = 500.0;
        int meter = 4;
        bool uninherited = true;
    };
    std::vector<RawTp> rawTps;
    std::vector<std::string_view> hitLines;
    std::vector<std::string_view> parts;
    parts.reserve(16);

    std::size_t pos = 0;
    while (pos < body.size()) {
        const std::size_t nl = body.find('\n', pos);
        std::string_view line = nl == std::string_view::npos ? body.substr(pos) : body.substr(pos, nl - pos);
        pos = nl == std::string_view::npos ? body.size() : nl + 1;
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        const std::string_view trimmed = text::trim(line);
        if (trimmed.empty() || trimmed.starts_with("//")) {
            continue;
        }
        if (trimmed.front() == '[' && trimmed.back() == ']') {
            if (trimmed == "[General]") {
                sec = Section::General;
            } else if (trimmed == "[Metadata]") {
                sec = Section::Metadata;
            } else if (trimmed == "[Difficulty]") {
                sec = Section::Difficulty;
            } else if (trimmed == "[TimingPoints]") {
                sec = Section::TimingPoints;
            } else if (trimmed == "[HitObjects]") {
                sec = Section::HitObjects;
            } else {
                sec = Section::None;
            }
            continue;
        }

        if (sec == Section::General || sec == Section::Metadata || sec == Section::Difficulty) {
            const std::size_t colon = trimmed.find(':');
            if (colon == std::string_view::npos) {
                continue;
            }
            const std::string_view k = text::trim(trimmed.substr(0, colon));
            const std::string_view v = text::trim(trimmed.substr(colon + 1));
            if (sec == Section::General && k == "Mode") {
                (void)parseInt(v, mode);
            } else if (sec == Section::Metadata && k == "Version") {
                out.difficultyName = std::string(v);
            } else if (sec == Section::Difficulty && k == "CircleSize") {
                (void)parseDouble(v, circleSize);
            } else if (sec == Section::Difficulty && k == "SliderMultiplier") {
                double sm = 1.4;
                if (parseDouble(v, sm) && sm > 0.05) {
                    sliderMultiplier = sm;
                }
            }
        } else if (sec == Section::TimingPoints) {
            splitBy(trimmed, ',', parts);
            if (parts.size() >= 2) {
                RawTp tp;
                if (parseDouble(parts[0], tp.timeMs) && parseDouble(parts[1], tp.beatLength)) {
                    if (parts.size() >= 3) {
                        int m = 4;
                        if (parseInt(parts[2], m) && m > 0) {
                            tp.meter = m;
                        }
                    }
                    if (parts.size() >= 7) {
                        int uninh = 1;
                        if (parseInt(parts[6], uninh)) {
                            tp.uninherited = (uninh != 0) && tp.beatLength > 0.0;
                        }
                    } else {
                        tp.uninherited = tp.beatLength > 0.0;
                    }
                    rawTps.push_back(tp);
                }
            }
        } else if (sec == Section::HitObjects) {
            hitLines.push_back(trimmed);
        }
    }

    if (hitLines.empty()) {
        return out;
    }

    // Configure lane layout per osu! game mode.
    if (mode == 3) {
        out.laneCount = std::clamp(static_cast<int>(std::lround(circleSize)), 1, 9);
        out.modeLabel = std::to_string(out.laneCount) + "K";
    } else if (mode == 1) {
        out.laneCount = 4;
        out.modeLabel = "Taiko";
        out.isTaiko = true;
    } else if (mode == 2) {
        out.laneCount = 4;
        out.modeLabel = "Catch";
    } else {
        out.laneCount = 4;
        out.modeLabel = "osu!";
    }

    std::vector<RedPoint> redPoints;
    for (const RawTp& tp : rawTps) {
        if (tp.uninherited && tp.beatLength > 0.0) {
            redPoints.push_back({tp.timeMs, tp.beatLength, tp.meter});
        }
    }

    auto activeTimingAt = [&](double timeMs, double& outBeatLen, double& outSvMult) {
        outBeatLen = 500.0;
        outSvMult = 1.0;
        for (const RawTp& tp : rawTps) {
            if (tp.timeMs > timeMs + 1.0) {
                break;
            }
            if (tp.uninherited && tp.beatLength > 0.0) {
                outBeatLen = tp.beatLength;
                outSvMult = 1.0;
            } else if (!tp.uninherited && tp.beatLength < 0.0) {
                outSvMult = std::clamp(-100.0 / tp.beatLength, 0.1, 10.0);
            }
        }
    };

    out.notes.reserve(std::min(hitLines.size(), kMaxNotes));
    bool taikoDonToggle = false;
    bool taikoKatToggle = false;
    double maxTimeMs = 0.0;

    for (const std::string_view hl : hitLines) {
        if (out.notes.size() >= kMaxNotes) {
            break;
        }
        splitBy(hl, ',', parts);
        if (parts.size() < 5) {
            continue;
        }
        double x = 256.0;
        double timeMs = 0.0;
        int type = 0;
        int hitSound = 0;
        if (!parseDouble(parts[0], x) || !parseDouble(parts[2], timeMs) || !parseInt(parts[3], type) ||
            !parseInt(parts[4], hitSound)) {
            continue;
        }

        ChartNote note;
        note.timeMs = timeMs;
        note.endTimeMs = timeMs;

        if (mode == 3) {
            // osu!mania: x -> column [0, laneCount-1], bit 7 (128) = Long Note with endTime:hitSample in col
            // 5
            const int col =
                std::clamp(static_cast<int>(std::floor(x * static_cast<double>(out.laneCount) / 512.0)), 0,
                           out.laneCount - 1);
            note.column = static_cast<std::uint8_t>(col);
            if ((type & 128) != 0 && parts.size() >= 6) {
                const std::size_t colon = parts[5].find(':');
                const std::string_view endSv =
                    colon == std::string_view::npos ? parts[5] : parts[5].substr(0, colon);
                double endMs = timeMs;
                if (parseDouble(endSv, endMs) && endMs > timeMs + 10.0) {
                    note.endTimeMs = endMs;
                }
            }
        } else if (mode == 1) {
            // osu!taiko: Kat (whistle=2 | clap=8) -> outer lanes 0 & 3 (kind=1), Don -> inner lanes 1 & 2
            // (kind=0)
            const bool isKat = (hitSound & (2 | 8)) != 0;
            const bool isBig = (hitSound & 4) != 0;
            if (isKat) {
                note.column = taikoKatToggle ? 3 : 0;
                taikoKatToggle = !taikoKatToggle;
                note.kind = 1;
            } else {
                note.column = taikoDonToggle ? 2 : 1;
                taikoDonToggle = !taikoDonToggle;
                note.kind = 0;
            }
            if ((type & 8) != 0 && parts.size() >= 6) {
                double endMs = timeMs;
                if (parseDouble(parts[5], endMs) && endMs > timeMs + 10.0) {
                    note.endTimeMs = endMs;
                    note.kind = 2;
                }
            } else if (isBig) {
                note.kind = isKat ? 1 : 0;
            }
        } else {
            // osu!standard / osu!catch: map x [0..512] cleanly into 4 visual lanes; sliders render as
            // translucent LNs
            const int col = std::clamp(static_cast<int>(std::floor(x * 4.0 / 512.0)), 0, 3);
            note.column = static_cast<std::uint8_t>(col);
            if ((type & 2) != 0 && parts.size() >= 8) {
                int slides = 1;
                double pixelLen = 0.0;
                if (parseInt(parts[6], slides) && parseDouble(parts[7], pixelLen) && slides >= 1 &&
                    pixelLen > 0.0) {
                    double beatLen = 500.0;
                    double svMult = 1.0;
                    activeTimingAt(timeMs, beatLen, svMult);
                    const double dur = (pixelLen * static_cast<double>(slides)) /
                                       (sliderMultiplier * 100.0 * svMult) * beatLen;
                    if (dur > 35.0 && dur < 30000.0) {
                        note.endTimeMs = timeMs + dur;
                    }
                }
            } else if ((type & 8) != 0 && parts.size() >= 6) {
                double endMs = timeMs;
                if (parseDouble(parts[5], endMs) && endMs > timeMs + 35.0) {
                    note.endTimeMs = endMs;
                    note.kind = 2;
                }
            }
        }

        maxTimeMs = std::max(maxTimeMs, std::max(note.timeMs, note.endTimeMs));
        out.notes.push_back(note);
    }

    generateBarlinesFromRedPoints(redPoints, maxTimeMs, out.barlineTimesMs);
    sortAndFinalize(out);
    return out;
}

ChartNotesTimeline parseMalodyChartNotes(std::string_view mcText) {
    ChartNotesTimeline out;
    using nlohmann::json;
    const std::string_view clean = text::stripUtf8Bom(mcText);
    const json root = json::parse(clean.begin(), clean.end(), nullptr, false);
    if (!root.is_object()) {
        return out;
    }

    auto getObj = [](const json& obj, const char* key) -> const json* {
        if (!obj.is_object()) {
            return nullptr;
        }
        const auto it = obj.find(key);
        return it == obj.end() ? nullptr : &*it;
    };
    auto getNum = [&](const json& obj, const char* key, double def) -> double {
        const json* v = getObj(obj, key);
        return (v != nullptr && v->is_number()) ? v->get<double>() : def;
    };
    auto parseBeat = [&](const json& obj, const char* key) -> double {
        const json* arr = getObj(obj, key);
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
    };

    int cols = 4;
    if (const json* meta = getObj(root, "meta"); meta != nullptr && meta->is_object()) {
        if (const json* ver = getObj(*meta, "version"); ver != nullptr && ver->is_string()) {
            out.difficultyName = ver->get<std::string>();
        }
        if (const json* modeExt = getObj(*meta, "mode_ext"); modeExt != nullptr && modeExt->is_object()) {
            cols = std::clamp(static_cast<int>(std::lround(getNum(*modeExt, "column", 4.0))), 1, 9);
        }
    }
    out.laneCount = cols;
    out.modeLabel = "Malody " + std::to_string(cols) + "K";

    struct BpmSeg {
        double beat = 0.0;
        double bpm = 120.0;
        double startMs = 0.0;
    };
    std::vector<BpmSeg> segs;
    if (const json* times = getObj(root, "time"); times != nullptr && times->is_array()) {
        for (const json& t : *times) {
            if (!t.is_object()) {
                continue;
            }
            const double b = parseBeat(t, "beat");
            const double bpm = getNum(t, "bpm", 0.0);
            if (b >= 0.0 && bpm > 1.0) {
                segs.push_back({b, bpm, 0.0});
            }
        }
    }
    if (segs.empty()) {
        segs.push_back({0.0, 120.0, 0.0});
    }
    std::sort(segs.begin(), segs.end(), [](const BpmSeg& a, const BpmSeg& b) { return a.beat < b.beat; });

    // Extract audio offset from the type==1 sound note if present (Malody stores ms offset there).
    double audioOffsetMs = 0.0;
    const json* notes = getObj(root, "note");
    if (notes == nullptr || !notes->is_array()) {
        return out;
    }
    for (const json& n : *notes) {
        if (n.is_object() && static_cast<int>(std::lround(getNum(n, "type", 0.0))) == 1) {
            audioOffsetMs = getNum(n, "offset", 0.0);
            break;
        }
    }

    segs[0].startMs = -audioOffsetMs;
    for (std::size_t i = 1; i < segs.size(); ++i) {
        const double db = segs[i].beat - segs[i - 1].beat;
        segs[i].startMs = segs[i - 1].startMs + db * (60000.0 / segs[i - 1].bpm);
    }

    auto beatToMs = [&](double beat) -> double {
        std::size_t idx = 0;
        for (std::size_t i = 1; i < segs.size(); ++i) {
            if (segs[i].beat <= beat) {
                idx = i;
            } else {
                break;
            }
        }
        return segs[idx].startMs + (beat - segs[idx].beat) * (60000.0 / segs[idx].bpm);
    };

    double maxBeat = 0.0;
    out.notes.reserve(std::min<std::size_t>(notes->size(), kMaxNotes));
    for (const json& n : *notes) {
        if (out.notes.size() >= kMaxNotes || !n.is_object()) {
            continue;
        }
        if (static_cast<int>(std::lround(getNum(n, "type", 0.0))) == 1) {
            continue; // audio control entry
        }
        const double b = parseBeat(n, "beat");
        if (b < 0.0) {
            continue;
        }
        const int col = std::clamp(static_cast<int>(std::lround(getNum(n, "column", 0.0))), 0, cols - 1);
        ChartNote note;
        note.timeMs = beatToMs(b);
        note.endTimeMs = note.timeMs;
        note.column = static_cast<std::uint8_t>(col);
        const double eb = parseBeat(n, "endbeat");
        if (eb > b + 1e-4) {
            note.endTimeMs = beatToMs(eb);
            maxBeat = std::max(maxBeat, eb);
        }
        maxBeat = std::max(maxBeat, b);
        out.notes.push_back(note);
    }

    for (double b = 0.0; b <= maxBeat + 4.0 && out.barlineTimesMs.size() < kMaxBarlines; b += 4.0) {
        out.barlineTimesMs.push_back(beatToMs(b));
    }
    sortAndFinalize(out);
    return out;
}

ChartNotesTimeline parseQuaverChartNotes(std::string_view quaText) {
    ChartNotesTimeline out;
    const std::string_view body = text::stripUtf8Bom(quaText);

    int lanes = 4;
    bool inHitObjects = false;
    bool inTimingPoints = false;
    bool haveCurNote = false;
    ChartNote curNote{};
    double curTpTime = 0.0;
    double curTpBpm = 0.0;
    bool haveCurTp = false;
    std::vector<RedPoint> redPoints;
    double maxTimeMs = 0.0;

    auto flushNote = [&]() {
        if (haveCurNote && out.notes.size() < kMaxNotes) {
            curNote.column =
                static_cast<std::uint8_t>(std::clamp<int>(curNote.column, 0, std::max(0, lanes - 1)));
            if (curNote.endTimeMs < curNote.timeMs) {
                curNote.endTimeMs = curNote.timeMs;
            }
            maxTimeMs = std::max(maxTimeMs, curNote.endTimeMs);
            out.notes.push_back(curNote);
        }
        haveCurNote = false;
        curNote = {};
    };
    auto flushTp = [&]() {
        if (haveCurTp && curTpBpm > 1.0) {
            redPoints.push_back({curTpTime, 60000.0 / curTpBpm, 4});
        }
        haveCurTp = false;
        curTpTime = 0.0;
        curTpBpm = 0.0;
    };

    std::size_t pos = 0;
    while (pos < body.size()) {
        const std::size_t nl = body.find('\n', pos);
        std::string_view line = nl == std::string_view::npos ? body.substr(pos) : body.substr(pos, nl - pos);
        pos = nl == std::string_view::npos ? body.size() : nl + 1;
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        const std::string_view trimmed = text::trim(line);
        if (trimmed.empty() || trimmed.front() == '#') {
            continue;
        }
        const bool topLevel =
            !line.empty() && line.front() != ' ' && line.front() != '\t' && line.front() != '-';
        if (topLevel) {
            flushNote();
            flushTp();
            inHitObjects = (trimmed == "HitObjects:");
            inTimingPoints = (trimmed == "TimingPoints:");
            const std::size_t colon = trimmed.find(':');
            if (colon != std::string_view::npos) {
                const std::string_view k = text::trim(trimmed.substr(0, colon));
                const std::string_view v = text::trim(trimmed.substr(colon + 1));
                if (k == "Mode") {
                    if (v == "Keys7") {
                        lanes = 7;
                    } else if (v == "Keys4") {
                        lanes = 4;
                    }
                } else if (k == "DifficultyName") {
                    out.difficultyName = std::string(v);
                }
            }
            continue;
        }

        if (inTimingPoints) {
            std::string_view kv = trimmed;
            if (kv.starts_with("- ")) {
                flushTp();
                haveCurTp = true;
                kv = text::trim(kv.substr(2));
            }
            const std::size_t colon = kv.find(':');
            if (colon != std::string_view::npos) {
                const std::string_view k = text::trim(kv.substr(0, colon));
                const std::string_view v = text::trim(kv.substr(colon + 1));
                if (k == "StartTime") {
                    (void)parseDouble(v, curTpTime);
                } else if (k == "Bpm") {
                    (void)parseDouble(v, curTpBpm);
                }
            }
        } else if (inHitObjects) {
            std::string_view kv = trimmed;
            if (kv.starts_with("- ")) {
                flushNote();
                haveCurNote = true;
                kv = text::trim(kv.substr(2));
            }
            const std::size_t colon = kv.find(':');
            if (colon != std::string_view::npos) {
                const std::string_view k = text::trim(kv.substr(0, colon));
                const std::string_view v = text::trim(kv.substr(colon + 1));
                if (k == "StartTime") {
                    (void)parseDouble(v, curNote.timeMs);
                    curNote.endTimeMs = curNote.timeMs;
                } else if (k == "Lane") {
                    int lane = 1;
                    if (parseInt(v, lane)) {
                        curNote.column = static_cast<std::uint8_t>(std::max(0, lane - 1));
                    }
                } else if (k == "EndTime") {
                    double endMs = 0.0;
                    if (parseDouble(v, endMs) && endMs > curNote.timeMs) {
                        curNote.endTimeMs = endMs;
                    }
                }
            }
        }
    }
    flushNote();
    flushTp();

    out.laneCount = lanes;
    out.modeLabel = "Quaver " + std::to_string(lanes) + "K";
    generateBarlinesFromRedPoints(redPoints, maxTimeMs, out.barlineTimesMs);
    sortAndFinalize(out);
    return out;
}

std::vector<ChartNotesTimeline> parseAllStepManiaChartNotes(std::string_view smText) {
    std::vector<ChartNotesTimeline> all;
    const std::string_view body = text::stripUtf8Bom(smText);

    double offsetSec = 0.0;
    struct BpmSeg {
        double beat = 0.0;
        double bpm = 120.0;
        double startMs = 0.0;
    };
    std::vector<BpmSeg> bpms;

    // Extract #OFFSET and #BPMS
    auto findTagValue = [&](std::string_view tag) -> std::string_view {
        const std::size_t p = body.find(tag);
        if (p == std::string_view::npos) {
            return {};
        }
        const std::size_t end = body.find(';', p + tag.size());
        if (end == std::string_view::npos) {
            return {};
        }
        return text::trim(body.substr(p + tag.size(), end - (p + tag.size())));
    };

    (void)parseDouble(findTagValue("#OFFSET:"), offsetSec);
    const std::string_view bpmsStr = findTagValue("#BPMS:");
    if (!bpmsStr.empty()) {
        std::vector<std::string_view> entries;
        splitBy(bpmsStr, ',', entries);
        for (const std::string_view e : entries) {
            const std::size_t eq = e.find('=');
            if (eq == std::string_view::npos) {
                continue;
            }
            double beat = 0.0;
            double bpm = 0.0;
            if (parseDouble(e.substr(0, eq), beat) && parseDouble(e.substr(eq + 1), bpm) && bpm > 1.0) {
                bpms.push_back({beat, bpm, 0.0});
            }
        }
    }
    if (bpms.empty()) {
        bpms.push_back({0.0, 120.0, 0.0});
    }
    std::sort(bpms.begin(), bpms.end(), [](const BpmSeg& a, const BpmSeg& b) { return a.beat < b.beat; });
    bpms[0].startMs = -offsetSec * 1000.0;
    for (std::size_t i = 1; i < bpms.size(); ++i) {
        bpms[i].startMs =
            bpms[i - 1].startMs + (bpms[i].beat - bpms[i - 1].beat) * (60000.0 / bpms[i - 1].bpm);
    }

    auto beatToMs = [&](double beat) -> double {
        std::size_t idx = 0;
        for (std::size_t i = 1; i < bpms.size(); ++i) {
            if (bpms[i].beat <= beat) {
                idx = i;
            } else {
                break;
            }
        }
        return bpms[idx].startMs + (beat - bpms[idx].beat) * (60000.0 / bpms[idx].bpm);
    };

    std::size_t searchPos = 0;
    while (true) {
        const std::size_t notesPos = body.find("#NOTES:", searchPos);
        if (notesPos == std::string_view::npos) {
            break;
        }
        const std::size_t blockEnd = body.find(';', notesPos + 7);
        if (blockEnd == std::string_view::npos) {
            break;
        }
        searchPos = blockEnd + 1;
        const std::string_view block = body.substr(notesPos + 7, blockEnd - (notesPos + 7));
        std::vector<std::string_view> fields;
        splitBy(block, ':', fields);
        if (fields.size() < 6) {
            continue;
        }
        const std::string stepType = lowerAscii(std::string(text::trim(fields[0])));
        int cols = 4;
        if (stepType == "dance-single") {
            cols = 4;
        } else if (stepType == "dance-solo") {
            cols = 6;
        } else if (stepType == "dance-double") {
            cols = 8;
        } else if (stepType == "pump-single") {
            cols = 5;
        } else {
            continue;
        }

        ChartNotesTimeline cand;
        cand.laneCount = cols;
        cand.modeLabel = "SM " + std::to_string(cols) + "K";
        cand.difficultyName = std::string(text::trim(fields[2]));

        std::vector<std::string_view> measures;
        splitBy(fields[5], ',', measures);
        std::vector<int> activeHoldIdx(static_cast<std::size_t>(cols), -1);

        for (std::size_t mIdx = 0; mIdx < measures.size(); ++mIdx) {
            std::vector<std::string_view> rows;
            std::size_t rp = 0;
            const std::string_view mBody = measures[mIdx];
            while (rp < mBody.size()) {
                const std::size_t nl = mBody.find('\n', rp);
                std::string_view r =
                    nl == std::string_view::npos ? mBody.substr(rp) : mBody.substr(rp, nl - rp);
                rp = nl == std::string_view::npos ? mBody.size() : nl + 1;
                r = text::trim(r);
                if (static_cast<int>(r.size()) >= cols && !r.starts_with("//")) {
                    rows.push_back(r);
                }
            }
            if (rows.empty()) {
                continue;
            }
            const double measureStartBeat = static_cast<double>(mIdx) * 4.0;
            if (cand.barlineTimesMs.size() < kMaxBarlines) {
                cand.barlineTimesMs.push_back(beatToMs(measureStartBeat));
            }
            const double rowStep = 4.0 / static_cast<double>(rows.size());
            for (std::size_t rIdx = 0; rIdx < rows.size(); ++rIdx) {
                const double beat = measureStartBeat + static_cast<double>(rIdx) * rowStep;
                const double tMs = beatToMs(beat);
                for (int c = 0; c < cols; ++c) {
                    const char ch = rows[rIdx][static_cast<std::size_t>(c)];
                    if ((ch == '1' || ch == '2' || ch == '4') && cand.notes.size() < kMaxNotes) {
                        ChartNote note;
                        note.timeMs = tMs;
                        note.endTimeMs = tMs;
                        note.column = static_cast<std::uint8_t>(c);
                        cand.notes.push_back(note);
                        if (ch == '2' || ch == '4') {
                            activeHoldIdx[static_cast<std::size_t>(c)] =
                                static_cast<int>(cand.notes.size()) - 1;
                        }
                    } else if (ch == '3') {
                        const int hi = activeHoldIdx[static_cast<std::size_t>(c)];
                        if (hi >= 0 && static_cast<std::size_t>(hi) < cand.notes.size()) {
                            cand.notes[static_cast<std::size_t>(hi)].endTimeMs = tMs;
                        }
                        activeHoldIdx[static_cast<std::size_t>(c)] = -1;
                    }
                }
            }
        }
        sortAndFinalize(cand);
        if (!cand.empty()) {
            all.push_back(std::move(cand));
        }
    }

    std::stable_sort(all.begin(), all.end(), [](const ChartNotesTimeline& a, const ChartNotesTimeline& b) {
        const double sa = scoreCandidate(a, true) + (a.laneCount == 4 ? 120.0 : 0.0);
        const double sb = scoreCandidate(b, true) + (b.laneCount == 4 ? 120.0 : 0.0);
        return sa > sb;
    });
    return all;
}

ChartNotesTimeline parseStepManiaChartNotes(std::string_view smText) {
    auto all = parseAllStepManiaChartNotes(smText);
    return all.empty() ? ChartNotesTimeline{} : std::move(all.front());
}

std::vector<ChartNotesTimeline> findAllChartNotesForAudio(const std::filesystem::path& audioPath) {
    struct ScoredChart {
        double score = 0.0;
        ChartNotesTimeline tl;
    };
    std::vector<ScoredChart> collected;
    if (audioPath.empty()) {
        return {};
    }

    auto consider = [&](ChartNotesTimeline&& cand, bool isKeyMode) {
        if (cand.empty()) {
            return;
        }
        const double sc = scoreCandidate(cand, isKeyMode);
        collected.push_back({sc, std::move(cand)});
    };

    // 1. Check osu! lazer content-addressed layout: <lazerRoot>/files/<h[0]>/<h[0..1]>/<sha256>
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
                                auto data = text::readFile(osuPath, kMaxChartFileBytes);
                                if (!data) {
                                    continue;
                                }
                                auto header = parseOsuText(*data);
                                if (!header) {
                                    continue;
                                }
                                const std::filesystem::path afPath(
                                    std::u8string(reinterpret_cast<const char8_t*>(header->audioFile.data()),
                                                  header->audioFile.size()));
                                const std::string afName = lowerAscii(text::toUtf8(afPath.filename()));
                                if (!audioBaseLower.empty() && !afName.empty() && afName != audioBaseLower) {
                                    continue;
                                }
                                consider(parseOsuChartNotes(*data), header->mode == 3);
                            }
                            break;
                        }
                    }
                }
            }
        }
    }

    // 2. Sibling chart files in the same folder (.osu, .mc, .qua, .sm, .ssc)
    if (collected.empty()) {
        std::error_code ec;
        const std::filesystem::path dir = audioPath.parent_path();
        if (!dir.empty() && std::filesystem::is_directory(dir, ec)) {
            const std::string targetFile = lowerAscii(text::toUtf8(audioPath.filename()));
            for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
                if (ec || !entry.is_regular_file(ec)) {
                    continue;
                }
                const std::string ext = lowerAscii(text::toUtf8(entry.path().extension()));
                if (ext == ".osu") {
                    auto data = text::readFile(entry.path(), kMaxChartFileBytes);
                    if (!data) {
                        continue;
                    }
                    auto header = parseOsuText(*data);
                    if (!header) {
                        continue;
                    }
                    const std::filesystem::path afPath(
                        std::u8string(reinterpret_cast<const char8_t*>(header->audioFile.data()),
                                      header->audioFile.size()));
                    const std::string afName = lowerAscii(text::toUtf8(afPath.filename()));
                    if (!targetFile.empty() && !afName.empty() && afName != targetFile) {
                        continue;
                    }
                    consider(parseOsuChartNotes(*data), header->mode == 3);
                } else if (ext == ".mc") {
                    auto data = text::readFile(entry.path(), kMaxChartFileBytes);
                    if (data) {
                        consider(parseMalodyChartNotes(*data), true);
                    }
                } else if (ext == ".qua") {
                    auto data = text::readFile(entry.path(), kMaxChartFileBytes);
                    if (data) {
                        consider(parseQuaverChartNotes(*data), true);
                    }
                } else if (ext == ".sm" || ext == ".ssc") {
                    auto data = text::readFile(entry.path(), kMaxChartFileBytes);
                    if (data) {
                        for (auto& smCand : parseAllStepManiaChartNotes(*data)) {
                            consider(std::move(smCand), true);
                        }
                    }
                }
            }
        }
    }

    std::stable_sort(collected.begin(), collected.end(), [](const ScoredChart& a, const ScoredChart& b) {
        if (std::abs(a.score - b.score) > 0.5) {
            return a.score > b.score;
        }
        return a.tl.notes.size() > b.tl.notes.size();
    });

    std::vector<ChartNotesTimeline> out;
    out.reserve(collected.size());
    for (auto& sc : collected) {
        out.push_back(std::move(sc.tl));
    }
    return out;
}

ChartNotesTimeline findChartNotesForAudio(const std::filesystem::path& audioPath) {
    auto all = findAllChartNotesForAudio(audioPath);
    return all.empty() ? ChartNotesTimeline{} : std::move(all.front());
}

} // namespace opus::sources
