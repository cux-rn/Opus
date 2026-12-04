// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace opus::library {

/// Per-track metadata imported from a third-party music player (strictly read-only).
struct ImportedTrackMeta {
    std::filesystem::path path;
    int rating = 0; ///< 0 = unrated, 1..5 stars.
    bool loved = false;
    int playCount = 0;
};

/// Named playlist imported from a third-party music player or standard playlist format.
struct ImportedPlaylist {
    std::string name;
    std::vector<std::filesystem::path> tracks;
};

/// Unresolved track metadata hint from text/XML/plugin playlists, matched against local library entries.
struct ImportedTrackHint {
    std::string title;
    std::string artist;
    std::string album;
    double durationSeconds = 0.0;
    std::string rawLine;
    bool ambiguousOrder = false; ///< True for `"A - B"` plain text where artist/title order may be swapped.
};

/// Parsed tracklist of metadata hints (e.g. `.kgl` XML or plain-text tracklists).
struct ParsedTracklist {
    std::string name;
    std::vector<ImportedTrackHint> tracks;
};

/// Result of parsing a third-party player export or playlist file.
struct ThirdPartyImportResult {
    std::string format; ///< "itunes-xml", "xspf", "pls", or "m3u" (empty if unrecognized).
    std::vector<ImportedTrackMeta> tracks;
    std::vector<ImportedPlaylist> playlists;
};

/// Decodes a `file://` URL (including `file://localhost/D:/...` and `file:///D:/...`) or local
/// path into a normalized filesystem path, percent-decoding UTF-8 sequences.
/// Returns an empty path for non-file URLs (`http://`, `https://`, etc.).
[[nodiscard]] std::filesystem::path decodeFileLocation(std::string_view rawLocation,
                                                       const std::filesystem::path& baseDir = {});

/// Parses an Apple Music / iTunes `Library.xml` plist export (tracks, ratings 0..100 -> 1..5,
/// loved flags, play counts, and user playlists; system playlists are skipped).
[[nodiscard]] ThirdPartyImportResult parseItunesLibraryXml(std::string_view content);

/// Parses a standard XSPF (`.xspf`) XML playlist file.
[[nodiscard]] ThirdPartyImportResult parseXspfPlaylist(std::string_view content,
                                                       const std::filesystem::path& baseDir,
                                                       std::string_view fallbackName);

/// Parses a standard Winamp / foobar2000 / AIMP `.pls` INI playlist file.
[[nodiscard]] ThirdPartyImportResult parsePlsPlaylist(std::string_view content,
                                                      const std::filesystem::path& baseDir,
                                                      std::string_view fallbackName);

/// Auto-detects format by file extension and content header (`.xml` iTunes plist, `.xspf`, `.pls`,
/// `.m3u` / `.m3u8`) and parses tracks and playlists strictly read-only.
[[nodiscard]] ThirdPartyImportResult parseThirdPartyImport(std::string_view content,
                                                           const std::filesystem::path& sourceFile);

/// Parses a Kugou `.kgl` XML playlist into metadata hints (`ListName`, `<FileName>`, `<Duration>`).
[[nodiscard]] ParsedTracklist parseKglPlaylist(std::string_view content, std::string_view fallbackName = {});

/// Parses a plain-text tracklist (one `Artist - Title` / `Title - Artist` / `Title` per line).
[[nodiscard]] ParsedTracklist parsePlainTextTracklist(std::string_view content,
                                                      std::string_view fallbackName = {});

} // namespace opus::library
