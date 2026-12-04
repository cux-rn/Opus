// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/TubeWarmth.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace opus::audio {

TubeWarmth::TubeWarmth(int sampleRate, int channels)
    : m_sampleRate(std::max(8000, sampleRate))
    , m_channels(std::clamp(channels, 1, kMaxChannels)) {
    m_dcR = std::exp(-2.0 * std::numbers::pi * 10.0 / static_cast<double>(m_sampleRate));
    setWarmth(0.0);
}

void TubeWarmth::setWarmth(double warmth) noexcept {
    m_warmth = std::clamp(warmth, 0.0, 1.0);
    if (m_warmth <= 1e-4) {
        m_warmth = 0.0;
        m_drive = 1.0;
        m_bias = 0.0;
        m_dcBias = 0.0;
        m_norm = 1.0;
        return;
    }
    // Class-A triode asymmetric transfer: y = (tanh(drive * (x + bias)) - tanh(drive * bias)) * norm
    // Normalized by exact derivative at x = 0 so quiet signals stay at exact 0.0 dB unity gain.
    m_drive = 1.0 + 1.8 * m_warmth;
    m_bias = 0.24 * m_warmth;
    m_dcBias = std::tanh(m_drive * m_bias);
    const double slopeAtZero = m_drive * (1.0 - m_dcBias * m_dcBias);
    m_norm = slopeAtZero > 1e-6 ? (1.0 / slopeAtZero) : 1.0;
}

void TubeWarmth::reset() noexcept {
    m_prevIn.fill(0.0);
    m_prevOut.fill(0.0);
}

void TubeWarmth::process(std::span<double> interleaved) noexcept {
    if (!isActive() || m_channels <= 0) {
        return;
    }
    const auto ch = static_cast<std::size_t>(m_channels);
    const std::size_t frames = interleaved.size() / ch;
    const double drive = m_drive;
    const double bias = m_bias;
    const double dcBias = m_dcBias;
    const double norm = m_norm;
    const double r = m_dcR;

    for (std::size_t i = 0; i < frames; ++i) {
        const std::size_t base = i * ch;
        for (std::size_t c = 0; c < ch; ++c) {
            const double x = interleaved[base + c];
            const double shaped = (std::tanh(drive * (x + bias)) - dcBias) * norm;
            // 1st-order 10 Hz DC blocker eliminates asymmetric even-harmonic DC offset.
            const double y = shaped - m_prevIn[c] + r * m_prevOut[c];
            m_prevIn[c] = shaped;
            m_prevOut[c] = y;
            interleaved[base + c] = y;
        }
    }
}

} // namespace opus::audio
