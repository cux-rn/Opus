// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/SampleConvert.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

namespace opus::audio {
namespace {

// The decoder scales an integer sample s of b bits to s / 2^(b-1); the player keeps it as float.
// Converting back must give s exactly, for every value, or exclusive mode is not bit-perfect.

TEST(SampleConvert, EverySixteenBitValueRoundTrips) {
    std::vector<float> in;
    for (int s = -32768; s <= 32767; ++s) {
        in.push_back(static_cast<float>(static_cast<double>(s) / 32768.0));
    }
    std::vector<std::int16_t> out(in.size());
    convertFromFloat(in, out.data(), DeviceSampleType::Int16);
    for (std::size_t i = 0; i < out.size(); ++i) {
        ASSERT_EQ(out[i], static_cast<int>(i) - 32768);
    }
}

TEST(SampleConvert, EveryTwentyFourBitValueRoundTripsLeftJustified) {
    constexpr int kMin = -8388608;
    constexpr int kCount = 1 << 24;
    std::vector<float> in(kCount);
    for (int i = 0; i < kCount; ++i) {
        in[static_cast<std::size_t>(i)] = static_cast<float>(static_cast<double>(kMin + i) / 8388608.0);
    }
    std::vector<std::int32_t> out(in.size());
    convertFromFloat(in, out.data(), DeviceSampleType::Int24In32);
    for (int i = 0; i < kCount; ++i) {
        ASSERT_EQ(out[static_cast<std::size_t>(i)], (kMin + i) * 256) << "24-bit value " << kMin + i;
    }
}

TEST(SampleConvert, TwentyFourBitSourcesSurviveAThirtyTwoBitDevice) {
    const std::vector<float> in{-1.0f, -0.5f, 0.0f, 1.0f / 8388608.0f, 8388607.0f / 8388608.0f};
    std::vector<std::int32_t> out(in.size());
    convertFromFloat(in, out.data(), DeviceSampleType::Int32);
    EXPECT_EQ(out[0], INT32_MIN);
    EXPECT_EQ(out[1], -1073741824);
    EXPECT_EQ(out[2], 0);
    EXPECT_EQ(out[3], 256);
    EXPECT_EQ(out[4], 8388607 * 256);
}

TEST(SampleConvert, OverloadsClampInsteadOfWrapping) {
    const std::vector<float> in{1.5f, -1.5f, 1.0f};
    std::vector<std::int16_t> s16(in.size());
    convertFromFloat(in, s16.data(), DeviceSampleType::Int16);
    EXPECT_EQ(s16[0], 32767);
    EXPECT_EQ(s16[1], -32768);
    EXPECT_EQ(s16[2], 32767);

    std::vector<std::int32_t> s32(in.size());
    convertFromFloat(in, s32.data(), DeviceSampleType::Int32);
    EXPECT_EQ(s32[0], INT32_MAX);
    EXPECT_EQ(s32[1], INT32_MIN);
    EXPECT_EQ(s32[2], INT32_MAX);
}

TEST(SampleConvert, FloatIsCopiedUnchanged) {
    const std::vector<float> in{0.25f, -0.75f, 1.0e-7f};
    std::vector<float> out(in.size());
    convertFromFloat(in, out.data(), DeviceSampleType::Float32);
    EXPECT_EQ(out, in);
}

} // namespace
} // namespace opus::audio
