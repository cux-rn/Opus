// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/library/HealthReportExporter.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>

namespace opus::library {
namespace {

std::string formatOneDecimal(double v) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(1) << v;
    return oss.str();
}

std::string csvEscape(const std::string& field) {
    bool needsQuote = false;
    for (char c : field) {
        if (c == ',' || c == '"' || c == '\n' || c == '\r') {
            needsQuote = true;
            break;
        }
    }
    if (!needsQuote) {
        return field;
    }
    std::string out;
    out.reserve(field.size() + 4);
    out.push_back('"');
    for (char c : field) {
        if (c == '"') {
            out.push_back('"');
        }
        out.push_back(c);
    }
    out.push_back('"');
    return out;
}

void appendCsvRow(std::ostringstream& oss, const std::string& section, const std::string& metric,
                  const std::string& value, const std::string& detail = {}) {
    oss << csvEscape(section) << ',' << csvEscape(metric) << ',' << csvEscape(value) << ','
        << csvEscape(detail) << '\n';
}

std::vector<LibraryAuditFormatCount> sortedFormats(const std::vector<LibraryAuditFormatCount>& in) {
    auto out = in;
    std::stable_sort(out.begin(), out.end(),
                     [](const LibraryAuditFormatCount& a, const LibraryAuditFormatCount& b) {
                         if (a.count != b.count) {
                             return a.count > b.count;
                         }
                         return a.extension < b.extension;
                     });
    return out;
}

} // namespace

std::string formatHealthMarkdown(const LibraryAuditSnapshot& s) {
    std::ostringstream out;
    out << "# Opus Library Audio Quality Audit\n\n";
    out << "- **Profile**: " << (s.profileName.empty() ? "Default" : s.profileName) << '\n';
    out << "- **Total Tracks**: " << s.totalSongs << " (" << formatOneDecimal(s.totalHours) << " h)\n\n";

    out << "## Summary\n\n";
    out << "| Metric | Value | Notes |\n";
    out << "| --- | ---: | --- |\n";
    out << "| Lossless Tracks | " << s.losslessCount << " | " << s.losslessPercent << "% lossless · "
        << s.lossyCount << " lossy |\n";
    out << "| Missing Artwork | " << s.missingArtworkCount << " | of " << s.totalSongs << " tracks |\n";
    out << "| EBU R128 Loudness Analyzed | " << s.loudnessAnalyzedCount << " | " << s.loudnessPercent
        << "% coverage |\n";
    out << "| Audio Fingerprints (audioHash) | " << s.audioHashedCount << " | " << s.audioHashedPercent
        << "% hashed |\n";
    out << "| Rhythm Visuals | " << s.withVideoCount << " video / " << s.withStoryboardCount
        << " storyboard | synced in Now Playing |\n";
    out << "| Potential Duplicate Groups | " << s.duplicateGroups << " | " << s.duplicateExtras
        << " extra tracks (" << s.exactDuplicateGroups << " exact audioHash groups) |\n\n";

    out << "## Library Sources\n\n";
    out << "| Source | Tracks |\n";
    out << "| --- | ---: |\n";
    out << "| Local Music Folders | " << s.folderCount << " |\n";
    out << "| osu! | " << s.osuCount << " |\n";
    out << "| Malody | " << s.malodyCount << " |\n";
    if (s.stepmaniaCount > 0) {
        out << "| StepMania / Etterna | " << s.stepmaniaCount << " |\n";
    }
    if (s.quaverCount > 0) {
        out << "| Quaver | " << s.quaverCount << " |\n";
    }
    if (s.taikoCount > 0) {
        out << "| Taiko (.tja) | " << s.taikoCount << " |\n";
    }
    if (s.gdCount > 0) {
        out << "| Geometry Dash | " << s.gdCount << " |\n";
    }

    const auto formats = sortedFormats(s.formats);
    if (!formats.empty()) {
        out << "\n## Format Breakdown\n\n";
        out << "| Format | Tracks | Share |\n";
        out << "| --- | ---: | ---: |\n";
        for (const auto& f : formats) {
            const double pct =
                s.totalSongs > 0 ? (100.0 * static_cast<double>(f.count) / static_cast<double>(s.totalSongs))
                                 : 0.0;
            out << "| " << f.extension << " | " << f.count << " | " << formatOneDecimal(pct) << "% |\n";
        }
    }

    out << "\n## Recommendations\n\n";
    bool anyTip = false;
    if (s.loudnessAnalyzedCount < s.totalSongs) {
        out << "- Run **Scan Loudness (EBU R128)** to normalize playback volume across the remaining "
            << (s.totalSongs - s.loudnessAnalyzedCount) << " tracks.\n";
        anyTip = true;
    }
    if (s.duplicateGroups > 0) {
        out << "- Review **" << s.duplicateGroups
            << " duplicate groups** via Settings -> Inspect Duplicates.\n";
        anyTip = true;
    }
    if (s.missingArtworkCount > 0) {
        out << "- **" << s.missingArtworkCount << " tracks** have no embedded or folder cover artwork.\n";
        anyTip = true;
    }
    if (!anyTip) {
        out << "- Library is in excellent shape: full loudness coverage, complete artwork, and zero "
               "duplicates.\n";
    }

    return out.str();
}

std::string formatHealthCsv(const LibraryAuditSnapshot& s) {
    std::ostringstream out;
    out << "Section,Metric,Value,Detail\n";
    appendCsvRow(out, "Summary", "Profile", s.profileName.empty() ? "Default" : s.profileName);
    appendCsvRow(out, "Summary", "Total Songs", std::to_string(s.totalSongs),
                 formatOneDecimal(s.totalHours) + " h");
    appendCsvRow(out, "Summary", "Lossless Tracks", std::to_string(s.losslessCount),
                 std::to_string(s.losslessPercent) + "%");
    appendCsvRow(out, "Summary", "Lossy Tracks", std::to_string(s.lossyCount));
    appendCsvRow(out, "Summary", "Missing Artwork", std::to_string(s.missingArtworkCount));
    appendCsvRow(out, "Summary", "R128 Analyzed", std::to_string(s.loudnessAnalyzedCount),
                 std::to_string(s.loudnessPercent) + "%");
    appendCsvRow(out, "Summary", "Audio Fingerprints", std::to_string(s.audioHashedCount),
                 std::to_string(s.audioHashedPercent) + "%");
    appendCsvRow(out, "Summary", "Background Videos", std::to_string(s.withVideoCount));
    appendCsvRow(out, "Summary", "Storyboards", std::to_string(s.withStoryboardCount));
    appendCsvRow(out, "Summary", "Duplicate Groups", std::to_string(s.duplicateGroups),
                 std::to_string(s.duplicateExtras) + " extra tracks");
    appendCsvRow(out, "Summary", "Exact AudioHash Duplicates", std::to_string(s.exactDuplicateGroups),
                 std::to_string(s.exactDuplicateExtras) + " extra tracks");

    appendCsvRow(out, "Sources", "Local Music Folders", std::to_string(s.folderCount));
    appendCsvRow(out, "Sources", "osu!", std::to_string(s.osuCount));
    appendCsvRow(out, "Sources", "Malody", std::to_string(s.malodyCount));
    appendCsvRow(out, "Sources", "StepMania / Etterna", std::to_string(s.stepmaniaCount));
    appendCsvRow(out, "Sources", "Quaver", std::to_string(s.quaverCount));
    appendCsvRow(out, "Sources", "Taiko (.tja)", std::to_string(s.taikoCount));
    appendCsvRow(out, "Sources", "Geometry Dash", std::to_string(s.gdCount));

    for (const auto& f : sortedFormats(s.formats)) {
        const double pct = s.totalSongs > 0
                               ? (100.0 * static_cast<double>(f.count) / static_cast<double>(s.totalSongs))
                               : 0.0;
        appendCsvRow(out, "Formats", f.extension, std::to_string(f.count), formatOneDecimal(pct) + "%");
    }
    return out.str();
}

} // namespace opus::library
