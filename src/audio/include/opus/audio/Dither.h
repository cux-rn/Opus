// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace opus::audio {

enum class DitherMode {
    Off,    ///< Bit-perfect bypass (no dither or quantization).
    Tpdf,   ///< Triangular PDF dither (flat spectrum, 2 LSB p-p, eliminates quantization harmonics).
    Shaped, ///< High-pass TPDF + 2nd-order psychoacoustic error-feedback noise shaping.
};

/// 64-bit floating-point TPDF & psychoacoustic noise-shaping output quantizer/ditherer.
/// Runs on the audio processing thread prior to device bit-depth conversion; pure C++, no Qt.
class Dither {
public:
    Dither(int channels, DitherMode mode, int targetBits);

    void configure(DitherMode mode, int targetBits);
    void reset() noexcept;

    [[nodiscard]] bool active() const noexcept {
        return m_mode != DitherMode::Off && (m_targetBits == 16 || m_targetBits == 24);
    }
    [[nodiscard]] DitherMode mode() const noexcept { return m_mode; }
    [[nodiscard]] int targetBits() const noexcept { return m_targetBits; }

    /// Applies dithering and quantization in place to interleaved 64-bit float frames ([-1, +1]).
    void process(std::span<double> interleaved) noexcept;

private:
    struct ChannelState {
        double prevUniform = 0.0; ///< Previous uniform sample for high-pass TPDF.
        double err1 = 0.0;        ///< 1-sample delayed quantization error (noise shaping).
        double err2 = 0.0;        ///< 2-sample delayed quantization error (noise shaping).
    };

    [[nodiscard]] double nextUniform() noexcept;

    int m_channels = 2;
    DitherMode m_mode = DitherMode::Off;
    int m_targetBits = 24;
    double m_scale = 8388608.0;
    double m_invScale = 1.0 / 8388608.0;
    double m_maxCode = 8388607.0;
    std::uint64_t m_rngState = 0x9E3779B97F4A7C15ULL;
    std::vector<ChannelState> m_ch;
};

} // namespace opus::audio
