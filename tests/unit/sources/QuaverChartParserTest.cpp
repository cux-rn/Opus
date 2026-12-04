// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/sources/QuaverChartParser.h"

#include "opus/sources/SongsFolderScanner.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string_view>

namespace opus::sources {
namespace {

TEST(QuaverChartParser, ParsesYamlMetadataQuotedStringsAndTimingBpm) {
    static constexpr std::string_view kQua = "\xEF\xBB\xBF"
                                             "AudioFile: \"audio.mp3\"\n"
                                             "SongPreviewTime: 48500\n"
                                             "BackgroundFile: 'bg.jpg'\n"
                                             "MapId: 90123\n"
                                             "MapSetId: 4567\n"
                                             "Mode: Keys4\n"
                                             "Title: \"Re:Zero \\\"Opening\\\"\"\n"
                                             "Artist: 'MYTH & ROID'\n"
                                             "Source: Anime\n"
                                             "Tags: jpop speed\n"
                                             "Creator: QuaverMapper\n"
                                             "DifficultyName: 4K Insane\n"
                                             "TimingPoints:\n"
                                             "- StartTime: 0\n"
                                             "  Bpm: 196.5\n"
                                             "- StartTime: 50000\n"
                                             "  Bpm: 98.25\n"
                                             "HitObjects:\n"
                                             "- StartTime: 1000\n"
                                             "  Lane: 1\n";

    const auto chart = parseQuaverText(kQua);
    ASSERT_TRUE(chart.has_value()) << chart.error().message;
    EXPECT_EQ(chart->format, ChartFormat::Quaver);
    EXPECT_EQ(chart->audioFile, "audio.mp3");
    EXPECT_EQ(chart->background, "bg.jpg");
    EXPECT_EQ(chart->title, "Re:Zero \"Opening\"");
    EXPECT_EQ(chart->artist, "MYTH & ROID");
    EXPECT_EQ(chart->source, "Anime");
    EXPECT_EQ(chart->tags, "jpop speed");
    EXPECT_EQ(chart->creator, "QuaverMapper");
    EXPECT_EQ(chart->version, "4K Insane");
    EXPECT_EQ(chart->previewTimeMs, 48500);
    EXPECT_EQ(chart->beatmapId, 90123);
    EXPECT_EQ(chart->beatmapSetId, 4567);
    EXPECT_DOUBLE_EQ(chart->mainBpm, 196.5);
}

TEST(QuaverChartParser, RejectsMissingAudioOrNonQuaverContent) {
    EXPECT_FALSE(parseQuaverText("Title: OnlyTitle\n").has_value());
    EXPECT_FALSE(parseQuaverText("plain text").has_value());
}

TEST(QuaverChartParser, SongsFolderScannerPicksUpQuaverMaps) {
    const auto root = std::filesystem::path(testing::TempDir()) / "opus_quaver_scan_test";
    std::filesystem::remove_all(root);
    const auto setDir = root / "12345";
    std::filesystem::create_directories(setDir);
    {
        std::ofstream(setDir / "song.mp3", std::ios::binary) << "mp3";
        std::ofstream(setDir / "cover.png", std::ios::binary) << "png";
        std::ofstream qua(setDir / "map.qua", std::ios::binary);
        qua << "AudioFile: song.mp3\n"
            << "BackgroundFile: cover.png\n"
            << "Title: Quaver Anthem\n"
            << "Artist: Composer\n"
            << "Creator: Charter\n"
            << "DifficultyName: Hard\n"
            << "TimingPoints:\n"
            << "- Bpm: 185\n";
    }

    ScanStats stats;
    const auto sets = scanSongsFolder(root, {}, &stats);
    ASSERT_EQ(sets.size(), 1u);
    EXPECT_EQ(stats.quaverCharts, 1u);
    ASSERT_EQ(sets[0].charts.size(), 1u);
    EXPECT_EQ(sets[0].charts[0].format, ChartFormat::Quaver);
    EXPECT_EQ(sets[0].charts[0].title, "Quaver Anthem");
    EXPECT_DOUBLE_EQ(sets[0].charts[0].mainBpm, 185.0);
}

} // namespace
} // namespace opus::sources
