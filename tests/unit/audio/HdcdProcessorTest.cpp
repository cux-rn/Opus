// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/HdcdProcessor.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace opus::audio {
namespace {

constexpr double kPi = 3.14159265358979323846;

/// Encodes a 48-bit HDCD Type B command (`0x7e0fa006` + `control` + `~control`) into the LSB
/// stream of `stereo` starting at `startFrame`, applying the Pacific Microsonics LFSR scrambler
/// `b[k] = w[k] ^ b[k-5] ^ b[k-23]` so `wbits == window ^ (window >> 5) ^ (window >> 23)`.
void embedAuthenticHdcdTypeBPacket(std::vector<double>& stereo, std::size_t startFrame,
                                   std::uint8_t controlByte) {
    const std::uint64_t plain = (0x7e0fa006ULL << 16) | (static_cast<std::uint64_t>(controlByte) << 8) |
                                static_cast<std::uint64_t>(static_cast<std::uint8_t>(~controlByte));
    std::uint64_t hist = 0;
    for (std::size_t p = startFrame - 23; p < startFrame; ++p) {
        const auto s16 =
            static_cast<std::int16_t>(std::clamp(std::llrint(stereo[p * 2] * 32768.0), -32768LL, 32767LL));
        hist = (hist << 1) | static_cast<std::uint64_t>(s16 & 1);
    }
    for (int i = 0; i < 48; ++i) {
        const std::uint64_t wBit = (plain >> (47 - i)) & 1u;
        const std::uint64_t bBit = wBit ^ ((hist >> 4) & 1u) ^ ((hist >> 22) & 1u);
        hist = (hist << 1) | bBit;
        const std::size_t f = startFrame + static_cast<std::size_t>(i);
        for (int ch = 0; ch < 2; ++ch) {
            const std::size_t idx = f * 2 + static_cast<std::size_t>(ch);
            auto s16 =
                static_cast<std::int16_t>(std::clamp(std::llrint(stereo[idx] * 32768.0), -32768LL, 32767LL));
            s16 = static_cast<std::int16_t>((s16 & ~1) | static_cast<int>(bBit));
            stereo[idx] = static_cast<double>(s16) / 32768.0;
        }
    }
}

TEST(HdcdProcessorTest, EligibilityChecksLossless16BitCdAnd48kOnly) {
    SourceFormat cd;
    cd.lossless = true;
    cd.floatingPoint = false;
    cd.bitsPerSample = 16;
    cd.sampleRate = 44100;
    cd.channels = 2;
    EXPECT_TRUE(HdcdProcessor::isEligible(cd));

    SourceFormat pcm48 = cd;
    pcm48.sampleRate = 48000;
    EXPECT_TRUE(HdcdProcessor::isEligible(pcm48));

    SourceFormat hiRes = cd;
    hiRes.bitsPerSample = 24;
    EXPECT_FALSE(HdcdProcessor::isEligible(hiRes));

    SourceFormat rate96 = cd;
    rate96.sampleRate = 96000;
    EXPECT_FALSE(HdcdProcessor::isEligible(rate96));

    SourceFormat lossy = cd;
    lossy.lossless = false;
    EXPECT_FALSE(HdcdProcessor::isEligible(lossy));

    SourceFormat dsd = cd;
    dsd.bitsPerSample = 0;
    EXPECT_FALSE(HdcdProcessor::isEligible(dsd));
}

TEST(HdcdProcessorTest, NonHdcd16BitStreamStaysBitExactAndUndetected) {
    HdcdProcessor proc(44100, 2);
    ASSERT_TRUE(proc.valid());

    constexpr std::size_t kFrames = 4096;
    std::vector<double> samples(kFrames * 2);
    for (std::size_t i = 0; i < kFrames; ++i) {
        const auto l = static_cast<std::int16_t>(
            std::llrint(0.8 * 32767.0 * std::sin(2.0 * kPi * 1000.0 * static_cast<double>(i) / 44100.0)));
        const auto r = static_cast<std::int16_t>(
            std::llrint(0.6 * 32767.0 * std::cos(2.0 * kPi * 440.0 * static_cast<double>(i) / 44100.0)));
        samples[i * 2] = static_cast<double>(l) / 32768.0;
        samples[i * 2 + 1] = static_cast<double>(r) / 32768.0;
    }
    const std::vector<double> original = samples;

    proc.process(samples);
    EXPECT_FALSE(proc.status().detected);
    EXPECT_FALSE(proc.status().peakExtend);
    EXPECT_FALSE(proc.status().lleActive);

    // Every single sample must stay bit-for-bit identical (zero -6 dB loss on standard CDs).
    ASSERT_EQ(samples.size(), original.size());
    for (std::size_t i = 0; i < samples.size(); ++i) {
        EXPECT_DOUBLE_EQ(samples[i], original[i]);
    }
}

TEST(HdcdProcessorTest, DetectsAuthenticHdcdPacketAndExpandsPeaks) {
    HdcdProcessor proc(44100, 2);
    ASSERT_TRUE(proc.valid());

    constexpr std::size_t kFrames = 4096;
    std::vector<double> samples(kFrames * 2);
    for (std::size_t i = 0; i < kFrames; ++i) {
        // Near-full-scale 1 kHz sine so Peak Extend (+6 dB inverse soft-limiter) visibly expands peaks.
        const auto s = static_cast<std::int16_t>(
            std::llrint(0.99 * 32767.0 * std::sin(2.0 * kPi * 1000.0 * static_cast<double>(i) / 44100.0)));
        samples[i * 2] = static_cast<double>(s) / 32768.0;
        samples[i * 2 + 1] = static_cast<double>(s) / 32768.0;
    }

    // Embed authentic Pacific Microsonics Type B packet (control = 0x10: Peak Extend ON, gain = 0).
    embedAuthenticHdcdTypeBPacket(samples, 128, 0x10u);

    proc.process(samples);
    EXPECT_TRUE(proc.status().detected);
    EXPECT_TRUE(proc.status().peakExtend);

    // Verify peaks after the packet expand substantially past the non-PE -6 dB baseline (0.5 * 0.99 = 0.495).
    double maxAfter = 0.0;
    for (std::size_t i = 1000 * 2; i < samples.size(); ++i) {
        maxAfter = std::max(maxAfter, std::abs(samples[i]));
    }
    EXPECT_GT(maxAfter, 0.70);
}

} // namespace
} // namespace opus::audio
