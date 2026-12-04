// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/sources/OsuHitsoundParser.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

namespace opus::sources {
namespace {

TEST(OsuHitsoundParser, ParsesTimingVolumesBitmasksAndMergesChords) {
    static constexpr const char* kOsu = R"(osu file format v14

[General]
AudioFilename: song.mp3

[TimingPoints]
0,500,4,1,0,60,1,0
1000,-100,4,1,0,90,0,0

[HitObjects]
64,192,500,1,0,0:0:0:0:
192,192,501,1,2,0:0:0:0:
320,192,1000,1,4,0:0:0:0:
448,192,1250,1,8,0:0:0:0:
)";

    const auto events = parseOsuHitsounds(kOsu);
    ASSERT_EQ(events.size(), 3u);

    // 500 ms & 501 ms (within 3 ms chord window) merge into one Normal|Whistle hit at 60% volume.
    EXPECT_NEAR(events[0].timeSeconds, 0.500, 1e-6);
    EXPECT_EQ(events[0].mask, static_cast<std::uint8_t>(kHitSoundNormal | kHitSoundWhistle));
    EXPECT_NEAR(events[0].volume, 0.60f, 1e-3f);

    // 1000 ms switches to 90% timing point volume and triggers Finish.
    EXPECT_NEAR(events[1].timeSeconds, 1.000, 1e-6);
    EXPECT_EQ(events[1].mask, static_cast<std::uint8_t>(kHitSoundNormal | kHitSoundFinish));
    EXPECT_NEAR(events[1].volume, 0.90f, 1e-3f);

    // 1250 ms triggers Clap.
    EXPECT_NEAR(events[2].timeSeconds, 1.250, 1e-6);
    EXPECT_EQ(events[2].mask, static_cast<std::uint8_t>(kHitSoundNormal | kHitSoundClap));
    EXPECT_NEAR(events[2].volume, 0.90f, 1e-3f);
}

TEST(OsuHitsoundParser, FindsMatchingBeatmapNextToAudioFile) {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "opus_hitsound_find_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    {
        std::ofstream a(dir / "other.osu", std::ios::binary | std::ios::trunc);
        a << "osu file format v14\n[General]\nAudioFilename: different.mp3\n[HitObjects]\n"
             "64,192,100,1,0\n64,192,200,1,0\n64,192,300,1,0\n";
    }
    {
        std::ofstream b(dir / "match.osu", std::ios::binary | std::ios::trunc);
        b << "osu file format v14\n[General]\nAudioFilename: target.mp3\n[HitObjects]\n"
             "64,192,400,1,2\n64,192,800,1,8\n";
    }

    const auto events = findOsuHitsoundsForAudio(dir / "target.mp3");
    ASSERT_EQ(events.size(), 2u);
    EXPECT_NEAR(events[0].timeSeconds, 0.400, 1e-6);
    EXPECT_NEAR(events[1].timeSeconds, 0.800, 1e-6);

    fs::remove_all(dir, ec);
}

TEST(OsuHitsoundParser, ResolvesBeatmapCustomSamplesPriorityAndStoryboardEvents) {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "opus_hitsound_custom_resolve_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "sfx", ec);

    // Create minimal beatmap hitsound files (including a 44-byte silent wav dummy for normal-hitnormal).
    auto touch = [](const fs::path& p) {
        std::ofstream f(p, std::ios::binary | std::ios::trunc);
        f << "RIFF";
    };
    touch(dir / "soft-hitnormal.wav");
    touch(dir / "soft-hitclap2.ogg");
    touch(dir / "drum-hitwhistle.wav");
    touch(dir / "piano_c4.wav");
    touch(dir / "sfx" / "boom.ogg");

    static constexpr const char* kOsu = R"(osu file format v14

[General]
AudioFilename: song.mp3
SampleSet: Soft

[Events]
Sample,1500,0,"sfx/boom.ogg",80
Sample,1600,0,"missing.wav",100

[TimingPoints]
0,500,4,0,1,70,1,0
1000,-100,4,2,2,85,0,0

[HitObjects]
64,192,200,1,2,0:3:0:0:
128,192,500,128,0,900:0:0:0:95:piano_c4.wav
256,192,1000,1,8,0:0:0:0:
320,192,1200,1,0,0:0:0:0:
)";

    const OsuBeatmapHitsounds resolved = resolveOsuBeatmapHitsounds(kOsu, dir);
    EXPECT_TRUE(resolved.hasCustomSamples);
    // 4 hit objects + 1 existing storyboard Sample (missing.wav is dropped).
    ASSERT_EQ(resolved.events.size(), 5u);

    // 200 ms: Soft normal (index 1 -> soft-hitnormal.wav) + Drum whistle (index 1 -> drum-hitwhistle.wav).
    EXPECT_NEAR(resolved.events[0].timeSeconds, 0.200, 1e-6);
    EXPECT_EQ(resolved.events[0].customFileSampleId, -1);
    ASSERT_GE(resolved.events[0].sampleIds[0], 0);
    ASSERT_GE(resolved.events[0].sampleIds[1], 0);
    EXPECT_EQ(resolved.sampleFiles[static_cast<std::size_t>(resolved.events[0].sampleIds[0])].filename(),
              "soft-hitnormal.wav");
    EXPECT_EQ(resolved.sampleFiles[static_cast<std::size_t>(resolved.events[0].sampleIds[1])].filename(),
              "drum-hitwhistle.wav");

    // 500 ms: osu!mania hold with explicit `piano_c4.wav` filename and 95% volume override.
    EXPECT_NEAR(resolved.events[1].timeSeconds, 0.500, 1e-6);
    EXPECT_NEAR(resolved.events[1].volume, 0.95f, 1e-3f);
    ASSERT_GE(resolved.events[1].customFileSampleId, 0);
    EXPECT_EQ(
        resolved.sampleFiles[static_cast<std::size_t>(resolved.events[1].customFileSampleId)].filename(),
        "piano_c4.wav");

    // 1000 ms: Soft index 2 -> soft-hitnormal2 missing (-1 synth fallback), soft-hitclap2.ogg found!
    EXPECT_NEAR(resolved.events[2].timeSeconds, 1.000, 1e-6);
    EXPECT_EQ(resolved.events[2].sampleIds[0], -1);
    ASSERT_GE(resolved.events[2].sampleIds[3], 0);
    EXPECT_EQ(resolved.sampleFiles[static_cast<std::size_t>(resolved.events[2].sampleIds[3])].filename(),
              "soft-hitclap2.ogg");

    // 1500 ms: Storyboard `[Events]` Sample ("sfx/boom.ogg") at 80% volume with mask == 0.
    EXPECT_NEAR(resolved.events[4].timeSeconds, 1.500, 1e-6);
    EXPECT_EQ(resolved.events[4].mask, 0u);
    EXPECT_NEAR(resolved.events[4].volume, 0.80f, 1e-3f);
    ASSERT_GE(resolved.events[4].customFileSampleId, 0);
    EXPECT_EQ(
        resolved.sampleFiles[static_cast<std::size_t>(resolved.events[4].customFileSampleId)].filename(),
        "boom.ogg");

    fs::remove_all(dir, ec);
}

} // namespace
} // namespace opus::sources
