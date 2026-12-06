// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/LoudnessAnalyzer.h"

#include "ToneWav.h"
#include "opus/audio/AudioMetrics.h"

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <vector>

namespace opus::audio {
namespace {

TEST(LoudnessAnalyzer, MeasuresStandard1kHzStereoSineAccurately) {
    // ITU-R BS.1770-4 reference: a 0 dBFS (peak = 1.0) 1 kHz stereo sine wave has +0.691 dB
    // K-weighting gain at 1 kHz, cancelling the -0.691 offset so integrated loudness is 0.00 LUFS.
    constexpr int kRate = 48000;
    constexpr int kChannels = 2;
    constexpr std::size_t kTotalFrames = kRate * 2; // 2.0 seconds

    LoudnessAnalyzer analyzer(kRate, kChannels);
    std::vector<double> pcm(kTotalFrames * kChannels);
    for (std::size_t i = 0; i < kTotalFrames; ++i) {
        const double s = std::sin(2.0 * std::numbers::pi * 1000.0 * static_cast<double>(i) / kRate);
        pcm[i * 2] = s;
        pcm[i * 2 + 1] = s;
    }
    analyzer.process(pcm, kTotalFrames);
    const LoudnessResult res = analyzer.finish();
    ASSERT_TRUE(res.valid);
    EXPECT_NEAR(res.integratedLufs, 0.0, 0.1);
    EXPECT_NEAR(res.replayGainDb, -18.0 - res.integratedLufs, 0.01);
    EXPECT_NEAR(res.samplePeak, 1.0, 0.005);
}

TEST(LoudnessAnalyzer, RelativeGateIgnoresQuietTailAndSilenceReturnsInvalid) {
    constexpr int kRate = 44100;
    LoudnessAnalyzer silent(kRate, 2);
    std::vector<double> zeros(kRate * 2, 0.0);
    silent.process(zeros, kRate);
    EXPECT_FALSE(silent.finish().valid);

    // 1 s loud (-6 dBFS sine) + 2 s very quiet (-36 dBFS sine): relative gate (-10 LU) drops the
    // quiet tail so integrated loudness stays near the loud segment.
    LoudnessAnalyzer gated(kRate, 2);
    std::vector<double> loud(kRate * 2);
    std::vector<double> quiet(kRate * 2 * 2);
    for (std::size_t i = 0; i < kRate; ++i) {
        const double s = 0.5 * std::sin(2.0 * std::numbers::pi * 1000.0 * static_cast<double>(i) / kRate);
        loud[i * 2] = s;
        loud[i * 2 + 1] = s;
    }
    for (std::size_t i = 0; i < kRate * 2; ++i) {
        const double s = 0.015 * std::sin(2.0 * std::numbers::pi * 1000.0 * static_cast<double>(i) / kRate);
        quiet[i * 2] = s;
        quiet[i * 2 + 1] = s;
    }
    gated.process(loud, kRate);
    gated.process(quiet, kRate * 2);
    const LoudnessResult res = gated.finish();
    ASSERT_TRUE(res.valid);
    EXPECT_GT(res.integratedLufs, -8.5);
    EXPECT_LT(res.integratedLufs, -5.5);
}

TEST(LoudnessAnalyzer, AnalyzesWavFileEndToEnd) {
    const auto path = std::filesystem::path(testing::TempDir()) / "opus_loudness_test.wav";
    test::writeToneWav(path, 0, test::kToneRate * 2);
    const auto res = LoudnessAnalyzer::analyzeFile(path);
    std::error_code ec;
    std::filesystem::remove(path, ec);

    ASSERT_TRUE(res.has_value()) << res.error().message;
    EXPECT_TRUE(res->valid);
    // 0.5 amplitude 440 Hz stereo sine -> ~-6.7 LUFS -> ReplayGain ~ -11.3 dB to reach -18 LUFS.
    EXPECT_NEAR(res->integratedLufs, -6.7, 0.7);
    EXPECT_NEAR(res->samplePeak, 0.5, 0.01);
}

TEST(AudioMetrics, MeasuresTruePeakDynamicRangeAndClipping) {
    constexpr int kRate = 48000;
    constexpr int kChannels = 2;

    // 1. High-dynamic-range signal: quiet body (0.10 amp) with two short 0.90 transient peaks
    // across 6 seconds (two 3-second DR blocks) -> DR should be clearly > 10 dB and 0 clips.
    AudioMetricsAnalyzer dynamicAnalyzer(kRate, kChannels);
    const std::size_t totalFrames = static_cast<std::size_t>(kRate) * 6;
    std::vector<double> dynPcm(totalFrames * kChannels);
    for (std::size_t i = 0; i < totalFrames; ++i) {
        const double amp = ((i >= 1000 && i < 1200) || (i >= static_cast<std::size_t>(kRate) * 3 + 1000 &&
                                                        i < static_cast<std::size_t>(kRate) * 3 + 1200))
                               ? 0.90
                               : 0.10;
        const double s = amp * std::sin(2.0 * std::numbers::pi * 1000.0 * static_cast<double>(i) / kRate);
        dynPcm[i * 2] = s;
        dynPcm[i * 2 + 1] = s;
    }
    dynamicAnalyzer.process(dynPcm, totalFrames);
    const AudioQualityReport dynRep = dynamicAnalyzer.finish();
    ASSERT_TRUE(dynRep.valid);
    EXPECT_GT(dynRep.dynamicRangeDb, 12.0);
    EXPECT_EQ(dynRep.clippedSamples, 0u);
    EXPECT_GT(dynRep.truePeakDbtp, -1.5);

    // 2. Hard-clipped full-scale square wave -> clippedSamples must be > 0 and DR near 0.
    AudioMetricsAnalyzer clippedAnalyzer(kRate, kChannels);
    std::vector<double> clipPcm(static_cast<std::size_t>(kRate) * kChannels);
    for (std::size_t i = 0; i < static_cast<std::size_t>(kRate); ++i) {
        const double s = (i % 100 < 50) ? 1.0 : -1.0;
        clipPcm[i * 2] = s;
        clipPcm[i * 2 + 1] = s;
    }
    clippedAnalyzer.process(clipPcm, kRate);
    const AudioQualityReport clipRep = clippedAnalyzer.finish();
    ASSERT_TRUE(clipRep.valid);
    EXPECT_GT(clipRep.clippedSamples, 1000u);
    EXPECT_LT(clipRep.dynamicRangeDb, 2.0);
}

TEST(AudioMetrics, DistinguishesFullBandFromLowPassCutoff) {
    constexpr int kRate = 44100;
    constexpr int kChannels = 2;
    constexpr std::size_t kFrames = kRate * 2;

    // Signal A: mid-band 1 kHz + 20.5 kHz full-band content -> cutoff >= 19.5 kHz, not brickwalled.
    AudioMetricsAnalyzer fullBand(kRate, kChannels);
    std::vector<double> pcmFull(kFrames * kChannels);
    for (std::size_t i = 0; i < kFrames; ++i) {
        const double t = static_cast<double>(i) / kRate;
        const double s = 0.4 * std::sin(2.0 * std::numbers::pi * 1000.0 * t) +
                         0.08 * std::sin(2.0 * std::numbers::pi * 20500.0 * t);
        pcmFull[i * 2] = s;
        pcmFull[i * 2 + 1] = s;
    }
    fullBand.process(pcmFull, kFrames);
    const AudioQualityReport repFull = fullBand.finish();
    ASSERT_TRUE(repFull.valid);
    EXPECT_GT(repFull.spectralCutoffHz, 19500.0);
    EXPECT_FALSE(repFull.brickwallCutoff);

    // Signal B: mid-band 1 kHz + 15.8 kHz (simulating 128 kbps MP3 brickwall) -> cutoff ~15.8 kHz.
    AudioMetricsAnalyzer lossyShelf(kRate, kChannels);
    std::vector<double> pcmShelf(kFrames * kChannels);
    for (std::size_t i = 0; i < kFrames; ++i) {
        const double t = static_cast<double>(i) / kRate;
        const double s = 0.4 * std::sin(2.0 * std::numbers::pi * 1000.0 * t) +
                         0.08 * std::sin(2.0 * std::numbers::pi * 15800.0 * t);
        pcmShelf[i * 2] = s;
        pcmShelf[i * 2 + 1] = s;
    }
    lossyShelf.process(pcmShelf, kFrames);
    const AudioQualityReport repShelf = lossyShelf.finish();
    ASSERT_TRUE(repShelf.valid);
    EXPECT_GT(repShelf.spectralCutoffHz, 14500.0);
    EXPECT_LT(repShelf.spectralCutoffHz, 17500.0);
    EXPECT_TRUE(repShelf.brickwallCutoff);
}

TEST(AudioMetrics, VerifiesFlacStreaminfoMd5AndDetectsMismatch) {
    // Construct a minimal, RFC 9639 valid 16-bit mono 44.1 kHz FLAC file containing 16 constant
    // samples of 4096 (0x1000) with a verbatim subframe + CRC-8 + CRC-16.
    auto crc8 = [](const std::uint8_t* data, std::size_t len) -> std::uint8_t {
        std::uint8_t c = 0;
        for (std::size_t i = 0; i < len; ++i) {
            c ^= data[i];
            for (int b = 0; b < 8; ++b) {
                c = (c & 0x80) ? static_cast<std::uint8_t>((c << 1) ^ 0x07)
                               : static_cast<std::uint8_t>(c << 1);
            }
        }
        return c;
    };
    auto crc16 = [](const std::uint8_t* data, std::size_t len) -> std::uint16_t {
        std::uint16_t c = 0;
        for (std::size_t i = 0; i < len; ++i) {
            c ^= static_cast<std::uint16_t>(data[i]) << 8;
            for (int b = 0; b < 8; ++b) {
                c = (c & 0x8000) ? static_cast<std::uint16_t>((c << 1) ^ 0x8005)
                                 : static_cast<std::uint16_t>(c << 1);
            }
        }
        return c;
    };
    auto buildFlac = [&](const std::array<std::uint8_t, 16>& md5) {
        std::vector<std::uint8_t> bytes = {'f', 'L', 'a', 'C', 0x80, 0x00, 0x00, 0x22};
        // STREAMINFO (34 bytes): min/max block=16, min/max frame=0, rate=44100 (0x0AC44), ch=1, bps=16, n=16
        const std::array<std::uint8_t, 18> si = {
            0x00, 0x10, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x0A, 0xC4, 0x40, 0xF0, 0x00, 0x00, 0x00, 0x10,
        };
        bytes.insert(bytes.end(), si.begin(), si.end());
        bytes.insert(bytes.end(), md5.begin(), md5.end());

        // Single FLAC frame: sync FFF8, blocksize=8-bit (0x6) | rate=44.1k (0x9), ch=mono(0) | bps=16(4)<<1 =
        // 0x08, frameNo=0, blocksize-1=15, CRC-8, subframe header=0x02 (verbatim), 16x big-endian 0x1000,
        // CRC-16.
        const std::size_t frameStart = bytes.size();
        const std::array<std::uint8_t, 6> fhdr = {0xFF, 0xF8, 0x69, 0x08, 0x00, 0x0F};
        bytes.insert(bytes.end(), fhdr.begin(), fhdr.end());
        bytes.push_back(crc8(bytes.data() + frameStart, fhdr.size()));
        bytes.push_back(0x02); // Verbatim subframe, no wasted bits
        for (int i = 0; i < 16; ++i) {
            bytes.push_back(0x10);
            bytes.push_back(0x00);
        }
        const std::uint16_t fCrc = crc16(bytes.data() + frameStart, bytes.size() - frameStart);
        bytes.push_back(static_cast<std::uint8_t>(fCrc >> 8));
        bytes.push_back(static_cast<std::uint8_t>(fCrc & 0xFF));
        return bytes;
    };

    // Exact MD5 of 16 little-endian int16 samples of value 4096 (0x1000).
    const std::array<std::uint8_t, 16> validMd5 = {0x72, 0x88, 0x68, 0x10, 0xB6, 0x99, 0x60, 0x53,
                                                   0xCE, 0xE1, 0xD0, 0xCA, 0x45, 0xAA, 0x3B, 0x36};
    auto badMd5 = validMd5;
    badMd5[0] ^= 0xFF;

    const auto goodPath = std::filesystem::path(testing::TempDir()) / "opus_flac_md5_ok.flac";
    const auto badPath = std::filesystem::path(testing::TempDir()) / "opus_flac_md5_bad.flac";
    {
        const auto goodBytes = buildFlac(validMd5);
        std::ofstream out(goodPath, std::ios::binary);
        out.write(reinterpret_cast<const char*>(goodBytes.data()),
                  static_cast<std::streamsize>(goodBytes.size()));
    }
    {
        const auto badBytes = buildFlac(badMd5);
        std::ofstream out(badPath, std::ios::binary);
        out.write(reinterpret_cast<const char*>(badBytes.data()),
                  static_cast<std::streamsize>(badBytes.size()));
    }

    const auto goodRep = AudioMetricsAnalyzer::analyzeFile(goodPath);
    const auto badRep = AudioMetricsAnalyzer::analyzeFile(badPath);
    std::error_code ec;
    std::filesystem::remove(goodPath, ec);
    std::filesystem::remove(badPath, ec);

    ASSERT_TRUE(goodRep.has_value()) << goodRep.error().message;
    EXPECT_EQ(goodRep->flacMd5Status, FlacMd5Status::Verified);
    ASSERT_TRUE(badRep.has_value()) << badRep.error().message;
    EXPECT_EQ(badRep->flacMd5Status, FlacMd5Status::Mismatch);
}

TEST(AudioMetrics, GeneratesSpectrogramConcentratedAtToneFrequency) {
    constexpr int kRate = 48000;
    constexpr std::size_t kFrames = 48000; // 1 second
    std::vector<double> stereo(kFrames * 2);
    for (std::size_t i = 0; i < kFrames; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(kRate);
        const double s = 0.5 * std::sin(2.0 * std::numbers::pi * 12000.0 * t); // exact half-Nyquist!
        stereo[i * 2] = s;
        stereo[i * 2 + 1] = s;
    }

    AudioMetricsAnalyzer analyzer(kRate, 2);
    analyzer.process(stereo, kFrames);
    const AudioQualityReport report = analyzer.finish();
    ASSERT_TRUE(report.valid);
    ASSERT_EQ(report.spectrogramWidth, 240);
    ASSERT_EQ(report.spectrogramHeight, 96);
    ASSERT_EQ(report.spectrogram.size(), 240u * 96u);

    // 12 kHz at 48 kHz SR = 0.5 * Nyquist -> middle row (~47-48) should be very bright,
    // while low (~2 kHz, row 88) and near-Nyquist (~22 kHz, row 8) should stay dark.
    const std::size_t midCol = 120;
    const int midEnergy =
        std::max(report.spectrogram[47 * 240 + midCol], report.spectrogram[48 * 240 + midCol]);
    const int lowEnergy = report.spectrogram[88 * 240 + midCol];
    const int highEnergy = report.spectrogram[8 * 240 + midCol];
    EXPECT_GT(midEnergy, 200);
    EXPECT_LT(lowEnergy, 40);
    EXPECT_LT(highEnergy, 40);
}

TEST(LoudnessAnalyzer, AnalyzeAlbumComputesTrueCrossTrackGatedLoudness) {
    const auto quietPath = std::filesystem::path(testing::TempDir()) / "opus_album_quiet.wav";
    const auto loudPath = std::filesystem::path(testing::TempDir()) / "opus_album_loud.wav";
    constexpr std::int64_t kFrames = test::kToneRate * 2; // 2 s each

    // Quiet track: 0.05 amplitude (~-26.7 LUFS); Loud track: 0.50 amplitude (~-6.7 LUFS).
    test::writeWav(quietPath, 0, kFrames, [](std::int64_t i, int) {
        const double v =
            0.05 * std::sin(2.0 * std::numbers::pi * 440.0 * static_cast<double>(i) / test::kToneRate);
        return static_cast<std::int16_t>(std::lround(v * 32767.0));
    });
    test::writeToneWav(loudPath, 0, kFrames);

    const auto res = LoudnessAnalyzer::analyzeAlbum({quietPath, loudPath});
    std::error_code ec;
    std::filesystem::remove(quietPath, ec);
    std::filesystem::remove(loudPath, ec);

    ASSERT_TRUE(res.has_value()) << res.error().message;
    ASSERT_EQ(res->tracks.size(), 2u);
    ASSERT_TRUE(res->tracks[0].valid);
    ASSERT_TRUE(res->tracks[1].valid);
    ASSERT_TRUE(res->album.valid);

    // Track 1 is ~20 dB louder than Track 0.
    EXPECT_GT(res->tracks[1].integratedLufs - res->tracks[0].integratedLufs, 18.0);
    // True BS.1770-4 cross-track gating drops quiet blocks >10 LU below ungated mean,
    // so the true album integrated loudness stays near the loud track (well above naive arithmetic average).
    const double naiveAvg = 0.5 * (res->tracks[0].integratedLufs + res->tracks[1].integratedLufs);
    EXPECT_GT(res->album.integratedLufs, naiveAvg + 5.0);
    EXPECT_NEAR(res->album.integratedLufs, res->tracks[1].integratedLufs, 1.0);
    EXPECT_NEAR(res->album.samplePeak, 0.5, 0.01);
}

TEST(LoudnessAnalyzer, SinglePassDetailedAndChunkedStereoMonoAreBitExact) {
    // Verify stereo and mono register fast-paths match across irregular chunk boundaries.
    constexpr int kRate = 48000;
    constexpr std::size_t kFrames = kRate * 2; // 2 s (20 sub-blocks)
    std::vector<double> stereo(kFrames * 2);
    std::vector<double> mono(kFrames);
    for (std::size_t i = 0; i < kFrames; ++i) {
        const double l = 0.4 * std::sin(2.0 * std::numbers::pi * 1000.0 * static_cast<double>(i) / kRate);
        const double r = 0.25 * std::cos(2.0 * std::numbers::pi * 440.0 * static_cast<double>(i) / kRate);
        stereo[i * 2] = l;
        stereo[i * 2 + 1] = r;
        mono[i] = l;
    }

    LoudnessAnalyzer stereoAll(kRate, 2);
    stereoAll.process(stereo, kFrames);
    LoudnessAnalyzer stereoChunked(kRate, 2);
    for (std::size_t pos = 0; pos < kFrames;) {
        const std::size_t n = std::min<std::size_t>(1777, kFrames - pos);
        stereoChunked.process(std::span<const double>(stereo.data() + pos * 2, n * 2), n);
        pos += n;
    }
    EXPECT_DOUBLE_EQ(stereoAll.finish().integratedLufs, stereoChunked.finish().integratedLufs);
    EXPECT_DOUBLE_EQ(stereoAll.finish().samplePeak, stereoChunked.finish().samplePeak);
    EXPECT_EQ(stereoAll.gatingBlocks().size(), stereoChunked.gatingBlocks().size());

    LoudnessAnalyzer monoAll(kRate, 1);
    monoAll.process(mono, kFrames);
    LoudnessAnalyzer monoChunked(kRate, 1);
    for (std::size_t pos = 0; pos < kFrames;) {
        const std::size_t n = std::min<std::size_t>(1331, kFrames - pos);
        monoChunked.process(std::span<const double>(mono.data() + pos, n), n);
        pos += n;
    }
    EXPECT_DOUBLE_EQ(monoAll.finish().integratedLufs, monoChunked.finish().integratedLufs);
    EXPECT_DOUBLE_EQ(monoAll.finish().samplePeak, monoChunked.finish().samplePeak);

    // Verify single-pass analyzeFileDetailed + finishFromBlocks matches analyzeAlbum bit-exact.
    const auto p1 = std::filesystem::path(testing::TempDir()) / "opus_singlepass_1.wav";
    const auto p2 = std::filesystem::path(testing::TempDir()) / "opus_singlepass_2.wav";
    test::writeToneWav(p1, 0, test::kToneRate * 2);
    test::writeWav(p2, 0, test::kToneRate * 2, [](std::int64_t i, int) {
        const double v =
            0.2 * std::sin(2.0 * std::numbers::pi * 880.0 * static_cast<double>(i) / test::kToneRate);
        return static_cast<std::int16_t>(std::lround(v * 32767.0));
    });

    const auto d1 = LoudnessAnalyzer::analyzeFileDetailed(p1);
    const auto d2 = LoudnessAnalyzer::analyzeFileDetailed(p2);
    const auto alb = LoudnessAnalyzer::analyzeAlbum({p1, p2});
    std::error_code ec;
    std::filesystem::remove(p1, ec);
    std::filesystem::remove(p2, ec);

    ASSERT_TRUE(d1.has_value());
    ASSERT_TRUE(d2.has_value());
    ASSERT_TRUE(alb.has_value());
    std::vector<double> pooled = d1->gatingBlocks;
    pooled.insert(pooled.end(), d2->gatingBlocks.begin(), d2->gatingBlocks.end());
    const LoudnessResult manualAlb =
        LoudnessAnalyzer::finishFromBlocks(pooled, std::max(d1->track.samplePeak, d2->track.samplePeak));
    EXPECT_DOUBLE_EQ(manualAlb.integratedLufs, alb->album.integratedLufs);
    EXPECT_DOUBLE_EQ(manualAlb.replayGainDb, alb->album.replayGainDb);
    EXPECT_DOUBLE_EQ(manualAlb.samplePeak, alb->album.samplePeak);
}

} // namespace
} // namespace opus::audio
