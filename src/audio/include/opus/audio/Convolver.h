// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/core/Result.h"

#include <complex>
#include <cstddef>
#include <filesystem>
#include <span>
#include <vector>

namespace opus::audio {

struct ConvolverSettings {
    bool enabled = false;
    std::filesystem::path irPath;
    double wetMix = 1.0; ///< 0.0 (dry) .. 1.0 (full wet).
    double gainDb = 0.0; ///< Trim in [-18, +12] dB.

    [[nodiscard]] bool isActive() const { return enabled && !irPath.empty() && wetMix > 0.001; }
    bool operator==(const ConvolverSettings&) const = default;
};

/// 64-bit uniformly partitioned overlap-save FFT convolution engine (UPOLS) for headphone and
/// room impulse response correction (FEATURE_MATRIX §3). Pure C++, zero external dependencies.
class Convolver {
public:
    static constexpr std::size_t kBlockSize = 1024;
    static constexpr std::size_t kFftSize = kBlockSize * 2;
    static constexpr std::size_t kMaxIrSeconds = 8;

    Convolver(int sampleRate, int channels);

    /// Loads an impulse response audio file (.wav / .flac / .aiff / ...), resampling in 64-bit
    /// soxr VHQ if its sample rate differs from `sampleRate`.
    [[nodiscard]] Result<void> loadImpulseResponse(const std::filesystem::path& path);

    /// Loads interleaved 64-bit impulse response samples directly (for tests and custom IRs).
    [[nodiscard]] Result<void> loadImpulseSamples(std::span<const double> irInterleaved, int irChannels,
                                                  int irSampleRate);

    void clearImpulseResponse();
    void reset() noexcept;

    [[nodiscard]] bool loaded() const noexcept { return !m_irPartitions.empty(); }
    [[nodiscard]] int irLengthFrames() const noexcept { return m_irLengthFrames; }
    [[nodiscard]] int sampleRate() const noexcept { return m_sampleRate; }
    [[nodiscard]] int channels() const noexcept { return m_channels; }
    [[nodiscard]] std::size_t latencyFrames() const noexcept { return loaded() ? kBlockSize : 0; }

    /// Processes interleaved 64-bit float frames in place (arbitrary frame count).
    /// Note: introduces `kBlockSize` frames of block buffering delay, accounted for by `latencyFrames()`.
    void process(std::span<double> interleaved, double wetMix = 1.0, double gainLinear = 1.0);

private:
    struct ChannelData {
        std::vector<std::vector<std::complex<double>>> irFreq; ///< [partition][bin]
        std::vector<std::vector<std::complex<double>>> fdl;    ///< Frequency-domain delay line
        std::vector<double> inputOverlap;                      ///< Previous kBlockSize dry input samples
        std::vector<double> pendingIn;                         ///< Accumulates up to kBlockSize samples
        std::vector<double> readyOut;                          ///< Output ring of convolved samples
        std::vector<double> dryDelay;                          ///< Delay-matched dry samples for wet/dry mix
    };

    void convolveBlock();

    int m_sampleRate = 48000;
    int m_channels = 2;
    int m_irLengthFrames = 0;
    std::size_t m_numPartitions = 0;
    std::size_t m_fdlHead = 0;
    std::size_t m_fillPos = 0;
    std::vector<ChannelData> m_ch;
    std::vector<std::complex<double>> m_fftWork;
    std::vector<std::complex<double>> m_accum;
    bool m_irPartitionsEmpty = true;
    // Alias flag for loaded() clarity.
    std::vector<int> m_irPartitions;
};

} // namespace opus::audio
