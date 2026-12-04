// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/sources/MalodyChartParser.h"

#include <gtest/gtest.h>

namespace opus::sources {
namespace {

TEST(MalodyChartParser, ReadsMetaAndSongFile) {
    const auto chart = parseMalodyText(R"({
        "meta": {"creator": "skalakdl", "version": "VSNS - Dashavatar", "mode": 0,
                 "background": "Brain%20Power.jpg", "id": 155690,
                 "song": {"id": 39332, "title": "Brain Power", "artist": "myukke",
                          "file": "1778112279122.mp3", "bpm": 170.8}},
        "time": [{"beat": [0, 0, 1], "bpm": 170.8}],
        "note": [{"beat": [0, 0, 1], "type": 1, "sound": "other.ogg", "offset": 170}]
    })");
    ASSERT_TRUE(chart.has_value()) << chart.error().message;
    EXPECT_EQ(chart->format, ChartFormat::Malody);
    EXPECT_EQ(chart->title, "Brain Power");
    EXPECT_EQ(chart->artist, "myukke");
    EXPECT_EQ(chart->version, "VSNS - Dashavatar");
    EXPECT_EQ(chart->creator, "skalakdl");
    EXPECT_EQ(chart->audioFile, "1778112279122.mp3");
    EXPECT_EQ(chart->background, "Brain Power.jpg");
    EXPECT_NEAR(chart->mainBpm, 170.8, 1e-9);
    EXPECT_EQ(chart->beatmapId, 155690);
    EXPECT_EQ(chart->beatmapSetId, 39332);
}

TEST(MalodyChartParser, FallsBackToTheSoundNote) {
    const auto chart = parseMalodyText(R"({"meta": {"song": {"title": "t"}},
        "time": [{"beat": [0,0,1], "bpm": 138}],
        "note": [{"beat": [0,0,1], "column": 1}, {"beat": [0,0,1], "type": 1, "sound": "1727451116.ogg"}]})");
    ASSERT_TRUE(chart.has_value());
    EXPECT_EQ(chart->audioFile, "1727451116.ogg");
    EXPECT_NEAR(chart->mainBpm, 138.0, 1e-9);
}

TEST(MalodyChartParser, ToleratesUnexpectedTypes) {
    // Wrong types must not throw; they read as missing.
    const auto chart = parseMalodyText(R"({"meta": {"mode": "zero", "song": {"title": 5, "bpm": "fast"}}})");
    ASSERT_TRUE(chart.has_value());
    EXPECT_TRUE(chart->title.empty());
    EXPECT_EQ(chart->mode, 0);
    EXPECT_EQ(chart->mainBpm, 0.0);
}

TEST(MalodyChartParser, RejectsInvalidInput) {
    EXPECT_FALSE(parseMalodyText("not json").has_value());
    EXPECT_FALSE(parseMalodyText("[1, 2]").has_value());
    EXPECT_FALSE(parseMalodyText(R"({"time": []})").has_value());
}

TEST(MalodyChartParser, ComputesDurationAcrossBpmChanges) {
    const auto chart = parseMalodyText(R"({
        "meta": { "mode": 0, "song": { "title": "BPM Test", "file": "song.ogg", "bpm": 120 } },
        "time": [
            { "beat": [0, 0, 1], "bpm": 120 },
            { "beat": [60, 0, 1], "bpm": 180 }
        ],
        "note": [
            { "beat": [0, 0, 1], "sound": "song.ogg", "type": 1 },
            { "beat": [10, 0, 1], "column": 0 },
            { "beat": [100, 0, 1], "endbeat": [120, 0, 1], "column": 1 }
        ]
    })");
    ASSERT_TRUE(chart.has_value());
    // 60 beats @ 120 BPM = 30.0 s + 60 beats @ 180 BPM = 20.0 s -> 50.0 s.
    EXPECT_NEAR(chart->durationSeconds, 50.0, 1e-3);
}

TEST(MalodyChartParser, ExtractsAlignedTimingPoints) {
    // Malody `type: 1` audio note `offset` uses the StepMania sign convention:
    // negative offset (-282) means 282 ms audio lead-in before beat 0 (+282 ms in audio time);
    // positive offset (+88) shifts beat 0 to -88 ms in audio time.
    const auto pts = parseMalodyTimingPointsText(R"({
        "meta": { "mode": 0, "song": { "title": "Timing Test", "file": "audio.ogg", "bpm": 180 } },
        "time": [
            { "beat": [0, 0, 1], "bpm": 180.0 },
            { "beat": [36, 0, 1], "bpm": 150.0 }
        ],
        "note": [
            { "beat": [0, 0, 1], "sound": "audio.ogg", "offset": -282, "type": 1 }
        ]
    })");
    ASSERT_EQ(pts.size(), 2u);
    EXPECT_NEAR(pts[0].timeMs, 282.0, 1e-6);
    EXPECT_NEAR(pts[0].beatLengthMs, 60000.0 / 180.0, 1e-6);
    // 36 beats @ 180 BPM = 12000 ms after beat 0 -> 12282 ms.
    EXPECT_NEAR(pts[1].timeMs, 12282.0, 1e-6);
    EXPECT_NEAR(pts[1].beatLengthMs, 60000.0 / 150.0, 1e-6);

    const auto posOffPts = parseMalodyTimingPointsText(R"({
        "meta": { "mode": 0, "song": { "title": "Positive Offset", "file": "audio.ogg", "bpm": 130 } },
        "time": [
            { "beat": [0, 0, 1], "bpm": 130.0 }
        ],
        "note": [
            { "beat": [0, 0, 1], "sound": "audio.ogg", "offset": 88, "type": 1 }
        ]
    })");
    ASSERT_EQ(posOffPts.size(), 1u);
    EXPECT_NEAR(posOffPts[0].timeMs, -88.0, 1e-6);
}

} // namespace
} // namespace opus::sources
