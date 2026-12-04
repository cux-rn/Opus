// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/library/RateTokens.h"

#include <gtest/gtest.h>

namespace opus::library {
namespace {

void expectAudioRate(const char* name, double rate, int rule) {
    const auto token = rateFromAudioName(name);
    ASSERT_TRUE(token.has_value()) << name;
    EXPECT_NEAR(token->rate, rate, 1e-9) << name;
    EXPECT_EQ(token->rule, rule) << name;
}

void expectVersionRate(const char* version, double rate) {
    const auto token = rateFromVersion(version);
    ASSERT_TRUE(token.has_value()) << version;
    EXPECT_NEAR(token->rate, rate, 1e-9) << version;
}

// Every example below is a real naming pattern from LIBRARY_MODEL §1 and §5.3.
TEST(RateTokens, AudioNames) {
    expectAudioRate("audio105.mp3", 1.05, 3);
    expectAudioRate("audio120.mp3", 1.20, 3);
    expectAudioRate("audio 1.100x (pitch raised).mp3", 1.1, 1);
    expectAudioRate("fakepromisecut 1.100x (pitch raised).mp3", 1.1, 1);
    expectAudioRate("0.8.ogg", 0.8, 4);
    expectAudioRate("1.3.ogg", 1.3, 4);
    expectAudioRate("audio_1.5_P.mp3", 1.5, 5);
    expectAudioRate("audio_1.05.mp3", 1.05, 5);
    expectAudioRate("a reyvateil's curse_1.18.mp3", 1.18, 5);
}

TEST(RateTokens, AudioNamesWithoutRate) {
    EXPECT_FALSE(rateFromAudioName("audio.mp3").has_value());
    EXPECT_FALSE(rateFromAudioName("1738510056.ogg").has_value());
    EXPECT_FALSE(rateFromAudioName("easy2.mp3").has_value());
    EXPECT_FALSE(rateFromAudioName("lil boom - already dead instrumental.mp3").has_value());
    EXPECT_FALSE(rateFromAudioName("audio999.mp3").has_value()); // 9.99x is out of range
}

TEST(RateTokens, VersionNames) {
    expectVersionRate("Lost Age [1.05x Rate]", 1.05);
    expectVersionRate("Multiverse [x1.05] (184bpm)", 1.05);
    expectVersionRate("Omae Wa Mou 1,1x", 1.1);
    expectVersionRate("Eternity 1.1x (210bpm)", 1.1);
    expectVersionRate("[Lv4]Anomaly Lynessa's [1.24x]", 1.24);
    expectVersionRate("4K - Jake [0.8]", 0.8);
    EXPECT_EQ(rateFromVersion("4K - Jake [0.8]")->rule, 6);
    EXPECT_FALSE(rateFromVersion("Insane").has_value());
    EXPECT_FALSE(rateFromVersion("(4DM2023 GF RC1) Horie Yui - The World's End").has_value());
}

TEST(RateTokens, BpmAndHints) {
    EXPECT_NEAR(bpmFromName("Multiverse [x1.05] (184bpm)").value_or(0), 184.0, 1e-9);
    EXPECT_EQ(pitchHint("audio 1.100x (pitch raised).mp3"), PitchMode::Raised);
    EXPECT_EQ(pitchHint("audio_1.5_P.mp3"), PitchMode::Raised);
    EXPECT_EQ(pitchHint("Hard DT"), PitchMode::Preserved);
    EXPECT_EQ(pitchHint("audio105.mp3"), PitchMode::Unknown);
    EXPECT_EQ(cutHint("Kick Back (TV Size)"), CutHint::TvSize);
    EXPECT_EQ(cutHint("Song (Cut Ver.)"), CutHint::Cut);
    EXPECT_EQ(cutHint("Song (Extended Mix)"), CutHint::Extended);
    EXPECT_EQ(cutHint("Fly Me To The Moon"), CutHint::None);
}

} // namespace
} // namespace opus::library
