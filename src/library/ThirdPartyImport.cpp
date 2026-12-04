// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/library/ThirdPartyImport.h"

#include "opus/library/M3uPlaylist.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>

namespace opus::library {

namespace {

std::string_view stripBom(std::string_view s) {
    if (s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xEF &&
        static_cast<unsigned char>(s[1]) == 0xBB && static_cast<unsigned char>(s[2]) == 0xBF) {
        s.remove_prefix(3);
    }
    return s;
}

std::string_view trimAscii(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())) != 0) {
        s.remove_prefix(1);
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())) != 0) {
        s.remove_suffix(1);
    }
    return s;
}

std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char ch : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return out;
}

bool startsWithIgnoreCase(std::string_view s, std::string_view prefix) {
    if (s.size() < prefix.size()) {
        return false;
    }
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(s[i])) !=
            std::tolower(static_cast<unsigned char>(prefix[i]))) {
            return false;
        }
    }
    return true;
}

int hexVal(char c) {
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

std::string percentDecode(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            const int hi = hexVal(s[i + 1]);
            const int lo = hexVal(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

void appendUtf8CodePoint(std::string& out, std::uint32_t cp) {
    if (cp == 0 || cp > 0x10FFFFu) {
        return;
    }
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

std::string decodeXmlEntities(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '&') {
            const std::size_t semi = s.find(';', i + 1);
            if (semi != std::string_view::npos && semi - i <= 12) {
                const std::string_view ent = s.substr(i + 1, semi - i - 1);
                if (ent == "amp") {
                    out.push_back('&');
                    i = semi;
                    continue;
                }
                if (ent == "lt") {
                    out.push_back('<');
                    i = semi;
                    continue;
                }
                if (ent == "gt") {
                    out.push_back('>');
                    i = semi;
                    continue;
                }
                if (ent == "quot") {
                    out.push_back('"');
                    i = semi;
                    continue;
                }
                if (ent == "apos") {
                    out.push_back('\'');
                    i = semi;
                    continue;
                }
                if (ent.size() >= 2 && ent[0] == '#') {
                    std::uint32_t cp = 0;
                    int base = 10;
                    std::string_view digits = ent.substr(1);
                    if (!digits.empty() && (digits[0] == 'x' || digits[0] == 'X')) {
                        base = 16;
                        digits.remove_prefix(1);
                    }
                    const auto res = std::from_chars(digits.data(), digits.data() + digits.size(), cp, base);
                    if (res.ec == std::errc{} && res.ptr == digits.data() + digits.size()) {
                        appendUtf8CodePoint(out, cp);
                        i = semi;
                        continue;
                    }
                }
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

std::filesystem::path pathFromUtf8(std::string_view utf8) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

/// Minimal token cursor over XML tags and text for plist / XSPF parsing.
struct XmlCursor {
    std::string_view src;
    std::size_t pos = 0;

    bool skipToNextTag() {
        while (pos < src.size()) {
            const std::size_t lt = src.find('<', pos);
            if (lt == std::string_view::npos) {
                pos = src.size();
                return false;
            }
            pos = lt;
            if (src.substr(pos, 4) == "<!--") {
                const std::size_t end = src.find("-->", pos + 4);
                pos = end == std::string_view::npos ? src.size() : end + 3;
                continue;
            }
            if (src.substr(pos, 2) == "<?" || src.substr(pos, 2) == "<!") {
                const std::size_t end = src.find('>', pos + 2);
                pos = end == std::string_view::npos ? src.size() : end + 1;
                continue;
            }
            return true;
        }
        return false;
    }

    struct Tag {
        std::string_view name;
        bool closing = false;
        bool selfClosing = false;
    };

    bool readTag(Tag& out) {
        if (!skipToNextTag()) {
            return false;
        }
        const std::size_t gt = src.find('>', pos + 1);
        if (gt == std::string_view::npos) {
            pos = src.size();
            return false;
        }
        std::string_view inner = trimAscii(src.substr(pos + 1, gt - pos - 1));
        pos = gt + 1;
        out = {};
        if (!inner.empty() && inner.front() == '/') {
            out.closing = true;
            inner.remove_prefix(1);
            inner = trimAscii(inner);
        }
        if (!inner.empty() && inner.back() == '/') {
            out.selfClosing = true;
            inner.remove_suffix(1);
            inner = trimAscii(inner);
        }
        std::size_t nameEnd = 0;
        while (nameEnd < inner.size() && std::isspace(static_cast<unsigned char>(inner[nameEnd])) == 0) {
            ++nameEnd;
        }
        out.name = inner.substr(0, nameEnd);
        // Strip optional XML namespace prefix (e.g. "xspf:location" -> "location").
        if (const std::size_t colon = out.name.find(':'); colon != std::string_view::npos) {
            out.name.remove_prefix(colon + 1);
        }
        return !out.name.empty();
    }

    std::string readElementText(std::string_view expectedClosing) {
        const std::size_t start = pos;
        const std::size_t lt = src.find('<', pos);
        if (lt == std::string_view::npos) {
            pos = src.size();
            return decodeXmlEntities(src.substr(start));
        }
        std::string text = decodeXmlEntities(src.substr(start, lt - start));
        pos = lt;
        Tag closeTag;
        if (readTag(closeTag) && closeTag.closing && closeTag.name == expectedClosing) {
            return text;
        }
        return text;
    }

    /// Skips the current element's children until its matching closing tag.
    void skipContainer(std::string_view tagName) {
        int depth = 1;
        Tag t;
        while (depth > 0 && readTag(t)) {
            if (t.selfClosing) {
                continue;
            }
            if (t.name == tagName) {
                depth += t.closing ? -1 : 1;
            }
        }
    }
};

void skipPlistValue(XmlCursor& cur) {
    XmlCursor::Tag t;
    if (!cur.readTag(t)) {
        return;
    }
    if (t.closing || t.selfClosing) {
        return;
    }
    if (t.name == "dict" || t.name == "array") {
        cur.skipContainer(t.name);
        return;
    }
    (void)cur.readElementText(t.name);
}

int parseIntStrict(std::string_view s) {
    s = trimAscii(s);
    int v = 0;
    const auto res = std::from_chars(s.data(), s.data() + s.size(), v);
    return res.ec == std::errc{} ? v : 0;
}

int itunesRatingToStars(int rating0To100) {
    if (rating0To100 <= 0) {
        return 0;
    }
    const int stars = static_cast<int>(std::lround(std::clamp(rating0To100, 1, 100) / 20.0));
    return std::clamp(stars, 1, 5);
}

bool isSystemItunesPlaylistName(std::string_view name) {
    const std::string lower = toLowerAscii(trimAscii(name));
    return lower.empty() || lower == "library" || lower == "music" || lower == "downloaded" ||
           lower == "movies" || lower == "tv shows" || lower == "podcasts" || lower == "audiobooks" ||
           lower == "genius";
}

} // namespace

std::filesystem::path decodeFileLocation(std::string_view rawLocation, const std::filesystem::path& baseDir) {
    std::string_view loc = trimAscii(rawLocation);
    if (loc.empty()) {
        return {};
    }
    // Skip remote streaming URLs (radio / web streams).
    if (startsWithIgnoreCase(loc, "http://") || startsWithIgnoreCase(loc, "https://") ||
        startsWithIgnoreCase(loc, "ftp://") || startsWithIgnoreCase(loc, "rtsp://")) {
        return {};
    }

    std::string decoded;
    if (startsWithIgnoreCase(loc, "file://")) {
        loc.remove_prefix(7);
        if (startsWithIgnoreCase(loc, "localhost/")) {
            loc.remove_prefix(9); // keep leading '/'
        }
        // Strip leading slash before Windows drive letter: "/D:/Music/..." -> "D:/Music/..."
        if (loc.size() >= 3 && loc[0] == '/' && std::isalpha(static_cast<unsigned char>(loc[1])) != 0 &&
            (loc[2] == ':' ||
             (loc.size() >= 5 && loc[2] == '%' && loc[3] == '3' && (loc[4] == 'A' || loc[4] == 'a')))) {
            loc.remove_prefix(1);
        } else if (!loc.empty() && loc[0] != '/') {
            // UNC path: file://server/share/file.flac -> //server/share/file.flac
            decoded = "//";
        }
        decoded += percentDecode(loc);
    } else {
        decoded = std::string(loc);
    }

    std::filesystem::path p = pathFromUtf8(decoded);
    if (p.empty()) {
        return {};
    }
    if (p.is_relative() && !baseDir.empty()) {
        p = baseDir / p;
    }
    return p.lexically_normal();
}

ThirdPartyImportResult parseItunesLibraryXml(std::string_view content) {
    ThirdPartyImportResult result;
    content = stripBom(content);
    if (content.find("<plist") == std::string_view::npos) {
        return result;
    }

    XmlCursor cur{content, 0};
    XmlCursor::Tag t;
    // Advance to the root <dict> inside <plist>.
    bool inRootDict = false;
    while (cur.readTag(t)) {
        if (!t.closing && !t.selfClosing && t.name == "dict") {
            inRootDict = true;
            break;
        }
    }
    if (!inRootDict) {
        return result;
    }

    result.format = "itunes-xml";
    std::unordered_map<int, std::filesystem::path> trackPathsById;

    while (cur.readTag(t)) {
        if (t.closing && t.name == "dict") {
            break;
        }
        if (t.closing || t.selfClosing || t.name != "key") {
            continue;
        }
        const std::string topKey = cur.readElementText("key");

        if (topKey == "Tracks") {
            XmlCursor::Tag tracksDict;
            if (!cur.readTag(tracksDict) || tracksDict.closing || tracksDict.selfClosing ||
                tracksDict.name != "dict") {
                continue;
            }
            while (cur.readTag(t)) {
                if (t.closing && t.name == "dict") {
                    break;
                }
                if (t.closing || t.selfClosing || t.name != "key") {
                    continue;
                }
                const int mapTrackId = parseIntStrict(cur.readElementText("key"));
                XmlCursor::Tag itemTag;
                if (!cur.readTag(itemTag) || itemTag.closing || itemTag.selfClosing ||
                    itemTag.name != "dict") {
                    continue;
                }
                int trackId = mapTrackId;
                std::string location;
                int rawRating = 0;
                bool ratingComputed = false;
                bool loved = false;
                int playCount = 0;
                bool isPodcast = false;

                while (cur.readTag(t)) {
                    if (t.closing && t.name == "dict") {
                        break;
                    }
                    if (t.closing || t.selfClosing || t.name != "key") {
                        continue;
                    }
                    const std::string field = cur.readElementText("key");
                    XmlCursor::Tag valTag;
                    if (!cur.readTag(valTag)) {
                        break;
                    }
                    if (valTag.selfClosing) {
                        if (field == "Loved" && valTag.name == "true") {
                            loved = true;
                        } else if (field == "Rating Computed" && valTag.name == "true") {
                            ratingComputed = true;
                        } else if (field == "Podcast" && valTag.name == "true") {
                            isPodcast = true;
                        }
                        continue;
                    }
                    if (valTag.name == "dict" || valTag.name == "array") {
                        cur.skipContainer(valTag.name);
                        continue;
                    }
                    const std::string valText = cur.readElementText(valTag.name);
                    if (field == "Track ID") {
                        trackId = parseIntStrict(valText);
                    } else if (field == "Location") {
                        location = valText;
                    } else if (field == "Rating") {
                        rawRating = parseIntStrict(valText);
                    } else if (field == "Play Count") {
                        playCount = std::max(0, parseIntStrict(valText));
                    }
                }

                if (isPodcast || location.empty()) {
                    continue;
                }
                const std::filesystem::path decoded = decodeFileLocation(location);
                if (decoded.empty()) {
                    continue;
                }
                if (trackId > 0) {
                    trackPathsById[trackId] = decoded;
                }
                const int stars = ratingComputed ? 0 : itunesRatingToStars(rawRating);
                if (stars > 0 || loved || playCount > 0) {
                    result.tracks.push_back({decoded, stars, loved, playCount});
                }
            }
        } else if (topKey == "Playlists") {
            XmlCursor::Tag plArray;
            if (!cur.readTag(plArray) || plArray.closing || plArray.selfClosing || plArray.name != "array") {
                continue;
            }
            while (cur.readTag(t)) {
                if (t.closing && t.name == "array") {
                    break;
                }
                if (t.closing || t.selfClosing || t.name != "dict") {
                    continue;
                }
                std::string name;
                bool skipPlaylist = false;
                std::vector<int> itemIds;

                while (cur.readTag(t)) {
                    if (t.closing && t.name == "dict") {
                        break;
                    }
                    if (t.closing || t.selfClosing || t.name != "key") {
                        continue;
                    }
                    const std::string field = cur.readElementText("key");
                    if (field == "Playlist Items") {
                        XmlCursor::Tag itemsArr;
                        if (!cur.readTag(itemsArr) || itemsArr.closing || itemsArr.selfClosing ||
                            itemsArr.name != "array") {
                            continue;
                        }
                        while (cur.readTag(t)) {
                            if (t.closing && t.name == "array") {
                                break;
                            }
                            if (t.closing || t.selfClosing || t.name != "dict") {
                                continue;
                            }
                            while (cur.readTag(t)) {
                                if (t.closing && t.name == "dict") {
                                    break;
                                }
                                if (t.closing || t.selfClosing || t.name != "key") {
                                    continue;
                                }
                                const std::string itemField = cur.readElementText("key");
                                XmlCursor::Tag idVal;
                                if (!cur.readTag(idVal)) {
                                    break;
                                }
                                if (!idVal.selfClosing && idVal.name != "dict" && idVal.name != "array") {
                                    const std::string idStr = cur.readElementText(idVal.name);
                                    if (itemField == "Track ID") {
                                        const int id = parseIntStrict(idStr);
                                        if (id > 0) {
                                            itemIds.push_back(id);
                                        }
                                    }
                                } else if (idVal.name == "dict" || idVal.name == "array") {
                                    cur.skipContainer(idVal.name);
                                }
                            }
                        }
                        continue;
                    }

                    XmlCursor::Tag valTag;
                    if (!cur.readTag(valTag)) {
                        break;
                    }
                    if (valTag.selfClosing) {
                        if ((field == "Master" || field == "Folder") && valTag.name == "true") {
                            skipPlaylist = true;
                        }
                        continue;
                    }
                    if (valTag.name == "dict" || valTag.name == "array") {
                        cur.skipContainer(valTag.name);
                        continue;
                    }
                    const std::string valText = cur.readElementText(valTag.name);
                    if (field == "Name") {
                        name = valText;
                    } else if (field == "Distinguished Kind" || field == "Smart Info") {
                        skipPlaylist = true;
                    }
                }

                if (skipPlaylist || isSystemItunesPlaylistName(name) || itemIds.empty()) {
                    continue;
                }
                ImportedPlaylist pl;
                pl.name = std::string(trimAscii(name));
                pl.tracks.reserve(itemIds.size());
                for (int id : itemIds) {
                    if (const auto it = trackPathsById.find(id); it != trackPathsById.end()) {
                        pl.tracks.push_back(it->second);
                    }
                }
                if (!pl.tracks.empty()) {
                    result.playlists.push_back(std::move(pl));
                }
            }
        } else {
            skipPlistValue(cur);
        }
    }

    return result;
}

ThirdPartyImportResult parseXspfPlaylist(std::string_view content, const std::filesystem::path& baseDir,
                                         std::string_view fallbackName) {
    ThirdPartyImportResult result;
    content = stripBom(content);
    if (content.find("<playlist") == std::string_view::npos &&
        content.find(":playlist") == std::string_view::npos) {
        return result;
    }

    result.format = "xspf";
    ImportedPlaylist pl;
    pl.name = std::string(trimAscii(fallbackName));

    XmlCursor cur{content, 0};
    XmlCursor::Tag t;
    bool inTrackList = false;
    bool inTrack = false;
    while (cur.readTag(t)) {
        if (t.selfClosing) {
            continue;
        }
        if (t.name == "trackList") {
            inTrackList = !t.closing;
            continue;
        }
        if (inTrackList && t.name == "track") {
            inTrack = !t.closing;
            continue;
        }
        if (t.closing) {
            continue;
        }
        if (!inTrackList && t.name == "title") {
            const std::string title = std::string(trimAscii(cur.readElementText("title")));
            if (!title.empty()) {
                pl.name = title;
            }
        } else if (inTrack && t.name == "location") {
            const std::string loc = cur.readElementText("location");
            const std::filesystem::path p = decodeFileLocation(loc, baseDir);
            if (!p.empty()) {
                pl.tracks.push_back(p);
            }
        }
    }

    if (pl.name.empty()) {
        pl.name = "Imported Playlist";
    }
    if (!pl.tracks.empty()) {
        result.playlists.push_back(std::move(pl));
    }
    return result;
}

ThirdPartyImportResult parsePlsPlaylist(std::string_view content, const std::filesystem::path& baseDir,
                                        std::string_view fallbackName) {
    ThirdPartyImportResult result;
    content = stripBom(content);

    struct NumberedFile {
        int index = 0;
        std::filesystem::path path;
    };
    std::vector<NumberedFile> entries;
    bool sawPlaylistSection = false;

    std::size_t pos = 0;
    while (pos < content.size()) {
        std::size_t end = content.find('\n', pos);
        if (end == std::string_view::npos) {
            end = content.size();
        }
        std::string_view line = content.substr(pos, end - pos);
        pos = end + 1;
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        line = trimAscii(line);
        if (line.empty() || line[0] == ';' || line[0] == '#') {
            continue;
        }
        if (line.front() == '[' && line.back() == ']') {
            if (startsWithIgnoreCase(line, "[playlist]")) {
                sawPlaylistSection = true;
            }
            continue;
        }
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos) {
            continue;
        }
        const std::string_view key = trimAscii(line.substr(0, eq));
        const std::string_view value = trimAscii(line.substr(eq + 1));
        if (startsWithIgnoreCase(key, "File") && key.size() > 4) {
            int idx = 0;
            const std::string_view numPart = key.substr(4);
            const auto res = std::from_chars(numPart.data(), numPart.data() + numPart.size(), idx);
            if (res.ec == std::errc{} && res.ptr == numPart.data() + numPart.size() && idx > 0) {
                const std::filesystem::path p = decodeFileLocation(value, baseDir);
                if (!p.empty()) {
                    entries.push_back({idx, p});
                }
            }
        }
    }

    if (!sawPlaylistSection && entries.empty()) {
        return result;
    }

    std::stable_sort(entries.begin(), entries.end(),
                     [](const NumberedFile& a, const NumberedFile& b) { return a.index < b.index; });
    result.format = "pls";
    ImportedPlaylist pl;
    pl.name = std::string(trimAscii(fallbackName));
    if (pl.name.empty()) {
        pl.name = "Imported Playlist";
    }
    pl.tracks.reserve(entries.size());
    for (NumberedFile& nf : entries) {
        pl.tracks.push_back(std::move(nf.path));
    }
    if (!pl.tracks.empty()) {
        result.playlists.push_back(std::move(pl));
    }
    return result;
}

ThirdPartyImportResult parseThirdPartyImport(std::string_view content,
                                             const std::filesystem::path& sourceFile) {
    const std::filesystem::path baseDir = sourceFile.parent_path();
    const std::u8string stemU8 = sourceFile.stem().u8string();
    const std::string fallbackName(reinterpret_cast<const char*>(stemU8.data()), stemU8.size());
    const std::u8string extU8 = sourceFile.extension().u8string();
    const std::string ext =
        toLowerAscii(std::string_view(reinterpret_cast<const char*>(extU8.data()), extU8.size()));

    if (ext == ".xspf") {
        return parseXspfPlaylist(content, baseDir, fallbackName);
    }
    if (ext == ".pls") {
        return parsePlsPlaylist(content, baseDir, fallbackName);
    }
    if (ext == ".xml") {
        auto itunes = parseItunesLibraryXml(content);
        if (!itunes.format.empty()) {
            return itunes;
        }
        return parseXspfPlaylist(content, baseDir, fallbackName);
    }
    if (ext == ".m3u" || ext == ".m3u8") {
        ThirdPartyImportResult res;
        res.format = "m3u";
        const auto m3u = parseM3u(content, baseDir);
        if (!m3u.empty()) {
            ImportedPlaylist pl;
            pl.name = fallbackName.empty() ? "Imported Playlist" : fallbackName;
            pl.tracks.reserve(m3u.size());
            for (const M3uEntry& e : m3u) {
                pl.tracks.push_back(e.path);
            }
            res.playlists.push_back(std::move(pl));
        }
        return res;
    }

    // Content sniffing fallback for extensionless files.
    const std::string_view clean = stripBom(content);
    if (clean.find("<plist") != std::string_view::npos) {
        return parseItunesLibraryXml(clean);
    }
    if (clean.find("<playlist") != std::string_view::npos) {
        return parseXspfPlaylist(clean, baseDir, fallbackName);
    }
    if (clean.find("[playlist]") != std::string_view::npos ||
        clean.find("[Playlist]") != std::string_view::npos) {
        return parsePlsPlaylist(clean, baseDir, fallbackName);
    }
    return {};
}

namespace {

std::string stripAudioExtSuffix(std::string_view name) {
    const std::size_t dot = name.rfind('.');
    if (dot == std::string_view::npos || dot == 0 || name.size() - dot > 6) {
        return std::string(name);
    }
    const std::string ext = toLowerAscii(name.substr(dot));
    static constexpr const char* kKnownExts[] = {".mp3", ".flac", ".wav", ".ogg", ".opus", ".m4a",
                                                 ".aac", ".wma",  ".ape", ".wv",  ".aiff", ".aif",
                                                 ".tta", ".mpc",  ".dsf", ".dff"};
    for (const char* k : kKnownExts) {
        if (ext == k) {
            return std::string(name.substr(0, dot));
        }
    }
    return std::string(name);
}

std::string_view stripLeadingIndexPrefix(std::string_view s) {
    s = trimAscii(s);
    std::size_t i = 0;
    while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i])) != 0) {
        ++i;
    }
    if (i > 0 && i <= 4 && i < s.size() && (s[i] == '.' || s[i] == ')' || s[i] == ']')) {
        ++i;
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '-')) {
            ++i;
        }
        return trimAscii(s.substr(i));
    }
    return s;
}

bool splitArtistTitlePair(std::string_view text, std::string& left, std::string& right) {
    // Prefer spaced dash separators so hyphenated words like "B-Side" stay intact.
    static constexpr std::string_view kSeps[] = {" - ", " — ", " – ", " ― ", "\t"};
    for (const std::string_view sep : kSeps) {
        const std::size_t pos = text.find(sep);
        if (pos != std::string_view::npos && pos > 0 && pos + sep.size() < text.size()) {
            left = std::string(trimAscii(text.substr(0, pos)));
            right = std::string(trimAscii(text.substr(pos + sep.size())));
            if (!left.empty() && !right.empty()) {
                return true;
            }
        }
    }
    // Fallback for unspaced em-dash or single hyphen.
    static constexpr std::string_view kTightSeps[] = {"—", "–", "-"};
    for (const std::string_view sep : kTightSeps) {
        const std::size_t pos = text.find(sep);
        if (pos != std::string_view::npos && pos >= 2 && pos + sep.size() + 2 <= text.size()) {
            left = std::string(trimAscii(text.substr(0, pos)));
            right = std::string(trimAscii(text.substr(pos + sep.size())));
            if (!left.empty() && !right.empty()) {
                return true;
            }
        }
    }
    return false;
}

std::string extractXmlAttr(std::string_view tag, std::string_view attrName) {
    const std::string needle = std::string(attrName) + "=";
    std::size_t pos = tag.find(needle);
    if (pos == std::string_view::npos) {
        return {};
    }
    pos += needle.size();
    if (pos >= tag.size() || (tag[pos] != '"' && tag[pos] != '\'')) {
        return {};
    }
    const char quote = tag[pos++];
    const std::size_t end = tag.find(quote, pos);
    if (end == std::string_view::npos) {
        return {};
    }
    return decodeXmlEntities(tag.substr(pos, end - pos));
}

std::string extractXmlTagText(std::string_view block, std::string_view tagName) {
    const std::string openTag = "<" + std::string(tagName) + ">";
    const std::string closeTag = "</" + std::string(tagName) + ">";
    const std::size_t start = block.find(openTag);
    if (start == std::string_view::npos) {
        return {};
    }
    const std::size_t valStart = start + openTag.size();
    const std::size_t end = block.find(closeTag, valStart);
    if (end == std::string_view::npos) {
        return {};
    }
    return std::string(trimAscii(decodeXmlEntities(block.substr(valStart, end - valStart))));
}

} // namespace

ParsedTracklist parseKglPlaylist(std::string_view content, std::string_view fallbackName) {
    ParsedTracklist out;
    out.name = fallbackName.empty() ? "Imported Playlist" : std::string(fallbackName);
    const std::string_view clean = stripBom(content);
    if (const std::size_t listStart = clean.find("<List"); listStart != std::string_view::npos) {
        if (const std::size_t listEnd = clean.find('>', listStart); listEnd != std::string_view::npos) {
            const std::string listName =
                extractXmlAttr(clean.substr(listStart, listEnd - listStart + 1), "ListName");
            if (!listName.empty()) {
                out.name = listName;
            }
        }
    }

    std::size_t pos = 0;
    while (pos < clean.size()) {
        const std::size_t fileOpen = clean.find("<File>", pos);
        if (fileOpen == std::string_view::npos) {
            break;
        }
        const std::size_t fileClose = clean.find("</File>", fileOpen + 6);
        if (fileClose == std::string_view::npos) {
            break;
        }
        const std::string_view block = clean.substr(fileOpen + 6, fileClose - (fileOpen + 6));
        pos = fileClose + 7;

        const std::string rawFileName = extractXmlTagText(block, "FileName");
        if (rawFileName.empty()) {
            continue;
        }
        const std::string base = stripAudioExtSuffix(rawFileName);
        ImportedTrackHint hint;
        hint.rawLine = base;
        std::string left;
        std::string right;
        if (splitArtistTitlePair(base, left, right)) {
            hint.artist = std::move(left);
            hint.title = std::move(right);
            hint.ambiguousOrder = true;
        } else {
            hint.title = base;
        }
        const std::string durStr = extractXmlTagText(block, "Duration");
        if (!durStr.empty()) {
            try {
                const double ms = std::stod(durStr);
                if (ms > 1000.0 && ms < 36000000.0) {
                    hint.durationSeconds = ms / 1000.0;
                }
            } catch (...) {
            }
        }
        if (!hint.title.empty()) {
            out.tracks.push_back(std::move(hint));
        }
    }
    return out;
}

ParsedTracklist parsePlainTextTracklist(std::string_view content, std::string_view fallbackName) {
    ParsedTracklist out;
    out.name = fallbackName.empty() ? "Imported Playlist" : std::string(fallbackName);
    const std::string_view clean = stripBom(content);
    std::size_t pos = 0;
    while (pos < clean.size()) {
        std::size_t eol = clean.find('\n', pos);
        if (eol == std::string_view::npos) {
            eol = clean.size();
        }
        std::string_view line = clean.substr(pos, eol - pos);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        pos = eol + 1;
        line = trimAscii(line);
        if (line.empty() || line[0] == '#') {
            continue;
        }
        line = stripLeadingIndexPrefix(line);
        if (line.empty()) {
            continue;
        }
        const std::string base = stripAudioExtSuffix(line);
        ImportedTrackHint hint;
        hint.rawLine = base;
        std::string left;
        std::string right;
        if (splitArtistTitlePair(base, left, right)) {
            hint.title = std::move(left);
            hint.artist = std::move(right);
            hint.ambiguousOrder = true;
        } else {
            hint.title = base;
        }
        if (!hint.title.empty()) {
            out.tracks.push_back(std::move(hint));
        }
    }
    return out;
}

} // namespace opus::library
