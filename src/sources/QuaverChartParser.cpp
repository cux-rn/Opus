// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/sources/QuaverChartParser.h"

#include "opus/sources/Text.h"

#include <cmath>
#include <filesystem>
#include <string>

namespace opus::sources {

namespace {

constexpr std::uintmax_t kMaxQuaFileBytes = 32ull * 1024 * 1024;

std::string unquoteYamlScalar(std::string_view raw) {
    std::string_view s = text::trim(raw);
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') {
        s.remove_prefix(1);
        s.remove_suffix(1);
        std::string out;
        out.reserve(s.size());
        for (std::size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '\\' && i + 1 < s.size()) {
                const char next = s[i + 1];
                if (next == '"' || next == '\\') {
                    out.push_back(next);
                    ++i;
                    continue;
                }
            }
            out.push_back(s[i]);
        }
        return out;
    }
    if (s.size() >= 2 && s.front() == '\'' && s.back() == '\'') {
        s.remove_prefix(1);
        s.remove_suffix(1);
        std::string out;
        out.reserve(s.size());
        for (std::size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '\'' && i + 1 < s.size() && s[i + 1] == '\'') {
                out.push_back('\'');
                ++i;
                continue;
            }
            out.push_back(s[i]);
        }
        return out;
    }
    return std::string(s);
}

} // namespace

Result<Chart> parseQuaverText(std::string_view input) {
    const std::string_view body = text::stripUtf8Bom(input);

    Chart chart;
    chart.format = ChartFormat::Quaver;

    bool inTimingPoints = false;
    bool sawQuaverHeader = false;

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
            if (trimmed == "HitObjects:" || trimmed == "SliderVelocities:" || trimmed == "EditorLayers:") {
                break; // Header & TimingPoints are already parsed; skip note body.
            }
            if (trimmed == "TimingPoints:") {
                inTimingPoints = true;
                sawQuaverHeader = true;
                continue;
            }
            inTimingPoints = false;

            const std::size_t colon = trimmed.find(':');
            if (colon == std::string_view::npos || colon == 0) {
                continue;
            }
            const std::string_view key = text::trim(trimmed.substr(0, colon));
            const std::string_view val = trimmed.substr(colon + 1);

            if (key == "AudioFile") {
                chart.audioFile = unquoteYamlScalar(val);
                sawQuaverHeader = true;
            } else if (key == "Title") {
                chart.title = unquoteYamlScalar(val);
                sawQuaverHeader = true;
            } else if (key == "Artist") {
                chart.artist = unquoteYamlScalar(val);
                sawQuaverHeader = true;
            } else if (key == "Creator") {
                chart.creator = unquoteYamlScalar(val);
                sawQuaverHeader = true;
            } else if (key == "DifficultyName") {
                chart.version = unquoteYamlScalar(val);
                sawQuaverHeader = true;
            } else if (key == "Source") {
                chart.source = unquoteYamlScalar(val);
            } else if (key == "Tags") {
                chart.tags = unquoteYamlScalar(val);
            } else if (key == "BackgroundFile") {
                chart.background = unquoteYamlScalar(val);
                sawQuaverHeader = true;
            } else if (key == "SongPreviewTime") {
                if (const auto ms = text::parseInt(text::trim(val)); ms && *ms >= 0) {
                    chart.previewTimeMs = static_cast<std::int32_t>(*ms);
                }
            } else if (key == "MapId") {
                if (const auto id = text::parseInt(text::trim(val))) {
                    chart.beatmapId = *id;
                }
            } else if (key == "MapSetId") {
                if (const auto id = text::parseInt(text::trim(val))) {
                    chart.beatmapSetId = *id;
                }
            } else if (key == "Mode") {
                sawQuaverHeader = true;
            }
        } else if (inTimingPoints && chart.mainBpm <= 0.0) {
            std::string_view entry = trimmed;
            if (entry.starts_with('-')) {
                entry.remove_prefix(1);
                entry = text::trim(entry);
            }
            if (const std::size_t colon = entry.find(':'); colon != std::string_view::npos) {
                const std::string_view key = text::trim(entry.substr(0, colon));
                if (key == "Bpm") {
                    if (const auto bpm = text::parseDouble(text::trim(entry.substr(colon + 1)));
                        bpm && std::isfinite(*bpm) && *bpm > 0.0 && *bpm < 10000.0) {
                        chart.mainBpm = *bpm;
                    }
                }
            }
        }
    }

    if (!sawQuaverHeader || chart.audioFile.empty()) {
        return makeError(ErrorCode::Corrupt, "not a valid Quaver .qua chart");
    }
    return chart;
}

Result<Chart> parseQuaverFile(const std::filesystem::path& path) {
    auto content = text::readFile(path, kMaxQuaFileBytes);
    if (!content) {
        return tl::unexpected(content.error());
    }
    auto chart = parseQuaverText(*content);
    if (!chart) {
        return chart;
    }
    chart->file = path;
    return chart;
}

} // namespace opus::sources
