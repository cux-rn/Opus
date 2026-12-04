// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/sources/TaikoChartParser.h"

#include "opus/sources/Text.h"

#include <cmath>
#include <filesystem>
#include <string>

namespace opus::sources {

namespace {

constexpr std::uintmax_t kMaxTjaFileBytes = 32ull * 1024 * 1024;

std::string_view stripLineComment(std::string_view line) noexcept {
    if (const std::size_t pos = line.find("//"); pos != std::string_view::npos) {
        return line.substr(0, pos);
    }
    return line;
}

std::string cleanTjaSubtitle(std::string_view raw) {
    std::string_view s = text::trim(raw);
    if (s.starts_with("--") || s.starts_with("++")) {
        s.remove_prefix(2);
    }
    return std::string(text::trim(s));
}

} // namespace

Result<Chart> parseTaikoText(std::string_view input) {
    const std::string_view body = text::stripUtf8Bom(input);

    Chart chart;
    chart.format = ChartFormat::Taiko;

    std::string titleRaw;
    std::string titleEn;
    std::string explicitArtist;
    std::string subtitleArtist;
    std::string bgImage;
    bool sawTjaHeader = false;

    std::size_t pos = 0;
    while (pos < body.size()) {
        const std::size_t nl = body.find('\n', pos);
        std::string_view line = nl == std::string_view::npos ? body.substr(pos) : body.substr(pos, nl - pos);
        pos = nl == std::string_view::npos ? body.size() : nl + 1;
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }

        const std::string_view trimmed = text::trim(stripLineComment(line));
        if (trimmed.empty()) {
            continue;
        }
        if (trimmed.starts_with("#START")) {
            break; // Song-level metadata is complete before the first chart body.
        }
        if (trimmed.front() == '#') {
            continue;
        }

        const std::size_t colon = trimmed.find(':');
        if (colon == std::string_view::npos || colon == 0) {
            continue;
        }
        const std::string key = text::toLowerAscii(text::trim(trimmed.substr(0, colon)));
        const std::string_view val = text::trim(trimmed.substr(colon + 1));

        if (key == "title") {
            titleRaw = std::string(val);
            sawTjaHeader = true;
        } else if (key == "titleen") {
            titleEn = std::string(val);
            sawTjaHeader = true;
        } else if (key == "subtitle") {
            if (subtitleArtist.empty()) {
                subtitleArtist = cleanTjaSubtitle(val);
            }
            sawTjaHeader = true;
        } else if (key == "artist") {
            explicitArtist = std::string(val);
            sawTjaHeader = true;
        } else if (key == "maker" || key == "author") {
            if (chart.creator.empty()) {
                chart.creator = std::string(val);
            }
            sawTjaHeader = true;
        } else if (key == "wave") {
            chart.audioFile = std::string(val);
            sawTjaHeader = true;
        } else if (key == "bpm") {
            if (const auto bpm = text::parseDouble(val);
                bpm && std::isfinite(*bpm) && *bpm > 0.0 && *bpm < 10000.0) {
                chart.mainBpm = *bpm;
            }
            sawTjaHeader = true;
        } else if (key == "demostart") {
            if (const auto sec = text::parseDouble(val); sec && *sec >= 0.0) {
                chart.previewTimeMs = static_cast<std::int32_t>(std::lround(*sec * 1000.0));
            }
        } else if (key == "preimage") {
            chart.background = std::string(val);
        } else if (key == "bgimage") {
            bgImage = std::string(val);
        } else if (key == "bgmovie") {
            chart.video = std::string(val);
        } else if (key == "genre") {
            chart.tags = std::string(val);
        } else if (key == "course") {
            if (chart.version.empty()) {
                chart.version = std::string(val);
            }
        }
    }

    if (!sawTjaHeader || chart.audioFile.empty()) {
        return makeError(ErrorCode::Corrupt, "not a valid Taiko .tja file");
    }

    if (!titleEn.empty() && titleEn != titleRaw) {
        chart.title = std::move(titleEn);
        chart.titleUnicode = std::move(titleRaw);
    } else {
        chart.title = std::move(titleRaw);
    }

    chart.artist = !explicitArtist.empty() ? std::move(explicitArtist) : std::move(subtitleArtist);
    if (chart.background.empty() && !bgImage.empty()) {
        chart.background = std::move(bgImage);
    }
    return chart;
}

Result<Chart> parseTaikoFile(const std::filesystem::path& path) {
    auto content = text::readFile(path, kMaxTjaFileBytes);
    if (!content) {
        return tl::unexpected(content.error());
    }
    auto chart = parseTaikoText(*content);
    if (!chart) {
        return chart;
    }
    chart->file = path;
    return chart;
}

} // namespace opus::sources
