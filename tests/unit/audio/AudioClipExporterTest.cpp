// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/AudioClipExporter.h"

#include "ToneWav.h"
#include "opus/audio/Decoder.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <numbers>
#include <vector>

namespace opus::audio {
namespace {

TEST(AudioClipExporterTest, RendersClipRangeAtSpeedAndAppliesVocalRemoverTo24BitWav) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto dir = std::filesystem::temp_directory_path() / ("opus_clip_export_" + std::to_string(stamp));
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);

    constexpr int kRate = 48000;
    constexpr std::int64_t kFrames = kRate; // 1.0 s centered 1 kHz vocal tone
    const auto srcWav = test::writeWav(
        dir / "source.wav", 0, kRate,
        [](std::int64_t i, int) {
            const double s = 0.5 * std::sin(2.0 * std::numbers::pi * 1000.0 * static_cast<double>(i) / kRate);
            return static_cast<std::int16_t>(std::lround(s * 32767.0));
        },
        kFrames);

    // 1. Export [0.25 s, 0.75 s] (0.5 s) at 1.25x Nightcore -> expected ~0.40 s output.
    const auto speedOut = dir / "clip_125x.wav";
    ClipExportOptions opts{};
    opts.sourcePath = srcWav;
    opts.outputPath = speedOut;
    opts.startSeconds = 0.25;
    opts.endSeconds = 0.75;
    opts.speed = 1.25;
    opts.preservePitch = false;

    const auto res = exportProcessedWav(opts);
    ASSERT_TRUE(res.has_value()) << res.error().message;
    EXPECT_EQ(res->sampleRate, kRate);
    EXPECT_EQ(res->channels, 2);
    EXPECT_NEAR(res->durationSeconds, 0.40, 0.05);

    auto dec = Decoder::open(speedOut);
    ASSERT_TRUE(dec.has_value()) << dec.error().message;
    EXPECT_EQ((*dec)->format().bitsPerSample, 24);
    EXPECT_EQ((*dec)->format().sampleRate, kRate);

    // 2. Export with Bass-Protected Vocal Remover enabled -> 1 kHz centered tone attenuated by >20 dB.
    const auto karaokeOut = dir / "clip_karaoke.wav";
    ClipExportOptions karaokeOpts{};
    karaokeOpts.sourcePath = srcWav;
    karaokeOpts.outputPath = karaokeOut;
    karaokeOpts.spatial.vocalRemover = true;
    const auto kRes = exportProcessedWav(karaokeOpts);
    ASSERT_TRUE(kRes.has_value()) << kRes.error().message;

    auto kDec = Decoder::open(karaokeOut);
    ASSERT_TRUE(kDec.has_value()) << kDec.error().message;
    std::vector<double> samples(kFrames * 2, 0.0);
    auto got = (*kDec)->read(samples);
    ASSERT_TRUE(got.has_value());
    ASSERT_GT(*got, static_cast<std::size_t>(kRate / 2));

    double sumSq = 0.0;
    const std::size_t start = (*got) / 2;
    for (std::size_t i = start; i < *got; ++i) {
        sumSq += samples[i * 2] * samples[i * 2];
    }
    const double outRms = std::sqrt(sumSq / static_cast<double>(*got - start));
    const double inRms = 0.5 / std::numbers::sqrt2;
    EXPECT_LT(outRms / inRms, 0.10);

    // 3. Reject overwriting source file (Golden Rule #6).
    ClipExportOptions badOpts{};
    badOpts.sourcePath = srcWav;
    badOpts.outputPath = srcWav;
    EXPECT_FALSE(exportProcessedWav(badOpts).has_value());

    std::filesystem::remove_all(dir, ec);
}

} // namespace
} // namespace opus::audio
