// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/sources/OsuFileParser.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace opus::sources {
namespace {

// A trimmed v14 beatmap in the shape osu! writes it: UTF-8 BOM, CRLF, "Key: Value" / "Key:Value".
const std::string kV14 = "\xEF\xBB\xBF"
                         "osu file format v14\r\n"
                         "\r\n"
                         "[General]\r\n"
                         "AudioFilename: audio 1.100x (pitch raised).mp3\r\n"
                         "PreviewTime: 79167\r\n"
                         "Mode: 3\r\n"
                         "WidescreenStoryboard: 1\r\n"
                         "\r\n"
                         "[Metadata]\r\n"
                         "Title:FAKE PROMISE\r\n"
                         "TitleUnicode:FAKE PROMISE\r\n"
                         "Artist:DJ SHARPNEL\r\n"
                         "ArtistUnicode:DJ SHARPNEL\r\n"
                         "Creator:Someone\r\n"
                         "Version:Eternity 1.1x (210bpm)\r\n"
                         "Source:\r\n"
                         "Tags:j-core happy hardcore\r\n"
                         "BeatmapID:3181691\r\n"
                         "BeatmapSetID:1441640\r\n"
                         "\r\n"
                         "[Events]\r\n"
                         "//Background and Video events\r\n"
                         "0,0,\"bg.jpg\",0,0\r\n"
                         "Video,-200,\"intro.mp4\"\r\n"
                         "//Storyboard Layer 0 (Background)\r\n"
                         "Sprite,Background,Centre,\"sb\\star.png\",320,240\r\n"
                         " F,0,1000,2000,0,1\r\n"
                         "\r\n"
                         "[TimingPoints]\r\n"
                         "1000,285.714285714286,4,3,0,40,1,0\r\n"
                         "1500,-100,4,3,0,40,0,0\r\n"
                         "61000,250,4,3,0,40,1,0\r\n"
                         "\r\n"
                         "[HitObjects]\r\n"
                         "64,192,1200,1,0,0:0:0:0:\r\n"
                         "448,192,71000,1,0,0:0:0:0:\r\n";

TEST(OsuFileParser, ReadsMetadataAndGeneral) {
    const auto chart = parseOsuText(kV14);
    ASSERT_TRUE(chart.has_value()) << chart.error().message;
    EXPECT_EQ(chart->audioFile, "audio 1.100x (pitch raised).mp3");
    EXPECT_EQ(chart->previewTimeMs, 79167);
    EXPECT_EQ(chart->mode, 3);
    EXPECT_TRUE(chart->widescreenStoryboard);
    EXPECT_EQ(chart->title, "FAKE PROMISE");
    EXPECT_EQ(chart->artistUnicode, "DJ SHARPNEL");
    EXPECT_EQ(chart->version, "Eternity 1.1x (210bpm)");
    EXPECT_EQ(chart->beatmapId, 3181691);
    EXPECT_EQ(chart->beatmapSetId, 1441640);
}

TEST(OsuFileParser, ReadsEvents) {
    const auto chart = parseOsuText(kV14);
    ASSERT_TRUE(chart.has_value());
    EXPECT_EQ(chart->background, "bg.jpg");
    EXPECT_EQ(chart->video, "intro.mp4");
    EXPECT_EQ(chart->videoOffsetMs, -200);
    EXPECT_TRUE(chart->hasStoryboardEvents);
}

TEST(OsuFileParser, MainBpmIsTheLongestLastingOne) {
    // 210 BPM lasts 1000..61000 ms, 240 BPM only 61000..71000 ms (last object).
    const auto chart = parseOsuText(kV14);
    ASSERT_TRUE(chart.has_value());
    EXPECT_NEAR(chart->mainBpm, 210.0, 0.01);
}

TEST(OsuFileParser, OldFormatWithoutUninheritedFlag) {
    const std::string v5 = "osu file format v5\n[General]\nAudioFilename: song.mp3\n"
                           "[Metadata]\nTitle:Old\n[TimingPoints]\n100,500\n[HitObjects]\n1,1,5000,1,0\n";
    const auto chart = parseOsuText(v5);
    ASSERT_TRUE(chart.has_value());
    EXPECT_EQ(chart->audioFile, "song.mp3");
    EXPECT_TRUE(chart->titleUnicode.empty());
    EXPECT_NEAR(chart->mainBpm, 120.0, 0.01);
    EXPECT_FALSE(chart->hasStoryboardEvents);
}

TEST(OsuFileParser, TitleMayContainColons) {
    const auto chart = parseOsuText("osu file format v14\n[Metadata]\nTitle:Re:Zero\n");
    ASSERT_TRUE(chart.has_value());
    EXPECT_EQ(chart->title, "Re:Zero");
}

TEST(OsuFileParser, RejectsOtherFiles) {
    EXPECT_FALSE(parseOsuText("[General]\nAudioFilename: a.mp3\n").has_value());
    EXPECT_FALSE(parseOsuText("").has_value());
}

} // namespace
TEST(OsuFileParser, ExtractsAndMergesKiaiTimeIntervals) {
    constexpr std::string_view kOsu = R"(osu file format v14

[General]
AudioFilename: song.mp3

[TimingPoints]
0,500,4,1,0,100,1,0
30000,500,4,1,0,100,1,1
45000,-50,4,1,0,100,0,1
60000,-100,4,1,0,80,0,0
90000,-100,4,1,0,100,0,9

[HitObjects]
64,192,1000,1,0,0:0:0:0:
)";
    const auto intervals = parseOsuKiaiText(kOsu);
    ASSERT_EQ(intervals.size(), 2u);
    EXPECT_DOUBLE_EQ(intervals[0].startSec, 30.0);
    EXPECT_DOUBLE_EQ(intervals[0].endSec, 60.0);
    EXPECT_DOUBLE_EQ(intervals[1].startSec, 90.0);
    EXPECT_GT(intervals[1].endSec, 1000.0);

    EXPECT_FALSE(isKiaiAt(intervals, 29.5));
    EXPECT_TRUE(isKiaiAt(intervals, 30.0));
    EXPECT_TRUE(isKiaiAt(intervals, 50.0));
    EXPECT_FALSE(isKiaiAt(intervals, 60.0));
    EXPECT_FALSE(isKiaiAt(intervals, 89.9));
    EXPECT_TRUE(isKiaiAt(intervals, 95.0));
}

TEST(OsuFileParser, ExtractsUninheritedTimingPointsForBeatSync) {
    constexpr std::string_view kOsu = R"(osu file format v14

[General]
AudioFilename: song.mp3

[TimingPoints]
1250,342.857142857143,4,1,0,100,1,0
15000,-50,4,1,0,100,0,1
42000,400,3,1,0,100,1,0
42000,333.333333333333,4,1,0,100,1,1
)";
    const auto pts = parseOsuTimingPointsText(kOsu);
    ASSERT_EQ(pts.size(), 2u);
    EXPECT_DOUBLE_EQ(pts[0].timeMs, 1250.0);
    EXPECT_NEAR(pts[0].beatLengthMs, 342.857, 0.01);
    EXPECT_EQ(pts[0].meter, 4);
    EXPECT_DOUBLE_EQ(pts[1].timeMs, 42000.0);
    EXPECT_NEAR(pts[1].beatLengthMs, 333.333, 0.01);
    EXPECT_EQ(pts[1].meter, 4);
}

TEST(OsuFileParser, IgnoresAudioSampleEventsForVisualStoryboardFlag) {
    constexpr std::string_view kSampleOnly = R"(osu file format v14

[General]
AudioFilename: audio.mp3

[Metadata]
Title:Suzuya
Artist:saradisk

[Events]
0,0,"KUMANO_SUZUYA.jpg",0,0
Sample,13077,0,"snare.wav",26
5,24500,0,"clap.wav",50

[TimingPoints]
0,361.445,4,1,0,100,1,0
)";
    const auto parsed = parseOsuText(kSampleOnly);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_FALSE(parsed->hasStoryboardEvents);

    constexpr std::string_view kVisualSprite = R"(osu file format v14

[General]
AudioFilename: audio.mp3

[Events]
Sprite,Background,Centre,"sb/bg.png",320,240
 F,0,0,1000,0,1
)";
    const auto visParsed = parseOsuText(kVisualSprite);
    ASSERT_TRUE(visParsed.has_value());
    EXPECT_TRUE(visParsed->hasStoryboardEvents);
}

TEST(OsuFileParser, InspectsStubVsVisualOsbFiles) {
    constexpr std::string_view kStubOsb = R"([Events]
//Background and Video events
//Storyboard Layer 0 (Background)
//Storyboard Layer 1 (Fail)
//Storyboard Layer 2 (Pass)
//Storyboard Layer 3 (Foreground)
//Storyboard Sound Samples
Sample,1200,0,"intro.wav",80
)";
    const OsbInspection stub = inspectOsbText(kStubOsb);
    EXPECT_FALSE(stub.hasVisualSprites);
    EXPECT_TRUE(stub.video.empty());

    constexpr std::string_view kRealOsb = R"([Events]
Video,-500,"mv.mp4"
Sprite,Foreground,Centre,"flash.png",320,240
 F,0,1000,2000,1,0
)";
    const OsbInspection real = inspectOsbText(kRealOsb);
    EXPECT_TRUE(real.hasVisualSprites);
    EXPECT_EQ(real.video, "mv.mp4");
    EXPECT_EQ(real.videoOffsetMs, -500);
}

TEST(OsuFileParser, VerifiesPlayableStoryboardAssetsAcrossOsbAndQuotedPaths) {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "opus_sb_asset_verify_test";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "sb", ec);
    struct Cleanup {
        fs::path dir;
        ~Cleanup() {
            std::error_code e;
            fs::remove_all(dir, e);
        }
    } cleanup{root};

    // Minimal .osu chart without inline sprites + separate .osb with 6-field Sprite lines (including `,x,y`).
    const fs::path osuPath = root / "test.osu";
    {
        std::ofstream f(osuPath, std::ios::binary);
        f << "osu file format v14\n[General]\nAudioFilename: audio.mp3\n[Events]\n0,0,\"bg.jpg\",0,0\n";
    }
    const fs::path osbPath = root / "test.osb";
    {
        std::ofstream f(osbPath, std::ios::binary);
        f << "[Events]\nSprite,Background,Centre,\"sb\\table.png\",0,0\n F,0,0,1000,0,1\n";
    }

    // Missing texture on disk -> false.
    EXPECT_FALSE(storyboardHasPlayableAsset(osuPath, root));

    // Create the referenced sprite texture -> must return true even with trailing `,0,0` coordinates!
    {
        std::ofstream img(root / "sb" / "table.png", std::ios::binary);
        img << "PNG";
    }
    EXPECT_TRUE(storyboardHasPlayableAsset(osuPath, root));

    // Also verify quoted filenames containing a comma.
    fs::remove(root / "sb" / "table.png", ec);
    {
        std::ofstream f(osbPath, std::ios::binary | std::ios::trunc);
        f << "[Events]\nSprite,Background,Centre,\"sb\\card,1.png\",320,240\n";
    }
    {
        std::ofstream img(root / "sb" / "card,1.png", std::ios::binary);
        img << "PNG";
    }
    EXPECT_TRUE(storyboardHasPlayableAsset(osuPath, root));
}

} // namespace opus::sources
