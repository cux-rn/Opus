// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/ParametricEq.h"

#include <gtest/gtest.h>

#include <cmath>
#include <vector>

namespace opus::audio {
namespace {

constexpr double kPi = 3.14159265358979323846;

double measureSineGainDb(ParametricEq& eq, int sampleRate, double freqHz) {
    eq.reset();
    constexpr int kChannels = 2;
    const std::size_t frames = static_cast<std::size_t>(sampleRate); // 1 second
    std::vector<double> buf(frames * kChannels);
    for (std::size_t i = 0; i < frames; ++i) {
        const double s = 0.25 * std::sin(2.0 * kPi * freqHz * static_cast<double>(i) / sampleRate);
        buf[i * 2] = s;
        buf[i * 2 + 1] = s;
    }
    eq.process(buf);
    // Measure steady-state RMS in the second half.
    double inSq = 0.0;
    double outSq = 0.0;
    for (std::size_t i = frames / 2; i < frames; ++i) {
        const double ref = 0.25 * std::sin(2.0 * kPi * freqHz * static_cast<double>(i) / sampleRate);
        inSq += ref * ref;
        outSq += buf[i * 2] * buf[i * 2];
    }
    return 10.0 * std::log10(outSq / inSq);
}

TEST(ParametricEq, DisabledOrFlatIsBitExactPassThrough) {
    ParametricEq eq(48000, 2);
    EqSettings settings;
    settings.enabled = true;
    settings.bands = defaultTenBandEq();
    EXPECT_FALSE(settings.isActive());

    eq.setSettings(settings);
    EXPECT_FALSE(eq.isActive());
    std::vector<double> audio = {0.123456789, -0.987654321, 0.5, -0.25};
    const auto original = audio;
    eq.process(audio);
    EXPECT_EQ(audio, original);
}

TEST(ParametricEq, PeakingFilterMatchesAnalyticalAndEmpiricalGain) {
    constexpr int kRate = 48000;
    ParametricEq eq(kRate, 2);
    EqSettings settings;
    settings.enabled = true;
    settings.preampDb = -2.0;
    settings.bands = {{true, FilterType::Peaking, 1000.0, 6.0, 1.41}};
    eq.setSettings(settings);
    ASSERT_TRUE(eq.isActive());

    // At 1 kHz: -2 dB preamp + 6 dB peak = +4 dB.
    EXPECT_NEAR(eq.magnitudeDbAt(1000.0), 4.0, 0.05);
    EXPECT_NEAR(measureSineGainDb(eq, kRate, 1000.0), 4.0, 0.08);
    // Far away at 80 Hz: only the -2 dB preamp applies.
    EXPECT_NEAR(eq.magnitudeDbAt(80.0), -2.0, 0.1);
    EXPECT_NEAR(measureSineGainDb(eq, kRate, 80.0), -2.0, 0.12);
}

TEST(ParametricEq, LowShelfAndHighShelfMatchAnalyticalResponse) {
    constexpr int kRate = 48000;
    ParametricEq eq(kRate, 2);
    EqSettings settings;
    settings.enabled = true;
    settings.bands = {
        {true, FilterType::LowShelf, 100.0, 4.5, 0.707},
        {true, FilterType::HighShelf, 8000.0, -3.0, 0.707},
    };
    eq.setSettings(settings);

    EXPECT_NEAR(measureSineGainDb(eq, kRate, 30.0), eq.magnitudeDbAt(30.0), 0.15);
    EXPECT_NEAR(measureSineGainDb(eq, kRate, 1000.0), eq.magnitudeDbAt(1000.0), 0.1);
    EXPECT_NEAR(measureSineGainDb(eq, kRate, 14000.0), eq.magnitudeDbAt(14000.0), 0.15);
}

TEST(ParametricEq, ParsesAutoEqAndEqualizerApoText) {
    constexpr std::string_view kApo = R"(
# AutoEq Sennheiser HD 600
Preamp: -4.2 dB
Filter 1: ON LSC Fc 105 Hz Gain 3.5 dB Q 0.71
Filter 2: ON PK Fc 240 Hz Gain -1.8 dB Q 1.40
Filter 3: OFF PK Fc 1000 Hz Gain 5.0 dB Q 2.00
Filter 4: ON HSC Fc 10000 Hz Gain 2.1 dB Q 0.70
)";
    const EqSettings parsed = parseEqualizerApo(kApo);
    EXPECT_TRUE(parsed.enabled);
    EXPECT_DOUBLE_EQ(parsed.preampDb, -4.2);
    ASSERT_EQ(parsed.bands.size(), 4u);
    EXPECT_EQ(parsed.bands[0].type, FilterType::LowShelf);
    EXPECT_DOUBLE_EQ(parsed.bands[0].frequencyHz, 105.0);
    EXPECT_DOUBLE_EQ(parsed.bands[0].gainDb, 3.5);
    EXPECT_DOUBLE_EQ(parsed.bands[0].q, 0.71);
    EXPECT_TRUE(parsed.bands[0].enabled);

    EXPECT_EQ(parsed.bands[1].type, FilterType::Peaking);
    EXPECT_DOUBLE_EQ(parsed.bands[1].gainDb, -1.8);

    EXPECT_FALSE(parsed.bands[2].enabled);
    EXPECT_EQ(parsed.bands[3].type, FilterType::HighShelf);
    EXPECT_DOUBLE_EQ(parsed.bands[3].frequencyHz, 10000.0);
}

TEST(ParametricEq, RecommendsExactAntiClippingPreampAcrossOverlappingBoosts) {
    // Flat or cut-only EQ needs 0.0 dB preamp.
    EqSettings cutOnly;
    cutOnly.enabled = true;
    cutOnly.bands = {
        {true, FilterType::Peaking, 250.0, -4.0, 1.4},
        {true, FilterType::HighShelf, 8000.0, -2.5, 0.707},
    };
    EXPECT_DOUBLE_EQ(ParametricEq::recommendedPreampDb(cutOnly, 48000), 0.0);

    // Two overlapping peaking boosts sum higher than either band individually; recommendedPreampDb
    // must pull the peak down to <= 0.0 dBFS at every audible frequency.
    EqSettings boosted;
    boosted.enabled = true;
    boosted.bands = {
        {true, FilterType::Peaking, 100.0, 4.0, 1.0},
        {true, FilterType::Peaking, 160.0, 3.5, 1.0},
        {true, FilterType::Peaking, 4000.0, 2.0, 8.0}, // narrow high-Q peak
    };
    const double rec = ParametricEq::recommendedPreampDb(boosted, 48000);
    EXPECT_LT(rec, -4.5); // overlapping 100 Hz + 160 Hz exceeds single-band 4.0 dB
    EXPECT_GE(rec, -12.0);

    boosted.preampDb = rec;
    for (double f : {30.0, 80.0, 100.0, 125.0, 160.0, 250.0, 1000.0, 4000.0, 12000.0}) {
        EXPECT_LE(ParametricEq::magnitudeDbAt(boosted, 48000, f), 0.05);
    }

    // Extreme boosts clamp safely to the UI slider minimum (-12.0 dB).
    EqSettings extreme;
    extreme.enabled = true;
    extreme.bands = {
        {true, FilterType::Peaking, 60.0, 12.0, 0.7},
        {true, FilterType::LowShelf, 100.0, 8.0, 0.707},
    };
    EXPECT_DOUBLE_EQ(ParametricEq::recommendedPreampDb(extreme, 48000), -12.0);
}

TEST(ParametricEq, SoloBandIsolatesCenterFrequencyAndRejectsDistantTones) {
    EqSettings s;
    s.enabled = true;
    s.bands = defaultTenBandEq();
    s.bands[5].frequencyHz = 1000.0;
    s.bands[5].q = 4.0;
    s.soloBandIndex = 5;

    EXPECT_TRUE(s.isActive());
    EXPECT_NEAR(ParametricEq::magnitudeDbAt(s, 48000, 1000.0), 0.0, 0.15);
    EXPECT_LT(ParametricEq::magnitudeDbAt(s, 48000, 125.0), -20.0);
    EXPECT_LT(ParametricEq::magnitudeDbAt(s, 48000, 8000.0), -20.0);

    ParametricEq eq(48000, 2);
    eq.setSettings(s);
    const double passGain = measureSineGainDb(eq, 48000, 1000.0);
    const double rejectLow = measureSineGainDb(eq, 48000, 125.0);
    EXPECT_NEAR(passGain, 0.0, 0.25);
    EXPECT_LT(rejectLow, -20.0);
}

} // namespace
} // namespace opus::audio
