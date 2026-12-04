// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/DsdModulator.h"

#include "opus/audio/SampleConvert.h"

#include <gtest/gtest.h>

#include <cmath>
#include <complex>
#include <cstdint>
#include <vector>

namespace opus::audio {
namespace {

constexpr double kPi = 3.14159265358979323846;

void fftRadix2(std::vector<std::complex<double>>& x) {
    const std::size_t n = x.size();
    for (std::size_t i = 1, j = 0; i < n; ++i) {
        std::size_t bit = n >> 1;
        for (; (j & bit) != 0; bit >>= 1) {
            j ^= bit;
        }
        j ^= bit;
        if (i < j) {
            std::swap(x[i], x[j]);
        }
    }
    for (std::size_t len = 2; len <= n; len <<= 1) {
        const double ang = -2.0 * kPi / static_cast<double>(len);
        const std::complex<double> wlen(std::cos(ang), std::sin(ang));
        const std::size_t half = len >> 1;
        for (std::size_t i = 0; i < n; i += len) {
            std::complex<double> w(1.0, 0.0);
            for (std::size_t k = 0; k < half; ++k) {
                const auto u = x[i + k];
                const auto v = x[i + k + half] * w;
                x[i + k] = u + v;
                x[i + k + half] = u - v;
                w *= wlen;
            }
        }
    }
}

double measurePassbandSnrDb(const std::vector<std::uint8_t>& dsdBytes, int channels, int channel,
                            double fsDsd, double toneHz) {
    // Unpack 1-bit DSD stream (+1 / -1) for `channel` (MSB first per byte).
    const std::size_t byteFrames = dsdBytes.size() / static_cast<std::size_t>(channels);
    std::vector<double> bits;
    bits.reserve(byteFrames * 8);
    for (std::size_t i = 0; i < byteFrames; ++i) {
        const std::uint8_t b = dsdBytes[i * static_cast<std::size_t>(channels) + channel];
        for (int bit = 7; bit >= 0; --bit) {
            bits.push_back(((b >> bit) & 1u) != 0u ? 1.0 : -1.0);
        }
    }

    constexpr std::size_t kFft = 65536;
    EXPECT_GE(bits.size(), kFft + 8192);
    const std::size_t start = bits.size() - kFft;
    std::vector<std::complex<double>> buf(kFft);
    for (std::size_t i = 0; i < kFft; ++i) {
        // 4-term Blackman-Harris window for >92 dB sidelobe suppression (lets us see >130 dB SNR).
        const double phase = 2.0 * kPi * static_cast<double>(i) / static_cast<double>(kFft);
        const double win = 0.35875 - 0.48829 * std::cos(phase) + 0.14128 * std::cos(2.0 * phase) -
                           0.01168 * std::cos(3.0 * phase);
        buf[i] = std::complex<double>(bits[start + i] * win, 0.0);
    }
    fftRadix2(buf);

    const double df = fsDsd / static_cast<double>(kFft);
    const auto sigBin = static_cast<std::size_t>(std::llround(toneHz / df));
    const auto kLo = std::max<std::size_t>(1, static_cast<std::size_t>(std::ceil(20.0 / df)));
    const auto kHi = static_cast<std::size_t>(std::floor(20000.0 / df));

    double sigPow = 0.0;
    double noisePow = 0.0;
    for (std::size_t k = kLo; k <= kHi; ++k) {
        const double p = std::norm(buf[k]);
        if (k + 6 >= sigBin && k <= sigBin + 6) {
            sigPow += p;
        } else {
            noisePow += p;
        }
    }
    return 10.0 * std::log10(sigPow / std::max(noisePow, 1e-30));
}

TEST(DsdModulatorTest, Dsd64AchievesOver110DbPassbandSnr) {
    constexpr int kPcmRate = 44100;
    constexpr int kChannels = 2;
    // Choose a coherent FFT bin (~990.5 Hz) so window sidelobes (-92 dB) do not mask the 119 dB floor.
    constexpr double kFsDsd = static_cast<double>(DsdModulator::dsdBitRateFor(DsdRate::Dsd64));
    constexpr double kToneHz = 23.0 * kFsDsd / 65536.0;
    // Generate ~70 ms of 44.1 kHz stereo PCM (enough for >160k DSD64 bits after filter settling).
    constexpr std::size_t kPcmFrames = 3072;
    std::vector<double> pcm(kPcmFrames * kChannels);
    for (std::size_t i = 0; i < kPcmFrames; ++i) {
        const double s = std::sin(2.0 * kPi * kToneHz * static_cast<double>(i) / kPcmRate);
        pcm[i * 2] = s;
        pcm[i * 2 + 1] = -s;
    }

    DsdModulator mod(kPcmRate, kChannels, DsdRate::Dsd64);
    std::vector<std::uint8_t> dsdBytes;
    mod.processToDsdBytes(pcm, dsdBytes);

    const double snrL = measurePassbandSnrDb(dsdBytes, kChannels, 0, mod.dsdBitRate(), kToneHz);
    const double snrR = measurePassbandSnrDb(dsdBytes, kChannels, 1, mod.dsdBitRate(), kToneHz);
    EXPECT_GT(snrL, 110.0) << "DSD64 L passband SNR too low";
    EXPECT_GT(snrR, 110.0) << "DSD64 R passband SNR too low";
}

TEST(DsdModulatorTest, Dsd128AchievesOver120DbPassbandSnr) {
    constexpr int kPcmRate = 44100;
    constexpr int kChannels = 2;
    constexpr double kFsDsd = static_cast<double>(DsdModulator::dsdBitRateFor(DsdRate::Dsd128));
    constexpr double kToneHz = 12.0 * kFsDsd / 65536.0;
    constexpr std::size_t kPcmFrames = 2048;
    std::vector<double> pcm(kPcmFrames * kChannels);
    for (std::size_t i = 0; i < kPcmFrames; ++i) {
        const double s = std::sin(2.0 * kPi * kToneHz * static_cast<double>(i) / kPcmRate);
        pcm[i * 2] = s;
        pcm[i * 2 + 1] = s;
    }

    DsdModulator mod(kPcmRate, kChannels, DsdRate::Dsd128);
    std::vector<std::uint8_t> dsdBytes;
    mod.processToDsdBytes(pcm, dsdBytes);

    const double snr = measurePassbandSnrDb(dsdBytes, kChannels, 0, mod.dsdBitRate(), kToneHz);
    EXPECT_GT(snr, 120.0) << "DSD128 passband SNR too low";
}

TEST(DsdModulatorTest, DopFramingRoundTripsBitExactThroughInt24In32) {
    constexpr int kPcmRate = 44100;
    constexpr int kChannels = 2;
    // Feed enough frames to prime soxr VHQ's linear-phase FIR delay and yield >5000 DoP frames.
    constexpr std::size_t kPcmFrames = 2048;
    std::vector<double> pcm(kPcmFrames * kChannels);
    for (std::size_t i = 0; i < kPcmFrames; ++i) {
        pcm[i * 2] = 0.7 * std::sin(2.0 * kPi * 997.0 * static_cast<double>(i) / kPcmRate);
        pcm[i * 2 + 1] = 0.5 * std::cos(2.0 * kPi * 3137.0 * static_cast<double>(i) / kPcmRate);
    }

    DsdModulator modDop(kPcmRate, kChannels, DsdRate::Dsd64);
    DsdModulator modRaw(kPcmRate, kChannels, DsdRate::Dsd64);

    std::vector<float> dopFloat;
    std::vector<std::uint8_t> rawBytes;
    modDop.processToDopFloat(pcm, dopFloat);
    modRaw.processToDsdBytes(pcm, rawBytes);

    const std::size_t dopFrames = dopFloat.size() / kChannels;
    ASSERT_GT(dopFrames, 500u);

    // Convert DoP float stream through the exact WASAPI Exclusive Int24In32 converter.
    std::vector<std::int32_t> deviceWords(dopFloat.size());
    convertFromFloat(dopFloat, deviceWords.data(), DeviceSampleType::Int24In32);

    // Verify every single DoP word has exact alternating 0x05 / 0xFA markers AND bit-identical
    // 16-bit DSD payloads matching the raw DSD bitstream!
    for (std::size_t f = 0; f < dopFrames; ++f) {
        const std::uint8_t expectedMarker = (f % 2 == 0) ? 0x05u : 0xFAu;
        for (int c = 0; c < kChannels; ++c) {
            const auto word = static_cast<std::uint32_t>(deviceWords[f * kChannels + c]);
            // Int24In32 is left-justified: bits [31:24] = marker, [23:8] = 16 DSD bits, [7:0] = 0.
            const auto marker = static_cast<std::uint8_t>((word >> 24) & 0xFFu);
            const auto payloadHi = static_cast<std::uint8_t>((word >> 16) & 0xFFu);
            const auto payloadLo = static_cast<std::uint8_t>((word >> 8) & 0xFFu);
            EXPECT_EQ(marker, expectedMarker) << "frame " << f << " ch " << c;
            EXPECT_EQ(word & 0xFFu, 0u);

            const std::uint8_t rawHi = rawBytes[(f * 2) * kChannels + c];
            const std::uint8_t rawLo = rawBytes[(f * 2 + 1) * kChannels + c];
            EXPECT_EQ(payloadHi, rawHi) << "frame " << f << " ch " << c;
            EXPECT_EQ(payloadLo, rawLo) << "frame " << f << " ch " << c;
        }
    }

    // Also verify DoP silence helper round-trips bit-exact 0x05696900 / 0xFA696900.
    const std::array<float, 2> mutes = {DsdModulator::dopSilenceFloat(false),
                                        DsdModulator::dopSilenceFloat(true)};
    std::array<std::int32_t, 2> muteWords{};
    convertFromFloat(mutes, muteWords.data(), DeviceSampleType::Int24In32);
    EXPECT_EQ(static_cast<std::uint32_t>(muteWords[0]), 0x05696900u);
    EXPECT_EQ(static_cast<std::uint32_t>(muteWords[1]), 0xFA696900u);
}

TEST(DsdModulatorTest, RemainsStableUnderFullScaleOverloadAndRecovers) {
    constexpr int kPcmRate = 44100;
    constexpr int kChannels = 2;
    DsdModulator mod(kPcmRate, kChannels, DsdRate::Dsd64);

    // Hit the modulator with an abusive full-scale square + impulse burst (+3 dB overload).
    std::vector<double> abuse(1024 * kChannels);
    for (std::size_t i = 0; i < 1024; ++i) {
        const double v = (i % 32 < 16) ? 1.4 : -1.4;
        abuse[i * 2] = v;
        abuse[i * 2 + 1] = -v;
    }
    std::vector<float> dopOut;
    mod.processToDopFloat(abuse, dopOut);
    for (const float s : dopOut) {
        ASSERT_TRUE(std::isfinite(s));
    }

    // Immediately follow with a clean coherent sine and verify the modulator recovers > 105 dB SNR.
    constexpr double kFsDsd = static_cast<double>(DsdModulator::dsdBitRateFor(DsdRate::Dsd64));
    constexpr double kToneHz = 23.0 * kFsDsd / 65536.0;
    constexpr std::size_t kCleanFrames = 3072;
    std::vector<double> clean(kCleanFrames * kChannels);
    for (std::size_t i = 0; i < kCleanFrames; ++i) {
        const double s = std::sin(2.0 * kPi * kToneHz * static_cast<double>(i) / kPcmRate);
        clean[i * 2] = s;
        clean[i * 2 + 1] = s;
    }
    std::vector<std::uint8_t> dsdBytes;
    mod.processToDsdBytes(clean, dsdBytes);
    const double snr = measurePassbandSnrDb(dsdBytes, kChannels, 0, mod.dsdBitRate(), kToneHz);
    EXPECT_GT(snr, 105.0);
}

} // namespace
} // namespace opus::audio
