// SPDX-License-Identifier: GPL-3.0-or-later
#include "ToneWav.h"
#include "opus/audio/Convolver.h"
#include "opus/audio/Crossfeed.h"
#include "opus/audio/Dither.h"
#include "opus/audio/Resampler.h"
#include "opus/audio/SilenceTrimmer.h"
#include "opus/audio/SpectrumAnalyzer.h"
#include "opus/audio/TimeStretcher.h"
#include "opus/audio/WaveformExtractor.h"

#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <numbers>
#include <vector>

namespace opus::audio {
namespace {

TEST(SpectrumAnalyzer, DetectsSineFrequencyInExpectedLogBandAndDecaysOnSilence) {
    SpectrumAnalyzer analyzer(32);
    constexpr int kRate = 48000;
    std::vector<float> sine(SpectrumAnalyzer::kFftSize);
    for (std::size_t i = 0; i < sine.size(); ++i) {
        sine[i] = 0.7f * static_cast<float>(std::sin(2.0 * std::numbers::pi * 1000.0 *
                                                     static_cast<double>(i) / static_cast<double>(kRate)));
    }
    for (int iter = 0; iter < 6; ++iter) {
        analyzer.analyze(sine, kRate);
    }
    const auto bands = analyzer.bands();
    ASSERT_EQ(bands.size(), 32u);

    std::size_t peakIdx = 0;
    float peakVal = 0.0f;
    for (std::size_t i = 0; i < bands.size(); ++i) {
        EXPECT_GE(bands[i], 0.0f);
        EXPECT_LE(bands[i], 1.0f);
        if (bands[i] > peakVal) {
            peakVal = bands[i];
            peakIdx = i;
        }
    }
    // 1000 Hz on log2(32..16000) sits roughly around band 17..20.
    EXPECT_GT(peakVal, 0.75f);
    EXPECT_GE(peakIdx, 15u);
    EXPECT_LE(peakIdx, 22u);

    // Silence decays bars cleanly toward zero.
    for (int iter = 0; iter < 40; ++iter) {
        analyzer.decay();
    }
    for (float v : analyzer.bands()) {
        EXPECT_LT(v, 0.05f);
    }
}

TEST(SpectrumAnalyzer, ExtractsTriggeredOscilloscopeWaveformFromSine) {
    SpectrumAnalyzer analyzer(32);
    constexpr int kRate = 48000;
    std::vector<float> sine(SpectrumAnalyzer::kFftSize);
    for (std::size_t i = 0; i < sine.size(); ++i) {
        // 400 Hz sine completes ~2.1 cycles across the 256-sample oscilloscope window.
        sine[i] = 0.8f * static_cast<float>(std::sin(2.0 * std::numbers::pi * 400.0 * static_cast<double>(i) /
                                                         static_cast<double>(kRate) +
                                                     1.3));
    }
    analyzer.analyze(sine, kRate);

    const auto osc = analyzer.oscilloscope();
    ASSERT_EQ(osc.size(), SpectrumAnalyzer::kOscilloscopePoints);
    // Triggered at a rising zero-crossing so the first point is positive.
    EXPECT_GT(osc[0], 0.0f);

    float minVal = 1.0f;
    float maxVal = -1.0f;
    for (float s : osc) {
        minVal = std::min(minVal, s);
        maxVal = std::max(maxVal, s);
    }
    EXPECT_GT(maxVal, 0.70f);
    EXPECT_LT(minVal, -0.70f);

    analyzer.reset();
    for (float s : analyzer.oscilloscope()) {
        EXPECT_FLOAT_EQ(s, 0.0f);
    }
}

TEST(WaveformExtractor, ComputesDynamicEnvelopeAndRespectsCueRange) {
    const auto dir = std::filesystem::temp_directory_path() / "opus_waveform_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);

    // 1.0 second stereo WAV: first 0.5 s quiet (0.12), second 0.5 s loud (0.85).
    const auto wavPath = test::writeWav(
        dir / "dynamic.wav", 0, 44100,
        [](std::int64_t i, int) {
            const double amp = i < 22050 ? 0.12 : 0.85;
            const double v =
                amp * std::sin(2.0 * std::numbers::pi * 440.0 * static_cast<double>(i) / 44100.0);
            return static_cast<std::int16_t>(std::lround(v * 32767.0));
        },
        44100);

    const auto peaks = extractWaveformPeaks(wavPath, 32);
    ASSERT_TRUE(peaks.has_value()) << peaks.error().message;
    ASSERT_EQ(peaks->size(), 32u);

    double quietAvg = 0.0;
    double loudAvg = 0.0;
    for (std::size_t i = 0; i < 14; ++i) {
        quietAvg += (*peaks)[i];
    }
    for (std::size_t i = 18; i < 32; ++i) {
        loudAvg += (*peaks)[i];
    }
    quietAvg /= 14.0;
    loudAvg /= 14.0;
    EXPECT_GT(loudAvg, 0.90);
    EXPECT_LT(quietAvg, 0.40);
    EXPECT_GT(loudAvg, quietAvg * 2.0);

    // CUE subrange covering only the quiet first half normalizes uniformly near 1.0.
    const auto cueQuiet = extractWaveformPeaks(wavPath, 16, 0.0, 0.45);
    ASSERT_TRUE(cueQuiet.has_value()) << cueQuiet.error().message;
    ASSERT_EQ(cueQuiet->size(), 16u);
    EXPECT_GT((*cueQuiet)[8], 0.85f);

    std::filesystem::remove_all(dir, ec);
}

TEST(Crossfeed, BlendsOppositeChannelLowFrequenciesAndPreservesBypass) {
    Crossfeed cf(48000, 2);

    // Off + centered balance must leave signal bit-for-bit untouched.
    SpatialSettings off{};
    EXPECT_FALSE(off.isActive());
    cf.setSettings(off);
    std::vector<double> stereo(2048 * 2, 0.0);
    for (std::size_t i = 0; i < 2048; ++i) {
        stereo[i * 2] = 0.8 * std::sin(2.0 * std::numbers::pi * 150.0 * static_cast<double>(i) / 48000.0);
        stereo[i * 2 + 1] = 0.0; // Left-only low frequency
    }
    const std::vector<double> original = stereo;
    cf.process(stereo);
    EXPECT_EQ(stereo, original);

    // Default bs2b preset blends left bass into the silent right ear.
    SpatialSettings active{CrossfeedPreset::Default, 0.0};
    EXPECT_TRUE(active.isActive());
    cf.setSettings(active);
    cf.process(stereo);

    double rightEnergy = 0.0;
    for (std::size_t i = 512; i < 2048; ++i) {
        rightEnergy += stereo[i * 2 + 1] * stereo[i * 2 + 1];
    }
    EXPECT_GT(rightEnergy, 1.0);

    // Hard left balance silences the right channel cleanly.
    cf.reset();
    cf.setSettings({CrossfeedPreset::Off, -1.0});
    std::vector<double> balanced{0.5, 0.5, -0.5, -0.5};
    cf.process(balanced);
    EXPECT_DOUBLE_EQ(balanced[0], 0.5);
    EXPECT_DOUBLE_EQ(balanced[1], 0.0);
    EXPECT_DOUBLE_EQ(balanced[2], -0.5);
    EXPECT_DOUBLE_EQ(balanced[3], 0.0);
}

TEST(Crossfeed, MonoDownmixAndChannelSwap) {
    Crossfeed cf(48000, 2);

    SpatialSettings swap{CrossfeedPreset::Off, 0.0, false, true};
    EXPECT_TRUE(swap.isActive());
    cf.setSettings(swap);
    std::vector<double> swapped{0.8, -0.4, 0.25, -0.75};
    cf.process(swapped);
    EXPECT_DOUBLE_EQ(swapped[0], -0.4);
    EXPECT_DOUBLE_EQ(swapped[1], 0.8);
    EXPECT_DOUBLE_EQ(swapped[2], -0.75);
    EXPECT_DOUBLE_EQ(swapped[3], 0.25);

    SpatialSettings mono{CrossfeedPreset::Off, 0.0, true, false};
    EXPECT_TRUE(mono.isActive());
    cf.setSettings(mono);
    std::vector<double> summed{1.0, 0.0, -0.6, 0.2};
    cf.process(summed);
    EXPECT_DOUBLE_EQ(summed[0], 0.5);
    EXPECT_DOUBLE_EQ(summed[1], 0.5);
    EXPECT_DOUBLE_EQ(summed[2], -0.2);
    EXPECT_DOUBLE_EQ(summed[3], -0.2);
}

TEST(Crossfeed, StereoWidthAndBassProtectedVocalRemover) {
    constexpr int kRate = 48000;
    constexpr std::size_t kFrames = 4096;
    Crossfeed cf(kRate, 2);

    // 1.0 stereoWidth + vocalRemover=false must remain completely inactive (bit-perfect bypass).
    SpatialSettings idle{};
    EXPECT_FALSE(idle.isActive());

    // Stereo width 0.0 collapses stereo to mono (0.5 * (L + R)).
    SpatialSettings narrow{};
    narrow.stereoWidth = 0.0;
    EXPECT_TRUE(narrow.isActive());
    cf.setSettings(narrow);
    std::vector<double> narrowBuf{0.8, 0.2, -0.6, 0.4};
    cf.process(narrowBuf);
    EXPECT_NEAR(narrowBuf[0], 0.5, 1e-12);
    EXPECT_NEAR(narrowBuf[1], 0.5, 1e-12);
    EXPECT_NEAR(narrowBuf[2], -0.1, 1e-12);
    EXPECT_NEAR(narrowBuf[3], -0.1, 1e-12);

    // Stereo width 1.5 scales Side by 1.5x while preserving Mid identically.
    SpatialSettings wide{};
    wide.stereoWidth = 1.5;
    EXPECT_TRUE(wide.isActive());
    cf.setSettings(wide);
    // L = 0.6, R = 0.2 -> Mid = 0.4, Side = 0.2 -> scaled Side = 0.3 -> L' = 0.7, R' = 0.1.
    std::vector<double> wideBuf{0.6, 0.2};
    cf.process(wideBuf);
    EXPECT_NEAR(wideBuf[0], 0.7, 1e-12);
    EXPECT_NEAR(wideBuf[1], 0.1, 1e-12);

    // Bass-protected Vocal Remover:
    // (a) Centered 1 kHz vocal tone must be attenuated by >20 dB.
    SpatialSettings karaoke{};
    karaoke.vocalRemover = true;
    EXPECT_TRUE(karaoke.isActive());
    cf.reset();
    cf.setSettings(karaoke);
    auto rmsHalf = [](const std::vector<double>& buf) {
        double sumSq = 0.0;
        const std::size_t start = buf.size() / 2;
        for (std::size_t i = start; i < buf.size(); ++i) {
            sumSq += buf[i] * buf[i];
        }
        return std::sqrt(sumSq / static_cast<double>(buf.size() - start));
    };

    std::vector<double> vocal1k(kFrames * 2);
    for (std::size_t i = 0; i < kFrames; ++i) {
        const double s = 0.5 * std::sin(2.0 * std::numbers::pi * 1000.0 * static_cast<double>(i) / kRate);
        vocal1k[i * 2] = s;
        vocal1k[i * 2 + 1] = s;
    }
    const double inVocalRms = rmsHalf(vocal1k);
    cf.process(vocal1k);
    const double outVocalRms = rmsHalf(vocal1k);
    EXPECT_LT(outVocalRms / inVocalRms, 0.10); // > 20 dB center vocal suppression

    // (b) Centered 70 Hz sub-bass / kick tone must remain preserved (>80% amplitude).
    cf.reset();
    std::vector<double> bass70(kFrames * 2);
    for (std::size_t i = 0; i < kFrames; ++i) {
        const double s = 0.5 * std::sin(2.0 * std::numbers::pi * 70.0 * static_cast<double>(i) / kRate);
        bass70[i * 2] = s;
        bass70[i * 2 + 1] = s;
    }
    const double inBassRms = rmsHalf(bass70);
    cf.process(bass70);
    const double outBassRms = rmsHalf(bass70);
    EXPECT_GT(outBassRms / inBassRms, 0.85);

    // (c) Stereo side accompaniment (L = +s, R = -s at 1 kHz) must pass through unattenuated.
    cf.reset();
    std::vector<double> side1k(kFrames * 2);
    for (std::size_t i = 0; i < kFrames; ++i) {
        const double s = 0.5 * std::sin(2.0 * std::numbers::pi * 1000.0 * static_cast<double>(i) / kRate);
        side1k[i * 2] = s;
        side1k[i * 2 + 1] = -s;
    }
    const double inSideRms = rmsHalf(side1k);
    cf.process(side1k);
    const double outSideRms = rmsHalf(side1k);
    EXPECT_NEAR(outSideRms / inSideRms, 1.0, 1e-3);

    // (d) Continuous vocalReduction (Apple Music Sing-style): 0.0 bypass, 0.5 intermediate (~0.245),
    // 1.0 full cancellation (~0.06), strictly monotonic while preserving 70 Hz bass.
    auto measure1kRatio = [&](double reduction) {
        SpatialSettings s{};
        s.vocalReduction = reduction;
        cf.reset();
        cf.setSettings(s);
        std::vector<double> buf(kFrames * 2);
        for (std::size_t i = 0; i < kFrames; ++i) {
            const double v = 0.5 * std::sin(2.0 * std::numbers::pi * 1000.0 * static_cast<double>(i) / kRate);
            buf[i * 2] = v;
            buf[i * 2 + 1] = v;
        }
        const double inR = rmsHalf(buf);
        cf.process(buf);
        return rmsHalf(buf) / inR;
    };
    const double r0 = measure1kRatio(0.0);
    const double r25 = measure1kRatio(0.25);
    const double r50 = measure1kRatio(0.50);
    const double r100 = measure1kRatio(1.0);
    EXPECT_NEAR(r0, 1.0, 1e-9);
    EXPECT_GT(r0, r25);
    EXPECT_GT(r25, r50);
    EXPECT_GT(r50, r100);
    EXPECT_NEAR(r50, std::pow(0.06, 0.50), 0.03);
    EXPECT_LT(r100, 0.10);
}

TEST(DynamicCompressor, CompressesDynamicRangeSoftlyAndPreservesStereoBalance) {
    constexpr int kRate = 48000;
    constexpr std::size_t kFrames = 16000; // 333 ms so RMS envelope settles cleanly

    DynamicCompressor comp(kRate, 2);
    EXPECT_FALSE(comp.isActive());

    // Off mode is bit-perfect bypass.
    std::vector<double> bypassBuf{0.42, -0.17, 0.91, -0.63};
    const auto bypassOrig = bypassBuf;
    comp.process(bypassBuf);
    EXPECT_EQ(bypassBuf, bypassOrig);

    auto measureDb = [&](double ampL, double ampR, NightDynamicsMode mode) {
        DynamicCompressor c(kRate, 2);
        c.setMode(mode);
        std::vector<double> buf(kFrames * 2);
        for (std::size_t i = 0; i < kFrames; ++i) {
            const double s = std::sin(2.0 * std::numbers::pi * 440.0 * static_cast<double>(i) / kRate);
            buf[i * 2] = ampL * s;
            buf[i * 2 + 1] = ampR * s;
        }
        c.process(buf);
        double sumL = 0.0;
        double sumR = 0.0;
        const std::size_t start = kFrames / 2;
        for (std::size_t i = start; i < kFrames; ++i) {
            sumL += buf[i * 2] * buf[i * 2];
            sumR += buf[i * 2 + 1] * buf[i * 2 + 1];
        }
        const double rmsL = std::sqrt(sumL / static_cast<double>(kFrames - start));
        const double rmsR = std::sqrt(sumR / static_cast<double>(kFrames - start));
        return std::pair<double, double>{20.0 * std::log10(std::max(rmsL, 1e-12)),
                                         20.0 * std::log10(std::max(rmsR, 1e-12))};
    };

    // Input gap: quiet (-34 dBFS) vs loud (-6 dBFS) = 28 dB gap.
    const double quietAmp = std::pow(10.0, -34.0 / 20.0);
    const double loudAmp = std::pow(10.0, -6.0 / 20.0);
    const auto [quietOutL, quietOutR] = measureDb(quietAmp, quietAmp, NightDynamicsMode::Night);
    const auto [loudOutL, loudOutR] = measureDb(loudAmp, loudAmp, NightDynamicsMode::Night);
    const double compressedGapDb = loudOutL - quietOutL;

    // Night mode (4:1 above -26 dBFS, +6.5 dB makeup) must lift quiet passages and compress the 28 dB gap.
    EXPECT_GT(quietOutL, -34.0 + 3.0);
    EXPECT_LT(compressedGapDb, 16.0);
    EXPECT_NEAR(quietOutL, quietOutR, 1e-6);
    EXPECT_NEAR(loudOutL, loudOutR, 1e-6);

    // Stereo-linked detector preserves an intentional 6 dB L/R panning offset identically.
    const auto [panL, panR] = measureDb(loudAmp, loudAmp * 0.5, NightDynamicsMode::Gentle);
    EXPECT_NEAR(panL - panR, 6.0206, 0.05);
}

TEST(TubeWarmth, GeneratesSecondHarmonicWarmthWithoutDcOffsetAndBypassesAtZero) {
    constexpr int kRate = 48000;
    constexpr std::size_t kFrames = 16000;
    TubeWarmth tube(kRate, 2);
    EXPECT_FALSE(tube.isActive());

    std::vector<double> idle{0.25, -0.5, 0.75, -0.1};
    const auto idleOrig = idle;
    tube.process(idle);
    EXPECT_EQ(idle, idleOrig);

    tube.setWarmth(0.65);
    EXPECT_TRUE(tube.isActive());
    std::vector<double> buf(kFrames * 2);
    for (std::size_t i = 0; i < kFrames; ++i) {
        const double s = 0.4 * std::sin(2.0 * std::numbers::pi * 1000.0 * static_cast<double>(i) / kRate);
        buf[i * 2] = s;
        buf[i * 2 + 1] = s;
    }
    tube.process(buf);

    // Measure DC, 1 kHz fundamental, and 2 kHz second-order even harmonic on the steady-state second half.
    const std::size_t start = kFrames / 2;
    const std::size_t count = kFrames - start;
    double sumDc = 0.0;
    double c1 = 0.0, s1 = 0.0;
    double c2 = 0.0, s2 = 0.0;
    for (std::size_t i = start; i < kFrames; ++i) {
        const double x = buf[i * 2];
        const double ph1 = 2.0 * std::numbers::pi * 1000.0 * static_cast<double>(i) / kRate;
        const double ph2 = 2.0 * ph1;
        sumDc += x;
        c1 += x * std::cos(ph1);
        s1 += x * std::sin(ph1);
        c2 += x * std::cos(ph2);
        s2 += x * std::sin(ph2);
    }
    const double dc = std::abs(sumDc / static_cast<double>(count));
    const double amp1 = 2.0 * std::hypot(c1, s1) / static_cast<double>(count);
    const double amp2 = 2.0 * std::hypot(c2, s2) / static_cast<double>(count);

    EXPECT_LT(dc, 1e-3);   // DC blocker eliminates asymmetric offset
    EXPECT_GT(amp1, 0.25); // Fundamental remains strong & musical
    EXPECT_GT(amp2, 0.01); // Clear 2nd-order even harmonic warmth generated
    EXPECT_LT(amp2, amp1 * 0.5);
}

TEST(Crossfeed, MonitorMatrixModes) {
    Crossfeed cf(48000, 2);

    auto runMode = [&](MonitorMode mode) {
        SpatialSettings s{};
        s.monitorMode = mode;
        cf.setSettings(s);
        std::vector<double> buf{0.8, 0.2};
        cf.process(buf);
        return buf;
    };

    EXPECT_EQ(runMode(MonitorMode::Stereo), (std::vector<double>{0.8, 0.2}));
    EXPECT_EQ(runMode(MonitorMode::Invert), (std::vector<double>{-0.8, -0.2}));
    const auto mid = runMode(MonitorMode::MidSolo);
    EXPECT_NEAR(mid[0], 0.5, 1e-12);
    EXPECT_NEAR(mid[1], 0.5, 1e-12);
    const auto side = runMode(MonitorMode::SideSolo);
    EXPECT_NEAR(side[0], 0.3, 1e-12);
    EXPECT_NEAR(side[1], 0.3, 1e-12);
    EXPECT_EQ(runMode(MonitorMode::LeftSolo), (std::vector<double>{0.8, 0.8}));
    EXPECT_EQ(runMode(MonitorMode::RightSolo), (std::vector<double>{0.2, 0.2}));
}

TEST(TimeStretcher, PitchShiftRaisesFrequencyAtUnitySpeed) {
    constexpr int kSampleRate = 48000;
    constexpr std::size_t kFrames = 24000; // 0.5 s
    std::vector<double> input(kFrames * 2);
    for (std::size_t i = 0; i < kFrames; ++i) {
        const double s =
            0.6 * std::sin(2.0 * std::numbers::pi * 440.0 * static_cast<double>(i) / kSampleRate);
        input[i * 2] = s;
        input[i * 2 + 1] = s;
    }

    for (StretchAlgorithm algo : {StretchAlgorithm::RubberBandR3, StretchAlgorithm::Signalsmith}) {
        TimeStretcher stretcher(kSampleRate, 2, algo, 1.0, 12.0); // +1 octave without speed change
        std::vector<double> output;
        stretcher.process(input, output);
        stretcher.flush(output);
        const std::size_t outFrames = output.size() / 2;
        EXPECT_NEAR(static_cast<double>(outFrames), static_cast<double>(kFrames), 256.0);

        // Measure positive-going zero crossings in the middle steady-state 0.25 s window (~220 cycles for 880
        // Hz).
        const std::size_t start = outFrames / 4;
        const std::size_t end = (outFrames * 3) / 4;
        int crossings = 0;
        for (std::size_t i = start + 1; i < end; ++i) {
            if (output[(i - 1) * 2] <= 0.0 && output[i * 2] > 0.0) {
                ++crossings;
            }
        }
        const double measuredHz =
            static_cast<double>(crossings) * kSampleRate / static_cast<double>(end - start);
        EXPECT_NEAR(measuredHz, 880.0, 35.0);
    }
}

TEST(FixedResampler, Upsamples44100To96000Accurately) {
    constexpr int kInRate = 44100;
    constexpr int kOutRate = 96000;
    constexpr std::size_t kInFrames = 22050; // 0.5 s
    std::vector<double> input(kInFrames * 2);
    for (std::size_t i = 0; i < kInFrames; ++i) {
        const double s = 0.5 * std::sin(2.0 * std::numbers::pi * 1000.0 * static_cast<double>(i) / kInRate);
        input[i * 2] = s;
        input[i * 2 + 1] = -s;
    }
    FixedResampler up(kInRate, kOutRate, 2);
    std::vector<double> output;
    up.process(input, output);
    up.flush(output);

    const std::size_t outFrames = output.size() / 2;
    const double expectedFrames = static_cast<double>(kInFrames) * kOutRate / kInRate;
    EXPECT_NEAR(static_cast<double>(outFrames), expectedFrames, 64.0);

    // Steady-state middle window must preserve 1000 Hz frequency at 96 kHz sample rate.
    const std::size_t start = outFrames / 4;
    const std::size_t end = (outFrames * 3) / 4;
    int crossings = 0;
    for (std::size_t i = start + 1; i < end; ++i) {
        if (output[(i - 1) * 2] <= 0.0 && output[i * 2] > 0.0) {
            ++crossings;
        }
    }
    const double measuredHz = static_cast<double>(crossings) * kOutRate / static_cast<double>(end - start);
    EXPECT_NEAR(measuredHz, 1000.0, 15.0);
}

TEST(Dither, TpdfQuantizesCleanlyAndNoiseShapingReducesLowBandError) {
    constexpr std::size_t kFrames = 16384;
    constexpr int kChannels = 2;

    std::vector<double> original(kFrames * kChannels);
    for (std::size_t i = 0; i < kFrames; ++i) {
        const double s = 0.001 * std::sin(2.0 * std::numbers::pi * 1000.0 * static_cast<double>(i) / 48000.0);
        original[i * 2] = s;
        original[i * 2 + 1] = s;
    }

    // 1. TPDF 16-bit dither: quantized to exact 16-bit grid, near-zero mean error, bounded 2 LSB deviation.
    std::vector<double> tpdfOut = original;
    Dither tpdf(kChannels, DitherMode::Tpdf, 16);
    tpdf.process(tpdfOut);
    double sumErr = 0.0;
    double maxErr = 0.0;
    for (std::size_t i = 0; i < original.size(); ++i) {
        const double code = tpdfOut[i] * 32768.0;
        EXPECT_NEAR(code, std::round(code), 1e-9);
        const double e = tpdfOut[i] - original[i];
        sumErr += e;
        maxErr = std::max(maxErr, std::abs(e));
    }
    EXPECT_LT(std::abs(sumErr / static_cast<double>(original.size())), 1e-5);
    EXPECT_LT(maxErr, 2.0 / 32768.0);

    // 2. Noise-shaped dither: audible 0..4 kHz quantization error energy (Hann-windowed DFT)
    // must be dramatically lower (> 15 dB attenuation) than flat TPDF!
    std::vector<double> shapedOut = original;
    Dither shaped(kChannels, DitherMode::Shaped, 16);
    shaped.process(shapedOut);

    auto lowBandErrorEnergy = [&](const std::vector<double>& quantized) {
        constexpr std::size_t kN = 1024;
        std::vector<double> err(kN);
        for (std::size_t n = 0; n < kN; ++n) {
            const double w =
                0.5 * (1.0 - std::cos(2.0 * std::numbers::pi * static_cast<double>(n) / (kN - 1)));
            err[n] = (quantized[(n + 2048) * 2] - original[(n + 2048) * 2]) * w;
        }
        double energy = 0.0;
        // Bins 1..85 correspond to ~47 Hz .. ~4.0 kHz at 48 kHz.
        for (std::size_t k = 1; k <= 85; ++k) {
            double re = 0.0;
            double im = 0.0;
            for (std::size_t n = 0; n < kN; ++n) {
                const double ang = 2.0 * std::numbers::pi * static_cast<double>(k * n) / kN;
                re += err[n] * std::cos(ang);
                im -= err[n] * std::sin(ang);
            }
            energy += re * re + im * im;
        }
        return energy;
    };
    EXPECT_LT(lowBandErrorEnergy(shapedOut), lowBandErrorEnergy(tpdfOut) * 0.05);
}

TEST(Convolver, MultiPartitionTwoTapImpulseMatchesTimeDomainReference) {
    constexpr int kRate = 48000;
    constexpr int kChannels = 2;
    constexpr std::size_t kIrLen = 1600; // Spans 2 partitions (kBlockSize = 1024)
    constexpr std::size_t kTapDelay = 1500;

    // Two-tap impulse response: 0.7 at n=0, 0.3 at n=1500 (different taps on L/R to test true stereo).
    std::vector<double> ir(kIrLen * kChannels, 0.0);
    ir[0 * 2 + 0] = 0.7;
    ir[kTapDelay * 2 + 0] = 0.3;
    ir[0 * 2 + 1] = 0.5;
    ir[kTapDelay * 2 + 1] = 0.4;

    Convolver conv(kRate, kChannels);
    ASSERT_TRUE(conv.loadImpulseSamples(ir, kChannels, kRate).has_value());
    EXPECT_TRUE(conv.loaded());
    EXPECT_EQ(conv.irLengthFrames(), static_cast<int>(kIrLen));
    const std::size_t latency = conv.latencyFrames();
    ASSERT_EQ(latency, Convolver::kBlockSize);

    // Feed a 4096-frame multi-tone signal in odd-sized chunks (317 frames) to verify streaming alignment.
    constexpr std::size_t kSignalFrames = 4096;
    const std::size_t totalFrames = kSignalFrames + latency + kIrLen;
    std::vector<double> input(totalFrames * kChannels, 0.0);
    for (std::size_t i = 0; i < kSignalFrames; ++i) {
        const double t = static_cast<double>(i) / kRate;
        input[i * 2 + 0] = 0.6 * std::sin(2.0 * std::numbers::pi * 440.0 * t);
        input[i * 2 + 1] = 0.5 * std::cos(2.0 * std::numbers::pi * 777.0 * t);
    }

    std::vector<double> output = input;
    std::size_t pos = 0;
    while (pos < totalFrames) {
        const std::size_t chunk = std::min<std::size_t>(317, totalFrames - pos);
        conv.process(std::span<double>(output.data() + pos * kChannels, chunk * kChannels), 1.0, 1.0);
        pos += chunk;
    }

    // Verify exact 64-bit match against analytical time-domain convolution across the full buffer!
    for (std::size_t n = 0; n < kSignalFrames; ++n) {
        const double expL =
            0.7 * input[n * 2 + 0] + (n >= kTapDelay ? 0.3 * input[(n - kTapDelay) * 2 + 0] : 0.0);
        const double expR =
            0.5 * input[n * 2 + 1] + (n >= kTapDelay ? 0.4 * input[(n - kTapDelay) * 2 + 1] : 0.0);
        EXPECT_NEAR(output[(n + latency) * 2 + 0], expL, 1e-10);
        EXPECT_NEAR(output[(n + latency) * 2 + 1], expR, 1e-10);
    }
}

TEST(Crossfeed, SubBassMonoMakerCollapsesLowSideAndPreservesHighStereo) {
    constexpr int kRate = 48000;
    constexpr std::size_t kFrames = 8192;

    SpatialSettings settings{};
    settings.monoBassHz = 120;
    EXPECT_TRUE(settings.isActive());

    Crossfeed cf(kRate, 2);
    cf.setSettings(settings);

    auto rmsSecondHalf = [](const std::vector<double>& buf) {
        double sumSq = 0.0;
        const std::size_t start = buf.size() / 2;
        for (std::size_t i = start; i < buf.size(); ++i) {
            sumSq += buf[i] * buf[i];
        }
        return std::sqrt(sumSq / static_cast<double>(buf.size() - start));
    };

    // (a) Pure 50 Hz Side-only signal (L = +s, R = -s) is below 120 Hz -> attenuated >12 dB (<0.25x).
    std::vector<double> lowSide(kFrames * 2);
    for (std::size_t i = 0; i < kFrames; ++i) {
        const double s = 0.5 * std::sin(2.0 * std::numbers::pi * 50.0 * static_cast<double>(i) / kRate);
        lowSide[i * 2] = s;
        lowSide[i * 2 + 1] = -s;
    }
    const double inLowSide = rmsSecondHalf(lowSide);
    cf.process(lowSide);
    const double outLowSide = rmsSecondHalf(lowSide);
    EXPECT_LT(outLowSide / inLowSide, 0.25);

    // (b) Pure 2 kHz Side-only signal is well above 120 Hz -> passes >98% intact.
    cf.reset();
    std::vector<double> highSide(kFrames * 2);
    for (std::size_t i = 0; i < kFrames; ++i) {
        const double s = 0.5 * std::sin(2.0 * std::numbers::pi * 2000.0 * static_cast<double>(i) / kRate);
        highSide[i * 2] = s;
        highSide[i * 2 + 1] = -s;
    }
    const double inHighSide = rmsSecondHalf(highSide);
    cf.process(highSide);
    const double outHighSide = rmsSecondHalf(highSide);
    EXPECT_GT(outHighSide / inHighSide, 0.98);

    // (c) Centered 50 Hz Mid sub-bass (L = +s, R = +s) passes bit-identically untouched!
    cf.reset();
    std::vector<double> lowMid(kFrames * 2);
    for (std::size_t i = 0; i < kFrames; ++i) {
        const double s = 0.5 * std::sin(2.0 * std::numbers::pi * 50.0 * static_cast<double>(i) / kRate);
        lowMid[i * 2] = s;
        lowMid[i * 2 + 1] = s;
    }
    const auto lowMidOrig = lowMid;
    cf.process(lowMid);
    for (std::size_t i = 0; i < lowMid.size(); ++i) {
        EXPECT_NEAR(lowMid[i], lowMidOrig[i], 1e-12);
    }
}

TEST(Crossfeed, SubMillisecondChannelDelayTimeAlignsWithCubicAccuracy) {
    constexpr int kRate = 48000;
    constexpr std::size_t kFrames = 512;

    // +0.50 ms at 48 kHz = exactly 24.0 samples delay on Right; Left stays bit-exact.
    SpatialSettings rightHalfMs{};
    rightHalfMs.channelDelayMs = 0.50;
    EXPECT_TRUE(rightHalfMs.isActive());

    Crossfeed cf(kRate, 2);
    cf.setSettings(rightHalfMs);

    std::vector<double> impulse(kFrames * 2, 0.0);
    impulse[100 * 2 + 0] = 1.0;
    impulse[100 * 2 + 1] = 1.0;
    cf.process(impulse);
    EXPECT_DOUBLE_EQ(impulse[100 * 2 + 0], 1.0); // Left untouched
    EXPECT_DOUBLE_EQ(impulse[100 * 2 + 1], 0.0);
    EXPECT_NEAR(impulse[124 * 2 + 1], 1.0, 1e-12); // Right delayed exactly 24 samples

    // Fractional delay: -0.255 ms at 48 kHz = 12.24 samples delay on Left.
    // Verify phase shift on a 1 kHz sine wave matches analytical sin(w * (n - 12.24)).
    SpatialSettings leftFrac{};
    leftFrac.channelDelayMs = -0.255;
    cf.reset();
    cf.setSettings(leftFrac);

    constexpr double kFreq = 1000.0;
    constexpr double kDelaySamples = 0.255 * 0.001 * kRate; // 12.24
    std::vector<double> sine(kFrames * 2);
    for (std::size_t n = 0; n < kFrames; ++n) {
        const double s = std::sin(2.0 * std::numbers::pi * kFreq * static_cast<double>(n) / kRate);
        sine[n * 2 + 0] = s;
        sine[n * 2 + 1] = s;
    }
    cf.process(sine);
    for (std::size_t n = 64; n < kFrames; ++n) {
        const double expectedL =
            std::sin(2.0 * std::numbers::pi * kFreq * (static_cast<double>(n) - kDelaySamples) / kRate);
        const double expectedR = std::sin(2.0 * std::numbers::pi * kFreq * static_cast<double>(n) / kRate);
        EXPECT_NEAR(sine[n * 2 + 0], expectedL, 2e-3);
        EXPECT_NEAR(sine[n * 2 + 1], expectedR, 1e-12);
    }
}

TEST(Crossfeed, Iso226LoudnessCompensationScalesWithVolumeAndBypassesAtFullVolume) {
    constexpr int kRate = 48000;
    constexpr std::size_t kFrames = 8192;

    // At 100% volume (0 dB attenuation), even with loudnessCompensation enabled, bypass bit-perfectly!
    SpatialSettings fullVol{};
    fullVol.loudnessCompensation = true;
    fullVol.volumeAttenuationDb = 0.0;
    EXPECT_FALSE(fullVol.isActive());

    // At -30 dB listening volume, bass (40 Hz) and treble (15 kHz) must be boosted relative to 1 kHz mid.
    SpatialSettings quietVol{};
    quietVol.loudnessCompensation = true;
    quietVol.volumeAttenuationDb = 30.0;
    EXPECT_TRUE(quietVol.isActive());

    auto measureGainDb = [&](double freqHz) {
        Crossfeed cf(kRate, 2);
        cf.setSettings(quietVol);
        std::vector<double> buf(kFrames * 2);
        for (std::size_t i = 0; i < kFrames; ++i) {
            const double s =
                0.25 * std::sin(2.0 * std::numbers::pi * freqHz * static_cast<double>(i) / kRate);
            buf[i * 2] = s;
            buf[i * 2 + 1] = s;
        }
        auto rmsSecondHalf = [](const std::vector<double>& v) {
            double sum = 0.0;
            const std::size_t start = v.size() / 2;
            for (std::size_t i = start; i < v.size(); ++i) {
                sum += v[i] * v[i];
            }
            return std::sqrt(sum / static_cast<double>(v.size() - start));
        };
        const double inRms = rmsSecondHalf(buf);
        cf.process(buf);
        const double outRms = rmsSecondHalf(buf);
        return 20.0 * std::log10(outRms / inRms);
    };

    const double gain40 = measureGainDb(40.0);
    const double gain1k = measureGainDb(1000.0);
    const double gain15k = measureGainDb(15000.0);

    // Relative to 1 kHz midrange: bass ~ +5..+6 dB, treble ~ +1.8..+2.6 dB.
    EXPECT_GT(gain40 - gain1k, 4.5);
    EXPECT_LT(gain40 - gain1k, 6.5);
    EXPECT_GT(gain15k - gain1k, 1.5);
    EXPECT_LT(gain15k - gain1k, 3.0);
}

TEST(SilenceTrimmer, TrimsLeadingTrailingAndMidTrackSilenceWithoutClicks) {
    constexpr int kRate = 10000; // 100 frames = 10 ms for clean exact test math
    constexpr int kCh = 2;

    // Off mode is 100% bit-perfect bypass.
    SilenceTrimmer trimmer;
    std::vector<double> silentBuf(400 * kCh, 0.0);
    const auto offRes = trimmer.process(silentBuf, kCh, kRate, SilenceSkipMode::Off, false);
    EXPECT_EQ(offRes.outFrames, 400u);
    EXPECT_EQ(offRes.droppedFrames, 0u);
    EXPECT_FALSE(offRes.earlyEndOfTrack);

    // Leading silence (300 frames) + audible tone (200 frames) in EdgesOnly mode.
    std::vector<double> intro(500 * kCh, 0.0);
    for (std::size_t f = 300; f < 500; ++f) {
        intro[f * 2] = 0.5;
        intro[f * 2 + 1] = 0.5;
    }
    const auto leadRes = trimmer.process(intro, kCh, kRate, SilenceSkipMode::EdgesOnly, false);
    EXPECT_EQ(leadRes.droppedFrames, 300u);
    EXPECT_EQ(leadRes.outFrames, 200u);
    EXPECT_FALSE(leadRes.earlyEndOfTrack);
    // First emitted frame after leading skip must be micro-faded in (< 0.1) and settle to 0.5.
    EXPECT_LT(intro[0], 0.1);
    EXPECT_NEAR(intro[199 * 2], 0.5, 1e-12);

    // Mid-track dead-air (7000 frames = 700 ms > 500 ms hold) + audible resumption (200 frames):
    // EdgesOnly preserves mid-track silence; AllSilence skips excess silence past 500 ms.
    std::vector<double> midGap(7200 * kCh, 0.0);
    for (std::size_t f = 7000; f < 7200; ++f) {
        midGap[f * 2] = 0.4;
        midGap[f * 2 + 1] = -0.4;
    }
    auto midEdges = midGap;
    const auto edgesMidRes = trimmer.process(midEdges, kCh, kRate, SilenceSkipMode::EdgesOnly, false);
    EXPECT_EQ(edgesMidRes.droppedFrames, 0u);
    EXPECT_EQ(edgesMidRes.outFrames, 7200u);

    trimmer.reset();
    trimmer.markAudioSeen();
    auto midAll = midGap;
    const auto allMidRes = trimmer.process(midAll, kCh, kRate, SilenceSkipMode::AllSilence, false);
    EXPECT_EQ(allMidRes.droppedFrames, 2000u); // 7000 - 5000 (500 ms hold)
    EXPECT_EQ(allMidRes.outFrames, 5200u);
    EXPECT_FALSE(allMidRes.earlyEndOfTrack);

    // Trailing silence near end-of-track (5000 frames = 500 ms > 350 ms hold) triggers earlyEndOfTrack.
    trimmer.reset();
    trimmer.markAudioSeen();
    std::vector<double> outro(5000 * kCh, 0.0);
    const auto trailRes = trimmer.process(outro, kCh, kRate, SilenceSkipMode::EdgesOnly, true);
    EXPECT_TRUE(trailRes.earlyEndOfTrack);
    EXPECT_GT(trailRes.droppedFrames, 1000u);
}

TEST(Crossfeed, SubsonicFilterBlocksDcAndRumbleWhilePreservingBass) {
    constexpr int kRate = 48000;
    constexpr std::size_t kFrames = 16384;

    SpatialSettings settings{};
    settings.subsonicFilter = true;
    EXPECT_TRUE(settings.isActive());

    Crossfeed cf(kRate, 2);
    cf.setSettings(settings);

    // (a) Pure DC offset (+0.4 on L, -0.3 on R) must decay to near zero (< 1e-3).
    std::vector<double> dc(kFrames * 2);
    for (std::size_t i = 0; i < kFrames; ++i) {
        dc[i * 2] = 0.4;
        dc[i * 2 + 1] = -0.3;
    }
    cf.process(dc);
    EXPECT_LT(std::abs(dc[(kFrames - 1) * 2]), 1e-3);
    EXPECT_LT(std::abs(dc[(kFrames - 1) * 2 + 1]), 1e-3);

    // (b) 80 Hz musical bass must pass > 98% intact.
    cf.reset();
    std::vector<double> bass80(kFrames * 2);
    for (std::size_t i = 0; i < kFrames; ++i) {
        const double s = 0.5 * std::sin(2.0 * std::numbers::pi * 80.0 * static_cast<double>(i) / kRate);
        bass80[i * 2] = s;
        bass80[i * 2 + 1] = s;
    }
    auto rmsTail = [](const std::vector<double>& v) {
        double sum = 0.0;
        const std::size_t start = v.size() / 2;
        for (std::size_t i = start; i < v.size(); ++i) {
            sum += v[i] * v[i];
        }
        return std::sqrt(sum / static_cast<double>(v.size() - start));
    };
    const double inRms = rmsTail(bass80);
    cf.process(bass80);
    const double outRms = rmsTail(bass80);
    EXPECT_GT(outRms / inRms, 0.98);
}

TEST(Crossfeed, TiltEqPivotsAround1kHzAndBypassesAtZero) {
    constexpr int kRate = 48000;
    constexpr std::size_t kFrames = 8192;

    auto measureGainDb = [](double tiltDb, double freqHz) {
        SpatialSettings s{};
        s.tiltDb = tiltDb;
        Crossfeed cf(kRate, 2);
        cf.setSettings(s);
        std::vector<double> buf(kFrames * 2);
        for (std::size_t i = 0; i < kFrames; ++i) {
            const double v = 0.5 * std::sin(2.0 * std::numbers::pi * freqHz * static_cast<double>(i) / kRate);
            buf[i * 2] = v;
            buf[i * 2 + 1] = v;
        }
        auto rmsTail = [](const std::vector<double>& v) {
            double sum = 0.0;
            const std::size_t start = v.size() / 2;
            for (std::size_t i = start; i < v.size(); ++i) {
                sum += v[i] * v[i];
            }
            return std::sqrt(sum / static_cast<double>(v.size() - start));
        };
        const double inRms = rmsTail(buf);
        cf.process(buf);
        const double outRms = rmsTail(buf);
        return 20.0 * std::log10(outRms / inRms);
    };

    // 0.0 dB is a strict bit-perfect bypass.
    SpatialSettings flat{};
    flat.tiltDb = 0.0;
    EXPECT_FALSE(flat.isActive());

    // Bright +4.0 dB tilt: lifts 10 kHz, trims 100 Hz, stays near 0 dB at 1 kHz pivot.
    const double brightLow = measureGainDb(4.0, 100.0);
    const double brightMid = measureGainDb(4.0, 1000.0);
    const double brightHigh = measureGainDb(4.0, 10000.0);
    EXPECT_LT(brightLow, -1.2);
    EXPECT_NEAR(brightMid, 0.0, 0.5);
    EXPECT_GT(brightHigh, 1.2);

    // Warm -4.0 dB tilt: exact symmetric mirror (lifts 100 Hz, trims 10 kHz, 1 kHz stays neutral).
    const double warmLow = measureGainDb(-4.0, 100.0);
    const double warmMid = measureGainDb(-4.0, 1000.0);
    const double warmHigh = measureGainDb(-4.0, 10000.0);
    EXPECT_GT(warmLow, 1.2);
    EXPECT_NEAR(warmMid, 0.0, 0.5);
    EXPECT_LT(warmHigh, -1.2);
}

TEST(Crossfeed, PrecisionChannelTrimAttenuatesOppositeChannelExactDbAndBypassesAtZero) {
    SpatialSettings flat{};
    flat.channelTrimDb = 0.0;
    EXPECT_FALSE(flat.isActive());

    // Positive +1.5 dB trim keeps Right at unity (0 dB, zero clipping) and attenuates Left by exactly 1.5 dB.
    SpatialSettings rightBias{};
    rightBias.channelTrimDb = 1.5;
    EXPECT_TRUE(rightBias.isActive());
    Crossfeed cf(48000, 2);
    cf.setSettings(rightBias);
    std::vector<double> buf{1.0, 1.0, -0.5, -0.5};
    cf.process(buf);
    const double expectedAtten = std::pow(10.0, -1.5 / 20.0);
    EXPECT_NEAR(buf[0], expectedAtten, 1e-12);
    EXPECT_DOUBLE_EQ(buf[1], 1.0);
    EXPECT_NEAR(buf[2], -0.5 * expectedAtten, 1e-12);
    EXPECT_DOUBLE_EQ(buf[3], -0.5);

    // Negative -2.0 dB trim keeps Left at unity and attenuates Right by exactly 2.0 dB.
    SpatialSettings leftBias{};
    leftBias.channelTrimDb = -2.0;
    cf.setSettings(leftBias);
    std::vector<double> buf2{0.8, 0.8};
    cf.process(buf2);
    EXPECT_DOUBLE_EQ(buf2[0], 0.8);
    EXPECT_NEAR(buf2[1], 0.8 * std::pow(10.0, -2.0 / 20.0), 1e-12);
}

TEST(Crossfeed, CdDeEmphasisMatchesIec60908ShelfAndBypassesWhenOff) {
    constexpr int kRate = 44100;
    constexpr std::size_t kFrames = 8192;

    SpatialSettings off{};
    off.cdDeEmphasis = false;
    EXPECT_FALSE(off.isActive());

    auto measureGainDb = [](double freqHz) {
        SpatialSettings s{};
        s.cdDeEmphasis = true;
        Crossfeed cf(kRate, 2);
        cf.setSettings(s);
        std::vector<double> buf(kFrames * 2);
        for (std::size_t i = 0; i < kFrames; ++i) {
            const double v = 0.5 * std::sin(2.0 * std::numbers::pi * freqHz * static_cast<double>(i) / kRate);
            buf[i * 2] = v;
            buf[i * 2 + 1] = v;
        }
        auto rmsTail = [](const std::vector<double>& v) {
            double sum = 0.0;
            const std::size_t start = v.size() / 2;
            for (std::size_t i = start; i < v.size(); ++i) {
                sum += v[i] * v[i];
            }
            return std::sqrt(sum / static_cast<double>(v.size() - start));
        };
        const double inRms = rmsTail(buf);
        cf.process(buf);
        const double outRms = rmsTail(buf);
        return 20.0 * std::log10(outRms / inRms);
    };

    // IEC 60908 50/15 us reference curve: ~0.0 dB at 100 Hz, ~-2.7 dB at 3.183 kHz, ~-9.0..-9.5 dB at 16 kHz.
    EXPECT_NEAR(measureGainDb(100.0), 0.0, 0.1);
    EXPECT_NEAR(measureGainDb(3183.1), -2.7, 0.3);
    EXPECT_NEAR(measureGainDb(16000.0), -9.2, 0.5);
}

} // namespace
} // namespace opus::audio
