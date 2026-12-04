// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/sources/StepManiaParser.h"

#include "opus/sources/Text.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace opus::sources {

namespace {

constexpr std::uintmax_t kMaxStepManiaBytes = 32ull * 1024 * 1024;

std::string stripComments(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    std::size_t i = 0;
    while (i < input.size()) {
        if (i + 1 < input.size() && input[i] == '/' && input[i + 1] == '/') {
            while (i < input.size() && input[i] != '\n') {
                ++i;
            }
            continue;
        }
        out.push_back(input[i]);
        ++i;
    }
    return out;
}

std::string unescapeSmValue(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\\' && i + 1 < raw.size()) {
            const char next = raw[i + 1];
            if (next == ':' || next == ';' || next == '\\' || next == '#') {
                out.push_back(next);
                ++i;
                continue;
            }
        }
        out.push_back(raw[i]);
    }
    return std::string(text::trim(out));
}

double parsePrimaryBpm(std::string_view bpmsText) {
    std::size_t pos = 0;
    while (pos < bpmsText.size()) {
        const std::size_t comma = bpmsText.find(',', pos);
        const std::string_view item =
            comma == std::string_view::npos ? bpmsText.substr(pos) : bpmsText.substr(pos, comma - pos);
        if (const std::size_t eq = item.find('='); eq != std::string_view::npos) {
            if (const auto bpm = text::parseDouble(text::trim(item.substr(eq + 1)));
                bpm && std::isfinite(*bpm) && *bpm > 0.0 && *bpm < 10000.0) {
                return *bpm;
            }
        }
        if (comma == std::string_view::npos) {
            break;
        }
        pos = comma + 1;
    }
    return 0.0;
}

bool isVideoFilename(std::string_view name) {
    const std::string low = text::toLowerAscii(name);
    return low.ends_with(".mp4") || low.ends_with(".avi") || low.ends_with(".mkv") ||
           low.ends_with(".webm") || low.ends_with(".mpg") || low.ends_with(".mpeg") || low.ends_with(".mov");
}

std::string extractVideoFromBgChanges(std::string_view bgChanges) {
    std::size_t pos = 0;
    while (pos < bgChanges.size()) {
        const std::size_t comma = bgChanges.find(',', pos);
        const std::string_view entry =
            comma == std::string_view::npos ? bgChanges.substr(pos) : bgChanges.substr(pos, comma - pos);
        // Format: beat=filename=rate=crossfade=...
        const std::size_t eq1 = entry.find('=');
        if (eq1 != std::string_view::npos) {
            const std::size_t eq2 = entry.find('=', eq1 + 1);
            const std::string_view filePart =
                eq2 == std::string_view::npos ? entry.substr(eq1 + 1) : entry.substr(eq1 + 1, eq2 - eq1 - 1);
            const std::string clean(text::trim(filePart));
            if (!clean.empty() && isVideoFilename(clean)) {
                return clean;
            }
        }
        if (comma == std::string_view::npos) {
            break;
        }
        pos = comma + 1;
    }
    return {};
}

bool isAudioFilenameExt(std::string_view ext) {
    const std::string low = text::toLowerAscii(ext);
    return low == ".ogg" || low == ".mp3" || low == ".wav" || low == ".flac" || low == ".m4a" ||
           low == ".opus";
}

} // namespace

Result<Chart> parseStepManiaText(std::string_view input) {
    const std::string cleaned = stripComments(text::stripUtf8Bom(input));

    Chart chart;
    chart.format = ChartFormat::StepMania;

    std::string titleRaw;
    std::string subtitleRaw;
    std::string titleTranslit;
    std::string artistRaw;
    std::string artistTranslit;
    std::string jacket;
    std::string banner;
    bool inNotesSection = false;
    bool sawAnyTag = false;

    std::size_t pos = 0;
    while (pos < cleaned.size()) {
        const std::size_t hash = cleaned.find('#', pos);
        if (hash == std::string::npos) {
            break;
        }
        const std::size_t colon = cleaned.find(':', hash + 1);
        if (colon == std::string::npos) {
            break;
        }
        // Find terminating unescaped semicolon.
        std::size_t semi = colon + 1;
        while (semi < cleaned.size()) {
            if (cleaned[semi] == '\\' && semi + 1 < cleaned.size()) {
                semi += 2;
                continue;
            }
            if (cleaned[semi] == ';') {
                break;
            }
            ++semi;
        }
        if (semi >= cleaned.size()) {
            break;
        }

        const std::string key =
            text::toLowerAscii(text::trim(std::string_view(cleaned).substr(hash + 1, colon - hash - 1)));
        const std::string_view valRaw = std::string_view(cleaned).substr(colon + 1, semi - colon - 1);
        pos = semi + 1;
        sawAnyTag = true;

        if (key == "notes" || key == "notedata") {
            inNotesSection = true;
            continue;
        }
        if (inNotesSection) {
            // In .ssc files, step artist is often recorded per chart under #NOTEDATA -> #CREDIT.
            if (key == "credit" && chart.creator.empty()) {
                chart.creator = unescapeSmValue(valRaw);
            } else if (key == "bpms" && chart.mainBpm <= 0.0) {
                chart.mainBpm = parsePrimaryBpm(valRaw);
            }
            continue;
        }

        if (key == "title") {
            titleRaw = unescapeSmValue(valRaw);
        } else if (key == "subtitle") {
            subtitleRaw = unescapeSmValue(valRaw);
        } else if (key == "titletranslit") {
            titleTranslit = unescapeSmValue(valRaw);
        } else if (key == "artist") {
            artistRaw = unescapeSmValue(valRaw);
        } else if (key == "artisttranslit") {
            artistTranslit = unescapeSmValue(valRaw);
        } else if (key == "credit") {
            if (chart.creator.empty()) {
                chart.creator = unescapeSmValue(valRaw);
            }
        } else if (key == "music") {
            chart.audioFile = unescapeSmValue(valRaw);
        } else if (key == "background") {
            chart.background = unescapeSmValue(valRaw);
        } else if (key == "jacket") {
            jacket = unescapeSmValue(valRaw);
        } else if (key == "banner") {
            banner = unescapeSmValue(valRaw);
        } else if (key == "bgchanges" || key == "animations") {
            if (chart.video.empty()) {
                chart.video = extractVideoFromBgChanges(valRaw);
            }
        } else if (key == "bpms") {
            chart.mainBpm = parsePrimaryBpm(valRaw);
        } else if (key == "samplestart") {
            if (const auto sec = text::parseDouble(text::trim(valRaw)); sec && *sec >= 0.0) {
                chart.previewTimeMs = static_cast<std::int32_t>(std::lround(*sec * 1000.0));
            }
        } else if (key == "genre") {
            chart.tags = unescapeSmValue(valRaw);
        }
    }

    if (!sawAnyTag) {
        return makeError(ErrorCode::Corrupt, "not a StepMania .sm/.ssc file");
    }

    if (!subtitleRaw.empty() && !titleRaw.empty() && titleRaw.find(subtitleRaw) == std::string::npos) {
        titleRaw += " " + subtitleRaw;
    }
    if (!titleTranslit.empty() && titleTranslit != titleRaw) {
        chart.title = std::move(titleTranslit);
        chart.titleUnicode = std::move(titleRaw);
    } else {
        chart.title = std::move(titleRaw);
    }

    if (!artistTranslit.empty() && artistTranslit != artistRaw) {
        chart.artist = std::move(artistTranslit);
        chart.artistUnicode = std::move(artistRaw);
    } else {
        chart.artist = std::move(artistRaw);
    }

    if (chart.background.empty()) {
        chart.background = !jacket.empty() ? std::move(jacket) : std::move(banner);
    }

    return chart;
}

Result<Chart> parseStepManiaFile(const std::filesystem::path& path) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec) {
        return makeError(ErrorCode::NotFound, "cannot stat StepMania file");
    }
    if (size == 0 || size > kMaxStepManiaBytes) {
        return makeError(ErrorCode::Corrupt, "StepMania file size out of range");
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return makeError(ErrorCode::IoError, "cannot open StepMania file");
    }
    std::string content(static_cast<std::size_t>(size), '\0');
    in.read(content.data(), static_cast<std::streamsize>(size));
    auto parsed = parseStepManiaText(content);
    if (!parsed) {
        return parsed;
    }
    parsed->file = path;
    if (parsed->audioFile.empty()) {
        // StepMania allows omitting #MUSIC: when an audio file sits next to the chart.
        const std::filesystem::path dir = path.parent_path();
        std::error_code dirEc;
        for (const auto& entry : std::filesystem::directory_iterator(dir, dirEc)) {
            if (!entry.is_regular_file(dirEc)) {
                continue;
            }
            if (isAudioFilenameExt(text::toUtf8(entry.path().extension()))) {
                parsed->audioFile = text::toUtf8(entry.path().filename());
                break;
            }
        }
    }
    if (parsed->audioFile.empty()) {
        return makeError(ErrorCode::Corrupt, "StepMania chart has no audio file");
    }
    return parsed;
}

} // namespace opus::sources
