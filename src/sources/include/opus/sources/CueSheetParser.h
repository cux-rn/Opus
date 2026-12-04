// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/core/Result.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace opus::sources {

/// One logical track inside a CD-image / single-file lossless CUE sheet.
struct CueTrack {
    int number = 0;
    std::string title;
    std::string performer;
    std::string file;        ///< Referenced audio file name (relative to the .cue folder).
    double startSeconds = 0; ///< INDEX 01 timestamp (mm:ss:ff at 75 CD frames/sec).
    double endSeconds = -1;  ///< Next track's INDEX 01 in the same FILE, or -1 (until EOF).
    double pregapSeconds = -1;
};

struct CueSheet {
    std::string title;
    std::string performer;
    std::string genre;
    std::string date;
    std::vector<CueTrack> tracks;
};

/// Parses CUE sheet text (UTF-8, tolerates UTF-8 BOM and CRLF).
[[nodiscard]] Result<CueSheet> parseCueSheetText(std::string_view text);

/// Reads and parses a `.cue` file from disk (read-only).
[[nodiscard]] Result<CueSheet> parseCueSheetFile(const std::filesystem::path& path);

} // namespace opus::sources
