// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/HitsoundSynth.h"

#include <gtest/gtest.h>

#include <cmath>
#include <vector>

namespace opus::audio {
namespace {

TEST(HitsoundSynth, RendersFiniteBoundedProceduralTransientsAtExactTimestamps) {
    constexpr int kRate = 48000;
    constexpr int kChannels = 2;
    HitsoundSynth synth(kRate);
    synth.setEvents({
        {0.050, 1, 1.0f}, // Normal
        {0.150, 2, 0.8f}, // Whistle
        {0.250, 4, 0.9f}, // Finish
        {0.400, 8, 1.0f}, // Clap
    });

    // Render 0.5 seconds in 512-frame chunks (matching Player processing chunks).
    constexpr std::size_t kChunk = 512;
    std::vector<double> full(static_cast<std::size_t>(kRate / 2) * kChannels, 0.0);
    for (std::size_t frame = 0; frame < static_cast<std::size_t>(kRate / 2); frame += kChunk) {
        const std::size_t n = std::min(kChunk, static_cast<std::size_t>(kRate / 2) - frame);
        const double startSec = static_cast<double>(frame) / static_cast<double>(kRate);
        synth.process(std::span<double>(full.data() + frame * kChannels, n * kChannels), kChannels, startSec,
                      0.5);
    }

    // Silence before the first hit at 50 ms (frame 2400).
    for (std::size_t f = 0; f < 2390; ++f) {
        EXPECT_DOUBLE_EQ(full[f * kChannels], 0.0);
    }

    // Every single one of the 4 hit windows must produce crisp, finite, bounded energy.
    const std::array<double, 4> hitTimes{0.050, 0.150, 0.250, 0.400};
    for (double ht : hitTimes) {
        const auto startF = static_cast<std::size_t>(ht * kRate);
        double peak = 0.0;
        for (std::size_t f = startF; f < startF + 1000; ++f) {
            const double l = full[f * kChannels];
            const double r = full[f * kChannels + 1];
            ASSERT_TRUE(std::isfinite(l) && std::isfinite(r));
            EXPECT_DOUBLE_EQ(l, r);
            peak = std::max(peak, std::abs(l));
        }
        EXPECT_GT(peak, 0.02);
        EXPECT_LT(peak, 0.95);
    }

    // Seeking past all events produces exact silence.
    synth.seek(1.0);
    std::vector<double> after(512 * kChannels, 0.0);
    synth.process(after, kChannels, 1.0, 0.5);
    for (double s : after) {
        EXPECT_DOUBLE_EQ(s, 0.0);
    }
}

TEST(HitsoundSynth, PrioritizesBeatmapCustomSamplesResamplesAndHonorsSilentOverrides) {
    constexpr int kRate = 48000;
    constexpr int kChannels = 2;
    HitsoundSynth synth(kRate);

    // Sample 0: constant +0.60 DC pulse at 24 kHz (40 samples -> resampled to ~80 samples at 48 kHz).
    // Sample 1: empty buffer representing an intentional 44-byte silent beatmap `.wav` override.
    HitsoundSynth::SampleBuffer customPulse{24000, std::vector<double>(40, 0.60)};
    HitsoundSynth::SampleBuffer silentDummy{48000, {}};
    synth.setCustomSamples({customPulse, silentDummy});

    HitsoundSynth::Event evCustom{};
    evCustom.timeSeconds = 0.010;
    evCustom.mask = 1;
    evCustom.volume = 1.0f;
    evCustom.sampleIds = {0, -1, -1, -1};

    HitsoundSynth::Event evSilent{};
    evSilent.timeSeconds = 0.030;
    evSilent.mask = 1;
    evSilent.volume = 1.0f;
    evSilent.sampleIds = {1, -1, -1, -1};

    synth.setEvents({evCustom, evSilent});

    std::vector<double> buf(static_cast<std::size_t>(kRate / 10) * kChannels, 0.0);
    synth.process(buf, kChannels, 0.0, 0.5);

    // At 10 ms (frame 480): custom DC pulse scaled by masterGain (0.5) => exact +0.30 for ~80 frames.
    const std::size_t fCustom = 480;
    EXPECT_NEAR(buf[fCustom * kChannels], 0.30, 1e-6);
    EXPECT_NEAR(buf[(fCustom + 60) * kChannels], 0.30, 1e-6);

    // At 30 ms (frame 1440): silent dummy override must remain exact 0.0 (no built-in synth bleed).
    const std::size_t fSilent = 1440;
    for (std::size_t f = fSilent; f < fSilent + 200; ++f) {
        EXPECT_DOUBLE_EQ(buf[f * kChannels], 0.0);
    }

    // Disabling custom sample preference falls back cleanly to built-in procedural synth on both hits.
    synth.setUseCustomSamples(false);
    synth.seek(0.0);
    std::fill(buf.begin(), buf.end(), 0.0);
    synth.process(buf, kChannels, 0.0, 0.5);

    double peakAtSilentSlot = 0.0;
    for (std::size_t f = fSilent; f < fSilent + 400; ++f) {
        peakAtSilentSlot = std::max(peakAtSilentSlot, std::abs(buf[f * kChannels]));
    }
    EXPECT_GT(peakAtSilentSlot, 0.02);
}

} // namespace
} // namespace opus::audio
