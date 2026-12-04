// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/library/M3uPlaylist.h"

#include <charconv>
#include <cmath>
#include <cstdint>
#include <sstream>

namespace opus::library {

namespace {

std::string_view trimView(std::string_view sv) {
    while (!sv.empty() &&
           (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1);
    }
    return sv;
}

int hexValue(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return 10 + (c - 'a');
    }
    if (c >= 'A' && c <= 'F') {
        return 10 + (c - 'A');
    }
    return -1;
}

std::string percentDecode(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (std::size_t i = 0; i < sv.size(); ++i) {
        if (sv[i] == '%' && i + 2 < sv.size()) {
            const int hi = hexValue(sv[i + 1]);
            const int lo = hexValue(sv[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(sv[i]);
    }
    return out;
}

std::filesystem::path decodeEntryPath(std::string_view line, const std::filesystem::path& baseDirectory) {
    std::string raw;
    if (line.size() >= 7 && (line.substr(0, 7) == "file://" || line.substr(0, 7) == "FILE://")) {
        std::string_view rest = line.substr(7);
        // Strip leading "/C:/..." slash on Windows file:///C:/... URIs.
        if (rest.size() >= 3 && rest[0] == '/' && rest[2] == ':') {
            rest.remove_prefix(1);
        } else if (rest.size() >= 9 &&
                   (rest.substr(0, 9) == "localhost" || rest.substr(0, 9) == "LOCALHOST")) {
            rest.remove_prefix(9);
            if (rest.size() >= 3 && rest[0] == '/' && rest[2] == ':') {
                rest.remove_prefix(1);
            }
        }
        raw = percentDecode(rest);
    } else {
        raw.assign(line);
    }

    const std::u8string u8(reinterpret_cast<const char8_t*>(raw.data()), raw.size());
    std::filesystem::path p(u8);
    if (!baseDirectory.empty() && p.is_relative()) {
        p = (baseDirectory / p).lexically_normal();
    } else {
        p = p.lexically_normal();
    }
    return p;
}

std::string sanitizeExtInf(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (char c : text) {
        if (c == '\r' || c == '\n') {
            out.push_back(' ');
        } else {
            out.push_back(c);
        }
    }
    return out;
}

} // namespace

std::vector<M3uEntry> parseM3u(std::string_view text, const std::filesystem::path& baseDirectory) {
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) {
        text.remove_prefix(3);
    }

    std::vector<M3uEntry> entries;
    double pendingDuration = -1.0;
    std::string pendingArtist;
    std::string pendingTitle;

    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t nl = text.find('\n', pos);
        const std::string_view rawLine =
            (nl == std::string_view::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
        pos = (nl == std::string_view::npos) ? text.size() : nl + 1;

        const std::string_view line = trimView(rawLine);
        if (line.empty()) {
            continue;
        }
        if (line.front() == '#') {
            if (line.size() >= 8 && line.substr(0, 8) == "#EXTINF:") {
                const std::string_view rest = line.substr(8);
                const std::size_t comma = rest.find(',');
                const std::string_view durPart =
                    trimView(comma == std::string_view::npos ? rest : rest.substr(0, comma));
                double parsedDur = -1.0;
                if (!durPart.empty()) {
                    const auto res =
                        std::from_chars(durPart.data(), durPart.data() + durPart.size(), parsedDur);
                    if (res.ec == std::errc{}) {
                        pendingDuration = parsedDur;
                    }
                }
                pendingArtist.clear();
                pendingTitle.clear();
                if (comma != std::string_view::npos) {
                    const std::string_view label = trimView(rest.substr(comma + 1));
                    const std::size_t sep = label.find(" - ");
                    if (sep != std::string_view::npos) {
                        pendingArtist = std::string(trimView(label.substr(0, sep)));
                        pendingTitle = std::string(trimView(label.substr(sep + 3)));
                    } else {
                        pendingTitle = std::string(label);
                    }
                }
            }
            continue;
        }

        // Skip remote HTTP(S) streams; Opus is a local music player.
        if (line.size() >= 7 && (line.substr(0, 7) == "http://" || line.substr(0, 8) == "https://")) {
            pendingDuration = -1.0;
            pendingArtist.clear();
            pendingTitle.clear();
            continue;
        }

        M3uEntry entry;
        entry.path = decodeEntryPath(line, baseDirectory);
        entry.durationSeconds = pendingDuration;
        entry.artist = std::move(pendingArtist);
        entry.title = std::move(pendingTitle);
        entries.push_back(std::move(entry));

        pendingDuration = -1.0;
        pendingArtist.clear();
        pendingTitle.clear();
    }
    return entries;
}

std::string serializeM3u8(const std::vector<M3uEntry>& entries) {
    std::ostringstream out;
    out << "#EXTM3U\n";
    for (const M3uEntry& e : entries) {
        if (e.path.empty()) {
            continue;
        }
        const long long dur =
            (e.durationSeconds > 0.0) ? static_cast<long long>(std::llround(e.durationSeconds)) : -1;
        const std::string artist = sanitizeExtInf(e.artist);
        const std::string title = sanitizeExtInf(e.title);
        if (!artist.empty() || !title.empty() || dur >= 0) {
            out << "#EXTINF:" << dur << ',';
            if (!artist.empty() && !title.empty()) {
                out << artist << " - " << title;
            } else if (!title.empty()) {
                out << title;
            } else {
                const auto stem = e.path.stem().u8string();
                out << std::string(reinterpret_cast<const char*>(stem.data()), stem.size());
            }
            out << '\n';
        }
        const auto u8 = e.path.generic_u8string();
        out << std::string(reinterpret_cast<const char*>(u8.data()), u8.size()) << '\n';
    }
    return out.str();
}

namespace {

std::string xmlEscape(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 8);
    for (char c : text) {
        switch (c) {
        case '&':
            out += "&amp;";
            break;
        case '<':
            out += "&lt;";
            break;
        case '>':
            out += "&gt;";
            break;
        case '"':
            out += "&quot;";
            break;
        case '\'':
            out += "&apos;";
            break;
        default:
            out.push_back(c);
            break;
        }
    }
    return out;
}

std::string toFileUri(const std::filesystem::path& path) {
    const auto u8 = path.generic_u8string();
    const std::string raw(reinterpret_cast<const char*>(u8.data()), u8.size());
    std::string uri = (!raw.empty() && raw.front() == '/') ? "file://" : "file:///";
    uri.reserve(uri.size() + raw.size() + 16);
    static constexpr char kHex[] = "0123456789ABCDEF";
    for (unsigned char c : raw) {
        if (c == ' ' || c == '#' || c == '%' || c == '?' || c == '[' || c == ']' || c < 0x20) {
            uri.push_back('%');
            uri.push_back(kHex[(c >> 4) & 0xF]);
            uri.push_back(kHex[c & 0xF]);
        } else {
            uri.push_back(static_cast<char>(c));
        }
    }
    return uri;
}

std::string formatMinSec(double seconds) {
    if (seconds <= 0.0) {
        return {};
    }
    const long long total = static_cast<long long>(std::llround(seconds));
    const long long mins = total / 60;
    const long long secs = total % 60;
    std::ostringstream os;
    os << mins << ':' << (secs < 10 ? "0" : "") << secs;
    return os.str();
}

} // namespace

std::string serializeXspf(std::string_view title, const std::vector<M3uEntry>& entries) {
    std::ostringstream out;
    out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        << "<playlist version=\"1\" xmlns=\"http://xspf.org/ns/0/\">\n";
    if (!title.empty()) {
        out << "  <title>" << xmlEscape(title) << "</title>\n";
    }
    out << "  <trackList>\n";
    for (const M3uEntry& e : entries) {
        if (e.path.empty()) {
            continue;
        }
        out << "    <track>\n";
        out << "      <location>" << xmlEscape(toFileUri(e.path)) << "</location>\n";
        std::string trackTitle = e.title;
        if (trackTitle.empty()) {
            const auto stem = e.path.stem().u8string();
            trackTitle.assign(reinterpret_cast<const char*>(stem.data()), stem.size());
        }
        if (!trackTitle.empty()) {
            out << "      <title>" << xmlEscape(trackTitle) << "</title>\n";
        }
        if (!e.artist.empty()) {
            out << "      <creator>" << xmlEscape(e.artist) << "</creator>\n";
        }
        if (e.durationSeconds > 0.0) {
            out << "      <duration>" << static_cast<long long>(std::llround(e.durationSeconds * 1000.0))
                << "</duration>\n";
        }
        out << "    </track>\n";
    }
    out << "  </trackList>\n"
        << "</playlist>\n";
    return out.str();
}

std::string formatTracklistMarkdown(std::string_view title, const std::vector<M3uEntry>& entries) {
    double totalSec = 0.0;
    std::size_t count = 0;
    for (const M3uEntry& e : entries) {
        if (!e.path.empty() || !e.title.empty()) {
            ++count;
            if (e.durationSeconds > 0.0) {
                totalSec += e.durationSeconds;
            }
        }
    }
    std::ostringstream out;
    out << "# " << (title.empty() ? "Tracklist" : title) << " (" << count
        << (count == 1 ? " track" : " tracks");
    if (totalSec > 0.0) {
        const long long totalMin = static_cast<long long>(totalSec) / 60;
        const long long hrs = totalMin / 60;
        const long long mins = totalMin % 60;
        if (hrs > 0) {
            out << " · " << hrs << "h " << mins << "m";
        } else {
            out << " · " << std::max<long long>(1, totalMin) << " min";
        }
    }
    out << ")\n\n";

    std::size_t idx = 0;
    for (const M3uEntry& e : entries) {
        if (e.path.empty() && e.title.empty()) {
            continue;
        }
        ++idx;
        std::string trackTitle = e.title;
        if (trackTitle.empty()) {
            const auto stem = e.path.stem().u8string();
            trackTitle.assign(reinterpret_cast<const char*>(stem.data()), stem.size());
        }
        out << idx << ". **" << trackTitle << "**";
        if (!e.artist.empty()) {
            out << " — " << e.artist;
        }
        const std::string dur = formatMinSec(e.durationSeconds);
        if (!dur.empty()) {
            out << " `" << dur << "`";
        }
        out << '\n';
    }
    return out.str();
}

} // namespace opus::library
