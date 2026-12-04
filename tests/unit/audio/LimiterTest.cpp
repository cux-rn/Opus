// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/Limiter.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <random>
#include <vector>

namespace opus::audio {
namespace {

constexpr int kRate = 48000;
constexpr int kChannels = 2;

std::vector<double> limited(Limiter& limiter, std::vector<double> samples, std::size_t blockFrames = 512) {
    for (std::size_t pos = 0; pos < samples.size(); pos += blockFrames * kChannels) {
        const std::size_t n = std::min(blockFrames * kChannels, samples.size() - pos);
        limiter.process(std::span<double>(samples.data() + pos, n));
    }
    return samples;
}

/// Stereo signal from a per-frame, per-channel formula.
template <typename Fn>
std::vector<double> signal(std::size_t frames, Fn value) {
    std::vector<double> out(frames * kChannels);
    for (std::size_t i = 0; i < frames; ++i) {
        for (int c = 0; c < kChannels; ++c) {
            out[i * kChannels + static_cast<std::size_t>(c)] = value(i, c);
        }
    }
    return out;
}

double sine(std::size_t i, double hz, double amplitude, double phase = 0.0) {
    return amplitude * std::sin(2.0 * std::numbers::pi * hz * static_cast<double>(i) / kRate + phase);
}

TEST(Limiter, BelowTheCeilingTheOutputIsTheInputDelayedBitForBit) {
    Limiter limiter(kRate, kChannels);
    // 2 ms look-ahead at 48 kHz, plus the true-peak detector's 16 frames.
    EXPECT_EQ(limiter.latencyFrames(), 96 + 16 - 1);
    const auto in = signal(kRate, [](std::size_t i, int c) { return sine(i, 1000.0 + 500.0 * c, 0.5); });
    const auto out = limited(limiter, in);
    const auto delay = static_cast<std::size_t>(limiter.latencyFrames()) * kChannels;
    for (std::size_t s = 0; s < out.size(); ++s) {
        ASSERT_EQ(out[s], s < delay ? 0.0 : in[s - delay]) << "sample " << s;
    }
}

TEST(Limiter, NoSampleEverExceedsTheCeilingAndTheClampIsNeverNeeded) {
    Limiter limiter(kRate, kChannels);
    std::mt19937 rng(7);
    std::uniform_real_distribution<double> noise(-4.0, 4.0); // up to +12 dB over full scale
    const auto in =
        signal(2 * kRate, [&](std::size_t i, int) { return 0.5 * noise(rng) + sine(i, 80.0, 2.0); });
    const auto out = limited(limiter, in);
    double peak = 0.0;
    for (const double v : out) {
        peak = std::max(peak, std::abs(v));
    }
    EXPECT_LE(peak, limiter.ceiling());
    EXPECT_GT(peak, 0.9 * limiter.ceiling()); // and it does not throw the headroom away
    EXPECT_EQ(limiter.clampedSamples(), 0u);
}

TEST(Limiter, CatchesPeaksBetweenSamples) {
    // A quarter-rate sine at 45°: every sample is ±0.707, but the waveform peaks at ±1.0
    // halfway between them. Only true-peak detection sees that.
    const auto in =
        signal(kRate, [](std::size_t i, int) { return sine(i, kRate / 4.0, 1.0, std::numbers::pi / 4); });

    Limiter samplePeak(kRate, kChannels, {.truePeak = false});
    const auto untouched = limited(samplePeak, in);
    const auto d = static_cast<std::size_t>(samplePeak.latencyFrames()) * kChannels;
    EXPECT_EQ(untouched[kRate], in[kRate - d]);

    Limiter truePeak(kRate, kChannels);
    const auto out = limited(truePeak, in);
    double samplePeakOut = 0.0;
    for (std::size_t s = out.size() / 2; s < out.size(); ++s) { // steady state
        samplePeakOut = std::max(samplePeakOut, std::abs(out[s]));
    }
    // The output is the same sine scaled, so its true peak is the sample peak / sin(45°).
    const double truePeakDb = 20.0 * std::log10(samplePeakOut / std::sin(std::numbers::pi / 4));
    EXPECT_LE(truePeakDb, -1.0 + 0.1);
    EXPECT_GE(truePeakDb, -1.0 - 0.5);
}

TEST(Limiter, AnIsolatedPeakLandsExactlyOnTheCeiling) {
    Limiter limiter(kRate, kChannels);
    constexpr std::size_t kAt = 1000;
    const auto in = signal(4000, [](std::size_t i, int) { return i == kAt ? 2.0 : 0.0; });
    const auto out = limited(limiter, in);
    const std::size_t at = kAt + static_cast<std::size_t>(limiter.latencyFrames());
    for (std::size_t i = 0; i < out.size() / kChannels; ++i) {
        const double v = out[i * kChannels];
        if (i == at) {
            EXPECT_NEAR(v, limiter.ceiling(), 1e-12); // reduced to the ceiling, not below it
        } else {
            ASSERT_EQ(v, 0.0) << "frame " << i;
        }
    }
}

TEST(Limiter, ReleaseIsGradualAndEndsAtUnityGain) {
    Limiter limiter(kRate, kChannels); // 80 ms release
    constexpr std::size_t kDrop = kRate / 2;
    const auto in = signal(2 * kRate, [](std::size_t i, int) { return i < kDrop ? 4.0 : 0.25; });
    const auto out = limited(limiter, in);
    const auto delay = static_cast<std::size_t>(limiter.latencyFrames());
    auto gainAfter = [&](double ms) {
        const std::size_t frame = kDrop + delay + static_cast<std::size_t>(ms * kRate / 1000.0);
        return out[frame * kChannels] / 0.25;
    };
    const double reduced = limiter.ceiling() / 4.0; // about 0.22 while loud
    // Just before the drop. (The step up from silence at the start overshoots in the true-peak
    // interpolator, so the limiter briefly cut a little deeper; by now that has released.)
    EXPECT_NEAR(out[(kDrop - 1) * kChannels] / 4.0, reduced, 1e-4);
    EXPECT_LE(out[(kDrop - 1) * kChannels], limiter.ceiling());
    // Exponential return, 1 - (1 - 0.22) * e^(-t / 80 ms), a few ms late (look-ahead windows).
    EXPECT_GT(gainAfter(10), reduced);
    EXPECT_LT(gainAfter(10), 0.45);
    EXPECT_GT(gainAfter(80), 0.60);
    EXPECT_LT(gainAfter(80), 0.80);
    EXPECT_EQ(out[out.size() - 1], 0.25); // long after: exactly unity again
}

TEST(Limiter, OneGainForAllChannels) {
    Limiter limiter(kRate, kChannels);
    const auto in = signal(
        kRate, [](std::size_t i, int c) { return c == 0 ? sine(i, 300.0, 2.0) : sine(i, 1700.0, 0.1); });
    const auto out = limited(limiter, in);
    const auto delay = static_cast<std::size_t>(limiter.latencyFrames());
    int compared = 0;
    for (std::size_t i = delay; i < out.size() / kChannels; ++i) {
        const double l = in[(i - delay) * kChannels];
        const double r = in[(i - delay) * kChannels + 1];
        if (std::abs(l) > 1e-3 && std::abs(r) > 1e-3) {
            ASSERT_NEAR(out[i * kChannels] / l, out[i * kChannels + 1] / r, 1e-9) << "frame " << i;
            ++compared;
        }
    }
    EXPECT_GT(compared, kRate / 2);
}

TEST(Limiter, ResetForgetsTheLoudPast) {
    Limiter limiter(kRate, kChannels);
    (void)limited(limiter, signal(kRate / 5, [](std::size_t i, int) { return sine(i, 440.0, 3.0); }));
    limiter.reset();
    const auto quiet = signal(kRate / 5, [](std::size_t i, int) { return sine(i, 440.0, 0.3); });
    const auto out = limited(limiter, quiet);
    const auto delay = static_cast<std::size_t>(limiter.latencyFrames()) * kChannels;
    for (std::size_t s = 0; s < out.size(); ++s) {
        ASSERT_EQ(out[s], s < delay ? 0.0 : quiet[s - delay]) << "sample " << s;
    }
}

TEST(Limiter, BlockSizeDoesNotChangeTheResult) {
    std::mt19937 rng(11);
    std::uniform_real_distribution<double> noise(-3.0, 3.0);
    const auto in = signal(kRate / 2, [&](std::size_t, int) { return noise(rng); });
    Limiter whole(kRate, kChannels);
    Limiter pieces(kRate, kChannels);
    EXPECT_EQ(limited(whole, in, in.size()), limited(pieces, in, 37));
}

TEST(Limiter, DynamicCeilingUpdateEnforcesExactNewPeakLimit) {
    Limiter limiter(kRate, kChannels);
    limiter.setCeilingDb(-0.3);
    const double expected03 = std::pow(10.0, -0.3 / 20.0);
    EXPECT_NEAR(limiter.ceiling(), expected03, 1e-12);

    const auto loud = signal(kRate / 4, [](std::size_t i, int) { return sine(i, 1000.0, 2.0); });
    const auto out = limited(limiter, loud);
    double peak = 0.0;
    for (double s : out) {
        peak = std::max(peak, std::abs(s));
    }
    EXPECT_LE(peak, expected03 + 1e-9);
    EXPECT_GT(peak, expected03 * 0.95);
    EXPECT_EQ(limiter.clampedSamples(), 0u);
}

} // namespace
} // namespace opus::audio
