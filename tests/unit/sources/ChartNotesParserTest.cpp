// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/sources/ChartNotesParser.h"

#include <gtest/gtest.h>

namespace opus::sources {
namespace {

TEST(ChartNotesParserTest, ParsesOsuMania4KTapsLongNotesAndBarlines) {
    constexpr std::string_view kOsu = R"(osu file format v14
[General]
AudioFilename: audio.mp3
Mode: 3

[Metadata]
Version: 4K MX

[Difficulty]
CircleSize:4

[TimingPoints]
1000,500,4,1,0,100,1,0

[HitObjects]
64,192,1000,1,0,0:0:0:0:
192,192,1250,128,0,1750:0:0:0:0:
320,192,1500,1,0,0:0:0:0:
448,192,1500,1,0,0:0:0:0:
)";

    const ChartNotesTimeline tl = parseOsuChartNotes(kOsu);
    EXPECT_EQ(tl.laneCount, 4);
    EXPECT_EQ(tl.modeLabel, "4K");
    EXPECT_EQ(tl.difficultyName, "4K MX");
    EXPECT_FALSE(tl.isTaiko);
    ASSERT_EQ(tl.notes.size(), 4u);

    EXPECT_EQ(tl.notes[0].column, 0);
    EXPECT_DOUBLE_EQ(tl.notes[0].timeMs, 1000.0);
    EXPECT_DOUBLE_EQ(tl.notes[0].endTimeMs, 1000.0);

    EXPECT_EQ(tl.notes[1].column, 1);
    EXPECT_DOUBLE_EQ(tl.notes[1].timeMs, 1250.0);
    EXPECT_DOUBLE_EQ(tl.notes[1].endTimeMs, 1750.0);

    EXPECT_EQ(tl.notes[2].column, 2);
    EXPECT_EQ(tl.notes[3].column, 3);
    EXPECT_FALSE(tl.barlineTimesMs.empty());
}

TEST(ChartNotesParserTest, ParsesOsuStandardSlidersAndTaikoDonKat) {
    constexpr std::string_view kStd = R"(osu file format v14
[General]
Mode: 0
[Difficulty]
CircleSize:4
SliderMultiplier:1.4
[TimingPoints]
0,500,4,1,0,100,1,0
[HitObjects]
64,192,1000,1,0
400,192,2000,2,0,L|450:192,2,140
)";
    const ChartNotesTimeline stdTl = parseOsuChartNotes(kStd);
    EXPECT_EQ(stdTl.laneCount, 4);
    EXPECT_EQ(stdTl.modeLabel, "osu!");
    ASSERT_EQ(stdTl.notes.size(), 2u);
    EXPECT_EQ(stdTl.notes[0].column, 0);
    EXPECT_EQ(stdTl.notes[1].column, 3);
    EXPECT_NEAR(stdTl.notes[1].endTimeMs, 3000.0, 1.0); // 2 * 140 / (1.4 * 100) * 500 = 1000 ms

    constexpr std::string_view kTaiko = R"(osu file format v14
[General]
Mode: 1
[HitObjects]
256,192,1000,1,0
256,192,1200,1,2
256,192,1400,1,8
)";
    const ChartNotesTimeline tkTl = parseOsuChartNotes(kTaiko);
    EXPECT_TRUE(tkTl.isTaiko);
    ASSERT_EQ(tkTl.notes.size(), 3u);
    EXPECT_EQ(tkTl.notes[0].kind, 0); // Don
    EXPECT_EQ(tkTl.notes[1].kind, 1); // Kat (whistle)
    EXPECT_EQ(tkTl.notes[2].kind, 1); // Kat (clap)
}

TEST(ChartNotesParserTest, ParsesMalodyQuaverAndStepManiaCharts) {
    constexpr std::string_view kMc = R"json({
        "meta": { "version": "Extra", "mode_ext": { "column": 4 } },
        "time": [ { "beat": [0, 0, 1], "bpm": 120.0 } ],
        "note": [
            { "beat": [0, 0, 1], "sound": "song.ogg", "type": 1, "offset": 0 },
            { "beat": [2, 0, 1], "column": 0 },
            { "beat": [4, 0, 1], "endbeat": [6, 0, 1], "column": 3 }
        ]
    })json";
    const ChartNotesTimeline mc = parseMalodyChartNotes(kMc);
    EXPECT_EQ(mc.laneCount, 4);
    EXPECT_EQ(mc.difficultyName, "Extra");
    ASSERT_EQ(mc.notes.size(), 2u);
    EXPECT_NEAR(mc.notes[0].timeMs, 1000.0, 0.5);
    EXPECT_NEAR(mc.notes[1].timeMs, 2000.0, 0.5);
    EXPECT_NEAR(mc.notes[1].endTimeMs, 3000.0, 0.5);

    constexpr std::string_view kQua = R"(Mode: Keys7
DifficultyName: Insane
TimingPoints:
- StartTime: 0
  Bpm: 150
HitObjects:
- StartTime: 1000
  Lane: 4
- StartTime: 1500
  Lane: 7
  EndTime: 2200
)";
    const ChartNotesTimeline qua = parseQuaverChartNotes(kQua);
    EXPECT_EQ(qua.laneCount, 7);
    ASSERT_EQ(qua.notes.size(), 2u);
    EXPECT_EQ(qua.notes[0].column, 3);
    EXPECT_EQ(qua.notes[1].column, 6);
    EXPECT_DOUBLE_EQ(qua.notes[1].endTimeMs, 2200.0);

    constexpr std::string_view kSm = R"(#OFFSET:0.000;
#BPMS:0.000=120.000;
#NOTES:
     dance-single:
     :
     Challenge:
     12:
     0,0,0,0,0:
1000
0200
0300
0001
;
)";
    const ChartNotesTimeline sm = parseStepManiaChartNotes(kSm);
    EXPECT_EQ(sm.laneCount, 4);
    ASSERT_EQ(sm.notes.size(), 3u);
    EXPECT_NEAR(sm.notes[0].timeMs, 0.0, 0.5);
    EXPECT_NEAR(sm.notes[1].timeMs, 500.0, 0.5);
    EXPECT_NEAR(sm.notes[1].endTimeMs, 1000.0, 0.5);
    EXPECT_NEAR(sm.notes[2].timeMs, 1500.0, 0.5);
}

} // namespace
} // namespace opus::sources
