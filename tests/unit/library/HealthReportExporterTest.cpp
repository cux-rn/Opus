// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/library/HealthReportExporter.h"

#include <gtest/gtest.h>

namespace opus::library {
namespace {

TEST(HealthReportExporterTest, FormatsMarkdownAndCsvWithSortedFormatsAndEscaping) {
    LibraryAuditSnapshot snap{};
    snap.profileName = "Hi-Res, \"Studio\"";
    snap.totalSongs = 100;
    snap.totalHours = 6.5;
    snap.losslessCount = 40;
    snap.lossyCount = 60;
    snap.losslessPercent = 40;
    snap.missingArtworkCount = 3;
    snap.loudnessAnalyzedCount = 75;
    snap.loudnessPercent = 75;
    snap.audioHashedCount = 50;
    snap.audioHashedPercent = 50;
    snap.withVideoCount = 12;
    snap.withStoryboardCount = 8;
    snap.osuCount = 55;
    snap.malodyCount = 20;
    snap.folderCount = 25;
    snap.duplicateGroups = 4;
    snap.duplicateExtras = 6;
    snap.exactDuplicateGroups = 2;
    snap.exactDuplicateExtras = 2;
    snap.formats = {{"OGG", 15}, {"FLAC", 40}, {"MP3", 45}};

    const std::string md = formatHealthMarkdown(snap);
    EXPECT_NE(md.find("# Opus Library Audio Quality Audit"), std::string::npos);
    EXPECT_NE(md.find("| Lossless Tracks | 40 | 40% lossless"), std::string::npos);
    EXPECT_NE(md.find("| MP3 | 45 | 45.0% |"), std::string::npos);
    EXPECT_NE(md.find("| FLAC | 40 | 40.0% |"), std::string::npos);
    // Formats sorted descending: MP3 appears before FLAC, which appears before OGG.
    EXPECT_LT(md.find("| MP3 |"), md.find("| FLAC |"));
    EXPECT_LT(md.find("| FLAC |"), md.find("| OGG |"));
    EXPECT_NE(md.find("25 tracks"), std::string::npos); // 100 - 75 loudness recommendation

    const std::string csv = formatHealthCsv(snap);
    EXPECT_NE(csv.find("Section,Metric,Value,Detail\n"), std::string::npos);
    // RFC 4180 quotes and escapes internal quotes for Profile name containing comma & quotes.
    EXPECT_NE(csv.find("Summary,Profile,\"Hi-Res, \"\"Studio\"\"\",\n"), std::string::npos);
    EXPECT_NE(csv.find("Formats,MP3,45,45.0%\n"), std::string::npos);
    EXPECT_NE(csv.find("Formats,FLAC,40,40.0%\n"), std::string::npos);
}

TEST(HealthReportExporterTest, ReportsCleanHealthRecommendationWhenNoIssues) {
    LibraryAuditSnapshot snap{};
    snap.totalSongs = 10;
    snap.losslessCount = 10;
    snap.losslessPercent = 100;
    snap.loudnessAnalyzedCount = 10;
    snap.loudnessPercent = 100;

    const std::string md = formatHealthMarkdown(snap);
    EXPECT_NE(md.find("excellent shape"), std::string::npos);
}

} // namespace
} // namespace opus::library
