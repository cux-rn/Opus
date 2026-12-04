// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/sources/TaikoChartParser.h"

#include "opus/sources/SongsFolderScanner.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string_view>

namespace opus::sources {
namespace {

TEST(TaikoChartParser, ParsesHeadersSubtitleArtistBpmAndMedia) {
    static constexpr std::string_view kTja = "\xEF\xBB\xBF"
                                             "// Taiko chart comment\n"
                                             "TITLE:千本桜\n"
                                             "TITLEEN:Senbonzakura\n"
                                             "SUBTITLE:--黒うさP\n"
                                             "MAKER:TaikoMapper\n"
                                             "BPM:154.0 // main tempo\n"
                                             "WAVE:senbon.ogg\n"
                                             "DEMOSTART:38.25\n"
                                             "PREIMAGE:jacket.png\n"
                                             "BGMOVIE:pv.mp4\n"
                                             "GENRE:Vocaloid\n"
                                             "COURSE:Oni\n"
                                             "LEVEL:8\n"
                                             "#START\n"
                                             "10101010,\n"
                                             "#END\n";

    const auto chart = parseTaikoText(kTja);
    ASSERT_TRUE(chart.has_value()) << chart.error().message;
    EXPECT_EQ(chart->format, ChartFormat::Taiko);
    EXPECT_EQ(chart->title, "Senbonzakura");
    EXPECT_EQ(chart->titleUnicode, "千本桜");
    EXPECT_EQ(chart->artist, "黒うさP");
    EXPECT_EQ(chart->creator, "TaikoMapper");
    EXPECT_EQ(chart->audioFile, "senbon.ogg");
    EXPECT_EQ(chart->background, "jacket.png");
    EXPECT_EQ(chart->video, "pv.mp4");
    EXPECT_EQ(chart->tags, "Vocaloid");
    EXPECT_EQ(chart->version, "Oni");
    EXPECT_DOUBLE_EQ(chart->mainBpm, 154.0);
    EXPECT_EQ(chart->previewTimeMs, 38250);
}

TEST(TaikoChartParser, RejectsNonTjaOrMissingWave) {
    EXPECT_FALSE(parseTaikoText("TITLE:NoAudio\nBPM:150\n").has_value());
    EXPECT_FALSE(parseTaikoText("hello world").has_value());
}

TEST(TaikoChartParser, SongsFolderScannerPicksUpTjaFiles) {
    const auto root = std::filesystem::path(testing::TempDir()) / "opus_taiko_scan_test";
    std::filesystem::remove_all(root);
    const auto songDir = root / "Namco" / "Saitama2000";
    std::filesystem::create_directories(songDir);
    {
        std::ofstream(songDir / "song.ogg", std::ios::binary) << "ogg";
        std::ofstream(songDir / "bg.jpg", std::ios::binary) << "jpg";
        std::ofstream tja(songDir / "Saitama2000.tja", std::ios::binary);
        tja << "TITLE:さいたま2000\n"
            << "SUBTITLE:++LindaAI-CUE\n"
            << "BPM:200\n"
            << "WAVE:song.ogg\n"
            << "BGIMAGE:bg.jpg\n"
            << "#START\n1010,\n#END\n";
    }

    ScanStats stats;
    const auto sets = scanSongsFolder(root, {}, &stats);
    ASSERT_EQ(sets.size(), 1u);
    EXPECT_EQ(stats.taikoCharts, 1u);
    ASSERT_EQ(sets[0].charts.size(), 1u);
    EXPECT_EQ(sets[0].charts[0].format, ChartFormat::Taiko);
    EXPECT_EQ(sets[0].charts[0].title, "さいたま2000");
    EXPECT_EQ(sets[0].charts[0].artist, "LindaAI-CUE");
    EXPECT_EQ(sets[0].charts[0].background, "bg.jpg");
    EXPECT_DOUBLE_EQ(sets[0].charts[0].mainBpm, 200.0);
}

} // namespace
} // namespace opus::sources
