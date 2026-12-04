// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/Dither.h"

#include <algorithm>
#include <cmath>

namespace opus::audio {

Dither::Dither(int channels, DitherMode mode, int targetBits)
    : m_channels(std::max(1, channels))
    , m_ch(static_cast<std::size_t>(m_channels)) {
    configure(mode, targetBits);
}

void Dither::configure(DitherMode mode, int targetBits) {
    m_mode = mode;
    m_targetBits = (targetBits == 16 || targetBits == 24) ? targetBits : 0;
    if (m_targetBits == 16) {
        m_scale = 32768.0;
        m_invScale = 1.0 / 32768.0;
        m_maxCode = 32767.0;
    } else {
        m_scale = 8388608.0;
        m_invScale = 1.0 / 8388608.0;
        m_maxCode = 8388607.0;
    }
    reset();
}

void Dither::reset() noexcept {
    for (ChannelState& st : m_ch) {
        st.prevUniform = 0.0;
        st.err1 = 0.0;
        st.err2 = 0.0;
    }
}

double Dither::nextUniform() noexcept {
    // Fast xorshift64* PRNG mapped to [-0.5, +0.5] with 53-bit double precision.
    std::uint64_t x = m_rngState;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    m_rngState = x;
    const std::uint64_t bits = (x * 0x2545F4914F6CDD1DULL) >> 11; // 53 bits
    return static_cast<double>(bits) * (1.0 / 9007199254740992.0) - 0.5;
}

void Dither::process(std::span<double> interleaved) noexcept {
    if (!active() || interleaved.empty()) {
        return;
    }
    const auto chCount = static_cast<std::size_t>(m_channels);
    const std::size_t frames = interleaved.size() / chCount;
    const double minCode = -m_scale;

    if (m_mode == DitherMode::Tpdf) {
        for (std::size_t f = 0; f < frames; ++f) {
            const std::size_t base = f * chCount;
            for (std::size_t c = 0; c < chCount; ++c) {
                // Sum of two independent [-0.5, +0.5] uniform variables -> TPDF in [-1, +1] LSB.
                const double tpdf = nextUniform() + nextUniform();
                const double scaled = interleaved[base + c] * m_scale + tpdf;
                const double quantized = std::clamp(std::nearbyint(scaled), minCode, m_maxCode);
                interleaved[base + c] = quantized * m_invScale;
            }
        }
        return;
    }

    // High-pass TPDF + 2nd-order Lipshitz/Vanderkooy psychoacoustic error-feedback noise shaping
    // (H(z) = 1.623 z^-1 - 0.682 z^-2, |NTF(0..3 kHz)| <= -17 dB, strictly stable |p| = 0.826 < 1).
    for (std::size_t f = 0; f < frames; ++f) {
        const std::size_t base = f * chCount;
        for (std::size_t c = 0; c < chCount; ++c) {
            ChannelState& st = m_ch[c];
            const double u = nextUniform();
            const double hpTpdf = u - st.prevUniform; // High-pass TPDF in [-1, +1] LSB.
            st.prevUniform = u;

            const double target = interleaved[base + c] * m_scale + 1.623 * st.err1 - 0.682 * st.err2;
            const double quantized = std::clamp(std::nearbyint(target + hpTpdf), minCode, m_maxCode);
            const double err = target - quantized;
            st.err2 = st.err1;
            st.err1 = err;
            interleaved[base + c] = quantized * m_invScale;
        }
    }
}

} // namespace opus::audio
