// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>
#include <vector>

namespace opus::library {

/// Count of tracks sharing an uppercase audio file extension (e.g. "FLAC", "MP3", "OGG").
struct LibraryAuditFormatCount {
    std::string extension;
    int count = 0;
};

/// Pure C++ snapshot of library health, source distribution, and audio format statistics.
struct LibraryAuditSnapshot {
    std::string profileName = "Default";
    int totalSongs = 0;
    double totalHours = 0.0;
    int losslessCount = 0;
    int lossyCount = 0;
    int losslessPercent = 0;
    int missingArtworkCount = 0;
    int loudnessAnalyzedCount = 0;
    int loudnessPercent = 0;
    int audioHashedCount = 0;
    int audioHashedPercent = 0;
    int withVideoCount = 0;
    int withStoryboardCount = 0;
    int osuCount = 0;
    int malodyCount = 0;
    int stepmaniaCount = 0;
    int quaverCount = 0;
    int taikoCount = 0;
    int gdCount = 0;
    int folderCount = 0;
    int duplicateGroups = 0;
    int duplicateExtras = 0;
    int exactDuplicateGroups = 0;
    int exactDuplicateExtras = 0;
    std::vector<LibraryAuditFormatCount> formats;
};

/// Formats a complete GitHub-flavored Markdown audio quality audit report.
[[nodiscard]] std::string formatHealthMarkdown(const LibraryAuditSnapshot& snapshot);

/// Formats an RFC 4180 CSV spreadsheet audit report (`Section,Metric,Value,Detail`).
[[nodiscard]] std::string formatHealthCsv(const LibraryAuditSnapshot& snapshot);

} // namespace opus::library
