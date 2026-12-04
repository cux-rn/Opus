// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/TestSignalGenerator.h"

#include "opus/audio/Decoder.h"

#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <span>
#include <vector>

namespace opus::audio {
namespace {

std::vector<double> decodeAll(const std::filesystem::path& path, SourceFormat& outFmt) {
    auto dec = Decoder::open(path);
    EXPECT_TRUE(dec.has_value()) << (dec ? "" : dec.error().message);
    if (!dec) {
        return {};
    }
    outFmt = (*dec)->format();
    std::vector<double> out;
    std::vector<double> chunk(4096 * static_cast<std::size_t>(outFmt.channels));
    while (true) {
        auto got = (*dec)->read(chunk);
        EXPECT_TRUE(got.has_value());
        if (!got || *got == 0) {
            break;
        }
        out.insert(out.end(), chunk.begin(),
                   chunk.begin() + static_cast<std::ptrdiff_t>(*got * outFmt.channels));
    }
    return out;
}

TEST(TestSignalGeneratorTest, ParsesKindsAndGeneratesAccurate24BitSignals) {
    TestSignalKind kind = TestSignalKind::Sine1k;
    EXPECT_TRUE(parseTestSignalKind("sine1k", kind) && kind == TestSignalKind::Sine1k);
    EXPECT_TRUE(parseTestSignalKind("lr", kind) && kind == TestSignalKind::LeftRightCheck);
    EXPECT_TRUE(parseTestSignalKind("polarity", kind) && kind == TestSignalKind::PolarityCheck);
    EXPECT_TRUE(parseTestSignalKind("pink", kind) && kind == TestSignalKind::PinkNoise);
    EXPECT_TRUE(parseTestSignalKind("sweep", kind) && kind == TestSignalKind::LogSweep);
    EXPECT_FALSE(parseTestSignalKind("unknown", kind));

    const auto dir = std::filesystem::temp_directory_path() / "opus_test_signal_unit";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);

    // 1. 1 kHz -12 dBFS sine reference (~0.2512 peak, 24-bit / 48 kHz)
    {
        const auto p = dir / "sine1k.wav";
        ASSERT_TRUE(writeTestSignalWav(TestSignalKind::Sine1k, p, 48000).has_value());
        SourceFormat fmt{};
        const auto pcm = decodeAll(p, fmt);
        EXPECT_EQ(fmt.sampleRate, 48000);
        EXPECT_EQ(fmt.channels, 2);
        EXPECT_EQ(fmt.bitsPerSample, 24);
        double peak = 0.0;
        for (double s : pcm) {
            peak = std::max(peak, std::abs(s));
        }
        EXPECT_NEAR(peak, 0.2512, 0.005);
    }

    // 2. Left/Right check: Left-only at 0.5 s, Right-only at 2.5 s
    {
        const auto p = dir / "lr.wav";
        ASSERT_TRUE(writeTestSignalWav(TestSignalKind::LeftRightCheck, p, 48000).has_value());
        SourceFormat fmt{};
        const auto pcm = decodeAll(p, fmt);
        double lFirst = 0.0;
        double rFirst = 0.0;
        for (std::size_t f = 20000; f < 24000; ++f) {
            lFirst = std::max(lFirst, std::abs(pcm[f * 2]));
            rFirst = std::max(rFirst, std::abs(pcm[f * 2 + 1]));
        }
        EXPECT_GT(lFirst, 0.2);
        EXPECT_LT(rFirst, 1e-5);

        double lSecond = 0.0;
        double rSecond = 0.0;
        for (std::size_t f = 115000; f < 120000; ++f) {
            lSecond = std::max(lSecond, std::abs(pcm[f * 2]));
            rSecond = std::max(rSecond, std::abs(pcm[f * 2 + 1]));
        }
        EXPECT_LT(lSecond, 1e-5);
        EXPECT_GT(rSecond, 0.2);
    }

    // 3. Polarity check: in-phase (+1) at 1.0 s, inverted (-1) at 3.5 s
    {
        const auto p = dir / "polarity.wav";
        ASSERT_TRUE(writeTestSignalWav(TestSignalKind::PolarityCheck, p, 48000).has_value());
        SourceFormat fmt{};
        const auto pcm = decodeAll(p, fmt);
        double dotIn = 0.0;
        double dotOut = 0.0;
        for (std::size_t f = 48000; f < 52000; ++f) {
            dotIn += pcm[f * 2] * pcm[f * 2 + 1];
        }
        for (std::size_t f = 168000; f < 172000; ++f) {
            dotOut += pcm[f * 2] * pcm[f * 2 + 1];
        }
        EXPECT_GT(dotIn, 10.0);
        EXPECT_LT(dotOut, -10.0);
    }

    // 4. Pink noise & Log sweep: valid non-clipping 24-bit WAV
    for (const TestSignalKind k : {TestSignalKind::PinkNoise, TestSignalKind::LogSweep}) {
        const auto p = dir / (k == TestSignalKind::PinkNoise ? "pink.wav" : "sweep.wav");
        ASSERT_TRUE(writeTestSignalWav(k, p, 48000).has_value());
        SourceFormat fmt{};
        const auto pcm = decodeAll(p, fmt);
        ASSERT_GT(pcm.size(), 48000u * 4u);
        double peak = 0.0;
        for (double s : pcm) {
            peak = std::max(peak, std::abs(s));
        }
        EXPECT_GT(peak, 0.15);
        EXPECT_LT(peak, 0.99);
    }

    std::filesystem::remove_all(dir, ec);
}

} // namespace
} // namespace opus::audio
