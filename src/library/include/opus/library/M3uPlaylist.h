// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace opus::library {

/// One entry in an M3U / M3U8 playlist file.
struct M3uEntry {
    std::filesystem::path path;
    std::string title;
    std::string artist;
    double durationSeconds = -1.0; ///< Negative when unknown.
};

/// Parses an M3U or M3U8 text payload (UTF-8, optional BOM). Relative paths are resolved against
/// `baseDirectory` when non-empty; `file://` URIs are decoded into local filesystem paths.
[[nodiscard]] std::vector<M3uEntry> parseM3u(std::string_view text,
                                             const std::filesystem::path& baseDirectory = {});

/// Serializes `entries` into standard UTF-8 M3U8 format (`#EXTM3U` + `#EXTINF` lines, LF endings).
[[nodiscard]] std::string serializeM3u8(const std::vector<M3uEntry>& entries);

/// Serializes `entries` into standard UTF-8 XSPF 1.0 XML (`http://xspf.org/ns/0/`, compatible with
/// VLC, foobar2000, Strawberry, and Clementine).
[[nodiscard]] std::string serializeXspf(std::string_view title, const std::vector<M3uEntry>& entries);

/// Formats `entries` into a crisp numbered Markdown tracklist ready for clipboard sharing.
[[nodiscard]] std::string formatTracklistMarkdown(std::string_view title,
                                                  const std::vector<M3uEntry>& entries);

} // namespace opus::library
