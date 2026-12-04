// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <span>
#include <vector>

namespace opus::audio {

/// Lightweight 1024-point radix-2 FFT spectrum analyzer mapping PCM samples onto logarithmically
/// spaced perceptual frequency bands in [0, 1] with smooth attack/release ballistics.
/// Pure C++, no Qt; runs on the playback/UI polling thread (never on the real-time audio thread).
class SpectrumAnalyzer {
public:
    static constexpr std::size_t kFftSize = 1024;
    static constexpr std::size_t kDefaultBands = 32;
    static constexpr std::size_t kOscilloscopePoints = 64;

    explicit SpectrumAnalyzer(std::size_t bandCount = kDefaultBands);

    /// Resets smoothed bar heights to zero (e.g. on pause or track switch).
    void reset();

    /// Analyzes the latest `kFftSize` mono samples at `sampleRate` Hz and updates smoothed bands.
    void analyze(std::span<const float> monoSamples, int sampleRate);

    /// Smoothly decays all bands toward zero when playback is paused or idle.
    void decay();

    [[nodiscard]] std::span<const float> bands() const { return m_smoothed; }
    [[nodiscard]] std::size_t bandCount() const { return m_smoothed.size(); }
    /// Trigger-stabilized 64-point time-domain waveform in [-1.0, 1.0] for the live oscilloscope view.
    [[nodiscard]] std::span<const float> oscilloscope() const { return m_oscilloscope; }

private:
    std::array<float, kFftSize> m_window{};
    std::array<float, kFftSize> m_real{};
    std::array<float, kFftSize> m_imag{};
    std::array<float, kOscilloscopePoints> m_oscilloscope{};
    std::vector<float> m_smoothed;
};

} // namespace opus::audio
