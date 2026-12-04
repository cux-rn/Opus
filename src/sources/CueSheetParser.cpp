// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/sources/CueSheetParser.h"

#include "opus/sources/Text.h"

#include <charconv>
#include <fstream>
#include <sstream>

namespace opus::sources {

namespace {

std::string_view trimView(std::string_view s) {
    const auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) {
        return {};
    }
    const auto last = s.find_last_not_of(" \t\r\n");
    return s.substr(first, last - first + 1);
}

std::string unquote(std::string_view s) {
    s = trimView(s);
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') {
        s = s.substr(1, s.size() - 2);
    }
    return std::string(s);
}

/// Parses `FILE "album.flac" WAVE` -> `"album.flac"`.
std::string parseFileTarget(std::string_view rest) {
    rest = trimView(rest);
    if (rest.empty()) {
        return {};
    }
    if (rest.front() == '"') {
        const auto close = rest.find('"', 1);
        if (close != std::string_view::npos) {
            return std::string(rest.substr(1, close - 1));
        }
    }
    const auto space = rest.find_last_of(" \t");
    if (space != std::string_view::npos) {
        return std::string(trimView(rest.substr(0, space)));
    }
    return std::string(rest);
}

bool parseInt(std::string_view s, int& out) {
    s = trimView(s);
    if (s.empty()) {
        return false;
    }
    const auto* end = s.data() + s.size();
    const auto [ptr, ec] = std::from_chars(s.data(), end, out);
    return ec == std::errc{} && ptr == end;
}

/// Parses `mm:ss:ff` (75 CD frames per second) into seconds.
bool parseCueTimestamp(std::string_view s, double& outSeconds) {
    s = trimView(s);
    const auto c1 = s.find(':');
    if (c1 == std::string_view::npos) {
        return false;
    }
    const auto c2 = s.find(':', c1 + 1);
    if (c2 == std::string_view::npos) {
        return false;
    }
    int mm = 0;
    int ss = 0;
    int ff = 0;
    if (!parseInt(s.substr(0, c1), mm) || !parseInt(s.substr(c1 + 1, c2 - c1 - 1), ss) ||
        !parseInt(s.substr(c2 + 1), ff)) {
        return false;
    }
    if (mm < 0 || ss < 0 || ss >= 60 || ff < 0 || ff >= 75) {
        return false;
    }
    outSeconds = static_cast<double>(mm) * 60.0 + static_cast<double>(ss) + static_cast<double>(ff) / 75.0;
    return true;
}

std::pair<std::string, std::string_view> splitCommand(std::string_view line) {
    line = trimView(line);
    const auto sp = line.find_first_of(" \t");
    if (sp == std::string_view::npos) {
        return {text::toLowerAscii(line), {}};
    }
    return {text::toLowerAscii(line.substr(0, sp)), trimView(line.substr(sp + 1))};
}

} // namespace

Result<CueSheet> parseCueSheetText(std::string_view raw) {
    // Strip UTF-8 BOM if present.
    if (raw.size() >= 3 && static_cast<unsigned char>(raw[0]) == 0xEF &&
        static_cast<unsigned char>(raw[1]) == 0xBB && static_cast<unsigned char>(raw[2]) == 0xBF) {
        raw.remove_prefix(3);
    }

    CueSheet sheet;
    std::string currentFile;
    bool inTrack = false;

    std::size_t pos = 0;
    while (pos < raw.size()) {
        const auto nl = raw.find('\n', pos);
        const std::string_view line =
            trimView(nl == std::string_view::npos ? raw.substr(pos) : raw.substr(pos, nl - pos));
        pos = nl == std::string_view::npos ? raw.size() : nl + 1;
        if (line.empty()) {
            continue;
        }

        const auto [cmd, rest] = splitCommand(line);
        if (cmd == "rem") {
            const auto [sub, val] = splitCommand(rest);
            if (sub == "genre" && sheet.genre.empty()) {
                sheet.genre = unquote(val);
            } else if (sub == "date" && sheet.date.empty()) {
                sheet.date = unquote(val);
            }
        } else if (cmd == "file") {
            currentFile = parseFileTarget(rest);
        } else if (cmd == "track") {
            const auto [numStr, typeStr] = splitCommand(rest);
            int num = 0;
            if (parseInt(numStr, num) && text::toLowerAscii(typeStr) == "audio") {
                CueTrack track;
                track.number = num;
                track.file = currentFile;
                sheet.tracks.push_back(std::move(track));
                inTrack = true;
            } else {
                inTrack = false;
            }
        } else if (cmd == "title") {
            const std::string value = unquote(rest);
            if (inTrack && !sheet.tracks.empty()) {
                sheet.tracks.back().title = value;
            } else if (sheet.title.empty()) {
                sheet.title = value;
            }
        } else if (cmd == "performer") {
            const std::string value = unquote(rest);
            if (inTrack && !sheet.tracks.empty()) {
                sheet.tracks.back().performer = value;
            } else if (sheet.performer.empty()) {
                sheet.performer = value;
            }
        } else if (cmd == "index" && inTrack && !sheet.tracks.empty()) {
            const auto [idxStr, timeStr] = splitCommand(rest);
            int idxNum = -1;
            double secs = 0.0;
            if (parseInt(idxStr, idxNum) && parseCueTimestamp(timeStr, secs)) {
                if (idxNum == 0) {
                    sheet.tracks.back().pregapSeconds = secs;
                } else if (idxNum == 1) {
                    sheet.tracks.back().startSeconds = secs;
                }
            }
        }
    }

    if (sheet.tracks.empty()) {
        return makeError(ErrorCode::Corrupt, "CUE sheet contains no audio tracks");
    }

    // Fill track defaults and compute endSeconds for consecutive tracks sharing the same FILE.
    for (std::size_t i = 0; i < sheet.tracks.size(); ++i) {
        if (sheet.tracks[i].performer.empty()) {
            sheet.tracks[i].performer = sheet.performer;
        }
        if (i + 1 < sheet.tracks.size() && sheet.tracks[i].file == sheet.tracks[i + 1].file) {
            const double nextStart = sheet.tracks[i + 1].pregapSeconds >= 0.0
                                         ? sheet.tracks[i + 1].pregapSeconds
                                         : sheet.tracks[i + 1].startSeconds;
            if (nextStart >= sheet.tracks[i].startSeconds) {
                sheet.tracks[i].endSeconds = nextStart;
            }
        }
    }
    return sheet;
}

Result<CueSheet> parseCueSheetFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return makeError(ErrorCode::NotFound, "Could not open CUE file");
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    return parseCueSheetText(ss.str());
}

} // namespace opus::sources
