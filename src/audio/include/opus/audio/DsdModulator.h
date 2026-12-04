// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/audio/Resampler.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace opus::audio {

/// Real-time 1-bit DSD modulation rate (FEATURE_MATRIX §1: free PCM -> DSD).
enum class DsdRate {
    Off = 0,
    Dsd64 = 64,   ///< 2.8224 MHz 1-bit DSD (176.4 kHz 24-bit DoP)
    Dsd128 = 128, ///< 5.6448 MHz 1-bit DSD (352.8 kHz 24-bit DoP)
};

/// Real-time 64-bit 5th-order CIFF Sigma-Delta Modulator (PCM -> DSD64 / DSD128).
///
/// Signal chain:
///   PCM (any rate) -> soxr 64-bit VHQ linear-phase to 352.8/705.6 kHz
///                  -> 3-stage symmetric half-band FIR (8x -> 2.8224 / 5.6448 MHz)
///                  -> 64-bit 5th-order CIFF + dual-notch resonator SDM (H_inf = 1.5, ~119 dB SNR)
///                  -> raw 1-bit DSD bytes OR bit-exact DoP v1.1 (0x05/0xFA) 24-bit float frames.
///
/// Pure C++, zero Qt. [thread: audio-proc]
class DsdModulator {
public:
    DsdModulator(int inputSampleRate, int channels, DsdRate rate);

    [[nodiscard]] int inputSampleRate() const noexcept { return m_inputSampleRate; }
    [[nodiscard]] int channels() const noexcept { return m_channels; }
    [[nodiscard]] DsdRate rate() const noexcept { return m_rate; }
    [[nodiscard]] int dsdBitRate() const noexcept { return dsdBitRateFor(m_rate); }
    [[nodiscard]] int dopSampleRate() const noexcept { return dopPcmRateFor(m_rate); }

    /// Standard 1-bit DSD sample rate in Hz (2,822,400 for DSD64; 5,644,800 for DSD128).
    [[nodiscard]] static constexpr int dsdBitRateFor(DsdRate rate) noexcept {
        switch (rate) {
        case DsdRate::Dsd64:
            return 2822400;
        case DsdRate::Dsd128:
            return 5644800;
        case DsdRate::Off:
            return 0;
        }
        return 0;
    }

    /// Standard DoP v1.1 PCM container sample rate in Hz (176,400 for DSD64; 352,800 for DSD128).
    [[nodiscard]] static constexpr int dopPcmRateFor(DsdRate rate) noexcept {
        switch (rate) {
        case DsdRate::Dsd64:
            return 176400;
        case DsdRate::Dsd128:
            return 352800;
        case DsdRate::Off:
            return 0;
        }
        return 0;
    }

    /// Packs a 24-bit DoP word (`marker` in bits [23:16], `payload16` in bits [15:0]) into an
    /// IEEE-754 float32 sample that round-trips bit-exact through `convertFromFloat(..., Int24In32)`.
    [[nodiscard]] static constexpr float packDopWordToFloat(std::uint8_t marker,
                                                            std::uint16_t payload16) noexcept {
        const std::uint32_t raw24 = (static_cast<std::uint32_t>(marker) << 16) | payload16;
        // Sign-extend 24-bit two's complement into int32: 0x05xxxx -> positive, 0xFAxxxx -> negative.
        const std::int32_t signed24 = (raw24 & 0x800000u) != 0u
                                          ? static_cast<std::int32_t>(raw24 | 0xFF000000u)
                                          : static_cast<std::int32_t>(raw24);
        return static_cast<float>(signed24) / 8388608.0f;
    }

    /// Standard DoP v1.1 silent mute sample (alternating `0x056969` / `0xFA6969` pattern).
    [[nodiscard]] static constexpr float dopSilenceFloat(bool oddFrame) noexcept {
        return packDopWordToFloat(oddFrame ? 0xFAu : 0x05u, 0x6969u);
    }

    /// Converts interleaved 64-bit PCM samples (`frames * channels`) into interleaved DoP v1.1
    /// float32 samples ready for bit-exact `Int24In32` WASAPI Exclusive output.
    /// Appends to `outDopInterleaved` (caller clears or reuses).
    void processToDopFloat(std::span<const double> pcmInterleaved, std::vector<float>& outDopInterleaved);

    /// Converts interleaved 64-bit PCM samples into raw 1-bit DSD bytes (MSB-first, interleaved per
    /// channel: 1 byte per 8 DSD bits per channel). Useful for native DSD or spectral analysis.
    void processToDsdBytes(std::span<const double> pcmInterleaved, std::vector<std::uint8_t>& outDsdBytes);

    /// Resets all resampler, FIR, modulator, and DoP framing state cleanly.
    void reset();

private:
    struct ChannelState {
        // 3 cascaded half-band 2x FIR delay lines (Stage1: 12 taps, Stage2: 8 taps, Stage3: 6 taps)
        std::array<double, 16> hb1{};
        std::array<double, 16> hb2{};
        std::array<double, 16> hb3{};
        std::size_t hb1Pos = 0;
        std::size_t hb2Pos = 0;
        std::size_t hb3Pos = 0;

        // 5th-order CIFF + 2-resonator Sigma-Delta Modulator integrators
        double s1 = 0.0;
        double s2 = 0.0;
        double s3 = 0.0;
        double s4 = 0.0;
        double s5 = 0.0;

        // Bit accumulator for packing 16 DSD bits into one DoP frame (or 8 bits into one byte)
        std::uint16_t bitAcc = 0;
        int bitCount = 0;
    };

    void upsampleInputToStage1(std::span<const double> pcmInterleaved, std::vector<double>& stage1Out);
    [[nodiscard]] std::uint8_t modulateSingleBit(ChannelState& ch, double x) noexcept;
    void pushStage1Sample(ChannelState& ch, double sample, std::array<std::uint8_t, 8>& bitsOut) noexcept;

    int m_inputSampleRate = 44100;
    int m_channels = 2;
    DsdRate m_rate = DsdRate::Dsd64;
    int m_stage1Rate = 352800;

    // 5th-order CIFF coefficients (selected for DSD64 or DSD128, H_inf = 1.50)
    double m_g1 = 0.0;
    double m_g2 = 0.0;
    std::array<double, 5> m_a{};

    std::unique_ptr<FixedResampler> m_resampler;
    std::vector<double> m_stage1Buf;
    std::vector<ChannelState> m_states;
    bool m_dopOddFrame = false;
};

} // namespace opus::audio
