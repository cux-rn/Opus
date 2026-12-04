// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/sources/StepManiaParser.h"

#include "opus/sources/SongsFolderScanner.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string_view>

namespace opus::sources {
namespace {

TEST(StepManiaParser, ParsesSmMetadataTranslitBpmAndVideo) {
    static constexpr std::string_view kSm = R"(
// Comment with #TITLE:Fake;
#TITLE:幽雅に咲かせ、墨染の桜;
#SUBTITLE:(Remix);
#TITLETRANSLIT:Bloom Nobly, Ink-Black Cherry Blossom;
#ARTIST:上海アリス幻樂団;
#ARTISTTRANSLIT:Team Shanghai Alice;
#CREDIT:StepArtist\:One;
#MUSIC:audio.ogg;
#BACKGROUND:bg.png;
#BGCHANGES:0.000=pv.mp4=1.000=0=0=1;
#SAMPLESTART:42.500;
#BPMS:0.000=180.000,
64.000=200.000;
#NOTES:
     dance-single:
     :
     Challenge:
     14:
     0,0,0,0,0:
0000
;
)";
    const auto chart = parseStepManiaText(kSm);
    ASSERT_TRUE(chart.has_value()) << chart.error().message;
    EXPECT_EQ(chart->format, ChartFormat::StepMania);
    EXPECT_EQ(chart->title, "Bloom Nobly, Ink-Black Cherry Blossom");
    EXPECT_EQ(chart->titleUnicode, "幽雅に咲かせ、墨染の桜 (Remix)");
    EXPECT_EQ(chart->artist, "Team Shanghai Alice");
    EXPECT_EQ(chart->artistUnicode, "上海アリス幻樂団");
    EXPECT_EQ(chart->creator, "StepArtist:One");
    EXPECT_EQ(chart->audioFile, "audio.ogg");
    EXPECT_EQ(chart->background, "bg.png");
    EXPECT_EQ(chart->video, "pv.mp4");
    EXPECT_DOUBLE_EQ(chart->mainBpm, 180.0);
    EXPECT_EQ(chart->previewTimeMs, 42500);
}

TEST(StepManiaParser, ParsesSscPerChartCreditAndJacketFallback) {
    static constexpr std::string_view kSsc = "\xEF\xBB\xBF"
                                             "#VERSION:0.83;\n"
                                             "#TITLE:Freedom Dive;\n"
                                             "#ARTIST:xi;\n"
                                             "#MUSIC:fd.flac;\n"
                                             "#JACKET:jacket.jpg;\n"
                                             "#BPMS:0.000=222.22;\n"
                                             "#NOTEDATA:;\n"
                                             "#STEPSTYPE:dance-single;\n"
                                             "#CREDIT:EtternaCharter;\n"
                                             "#NOTES:\n0000\n;\n";

    const auto chart = parseStepManiaText(kSsc);
    ASSERT_TRUE(chart.has_value()) << chart.error().message;
    EXPECT_EQ(chart->format, ChartFormat::StepMania);
    EXPECT_EQ(chart->title, "Freedom Dive");
    EXPECT_EQ(chart->artist, "xi");
    EXPECT_EQ(chart->creator, "EtternaCharter");
    EXPECT_EQ(chart->audioFile, "fd.flac");
    EXPECT_EQ(chart->background, "jacket.jpg");
    EXPECT_NEAR(chart->mainBpm, 222.22, 1e-6);
}

TEST(StepManiaParser, RejectsNonStepManiaContent) {
    EXPECT_FALSE(parseStepManiaText("just plain text without tags").has_value());
}

TEST(StepManiaParser, SongsFolderScannerPicksUpStepManiaPack) {
    const auto root = std::filesystem::path(testing::TempDir()) / "opus_sm_pack_test";
    std::filesystem::remove_all(root);
    const auto songDir = root / "Pack1" / "SongA";
    std::filesystem::create_directories(songDir);
    {
        std::ofstream(songDir / "track.ogg", std::ios::binary) << "ogg";
        std::ofstream(songDir / "bg.jpg", std::ios::binary) << "jpg";
        std::ofstream sm(songDir / "SongA.sm", std::ios::binary);
        sm << "#TITLE:Test Track;\n#ARTIST:Tester;\n#CREDIT:Charter;\n#BACKGROUND:bg.jpg;\n#BPMS:0=175;\n";
    }

    ScanStats stats;
    const auto sets = scanSongsFolder(root, {}, &stats);
    ASSERT_EQ(sets.size(), 1u);
    EXPECT_EQ(stats.stepmaniaCharts, 1u);
    ASSERT_EQ(sets[0].charts.size(), 1u);
    EXPECT_EQ(sets[0].charts[0].format, ChartFormat::StepMania);
    EXPECT_EQ(sets[0].charts[0].audioFile, "track.ogg"); // fallback discovered sibling audio!
    EXPECT_EQ(sets[0].charts[0].title, "Test Track");
}

} // namespace
} // namespace opus::sources
