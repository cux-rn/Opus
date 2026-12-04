// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <span>

namespace opus::audio {

/// Curated 64-bit soft-knee dynamic range compression presets for late-night / low-volume listening.
enum class NightDynamicsMode {
    Off = 0, ///< Bit-perfect bypass (zero processing).
    Gentle,  ///< 2.5:1 soft-knee above -20 dBFS, +3.5 dB makeup (subtle orchestral leveling).
    Night,   ///< 4.0:1 soft-knee above -26 dBFS, +6.5 dB makeup (clear whispers, tamed peaks).
};

/// Pure C++ 64-bit stereo-linked RMS soft-knee dynamic range compressor.
/// Zero allocations, zero locks — safe on the audio processing thread.
/// Followed by the 8x oversampled True-Peak Limiter in Player so makeup gain never clips.
class DynamicCompressor {
public:
    DynamicCompressor(int sampleRate, int channels);

    void setMode(NightDynamicsMode mode) noexcept;
    [[nodiscard]] NightDynamicsMode mode() const noexcept { return m_mode; }
    [[nodiscard]] bool isActive() const noexcept { return m_mode != NightDynamicsMode::Off; }
    void reset() noexcept;

    /// Processes interleaved 64-bit PCM frames in place.
    void process(std::span<double> interleaved) noexcept;

private:
    void updateCoefficients() noexcept;

    int m_sampleRate = 48000;
    int m_channels = 2;
    NightDynamicsMode m_mode = NightDynamicsMode::Off;

    double m_thresholdDb = -20.0;
    double m_ratio = 2.5;
    double m_kneeDb = 10.0;
    double m_makeupLinear = 1.0;
    double m_attackCoeff = 0.0;
    double m_releaseCoeff = 0.0;
    double m_envSq = 0.0;
};

} // namespace opus::audio
