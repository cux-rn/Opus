// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/DynamicCompressor.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace opus::audio {

DynamicCompressor::DynamicCompressor(int sampleRate, int channels)
    : m_sampleRate(std::max(8000, sampleRate))
    , m_channels(std::max(1, channels)) {
    updateCoefficients();
}

void DynamicCompressor::setMode(NightDynamicsMode mode) noexcept {
    if (mode == m_mode) {
        return;
    }
    m_mode = mode;
    updateCoefficients();
}

void DynamicCompressor::reset() noexcept {
    m_envSq = 0.0;
}

void DynamicCompressor::updateCoefficients() noexcept {
    const double fs = static_cast<double>(m_sampleRate);
    // 15 ms attack, 180 ms release for transparent, pump-free program-level smoothing.
    m_attackCoeff = std::exp(-1.0 / (0.015 * fs));
    m_releaseCoeff = std::exp(-1.0 / (0.180 * fs));
    m_kneeDb = 10.0;

    switch (m_mode) {
    case NightDynamicsMode::Off:
        m_thresholdDb = 0.0;
        m_ratio = 1.0;
        m_makeupLinear = 1.0;
        break;
    case NightDynamicsMode::Gentle:
        m_thresholdDb = -20.0;
        m_ratio = 2.5;
        m_makeupLinear = std::pow(10.0, 3.5 / 20.0);
        break;
    case NightDynamicsMode::Night:
        m_thresholdDb = -26.0;
        m_ratio = 4.0;
        m_makeupLinear = std::pow(10.0, 6.5 / 20.0);
        break;
    }
}

void DynamicCompressor::process(std::span<double> interleaved) noexcept {
    if (m_mode == NightDynamicsMode::Off || m_channels <= 0) {
        return;
    }
    const auto ch = static_cast<std::size_t>(m_channels);
    const std::size_t frames = interleaved.size() / ch;
    const double invCh = 1.0 / static_cast<double>(ch);
    const double halfKnee = m_kneeDb * 0.5;
    const double slope = 1.0 - (1.0 / m_ratio);
    const double kneeScale = slope / (2.0 * m_kneeDb);

    double envSq = m_envSq;
    for (std::size_t i = 0; i < frames; ++i) {
        const std::size_t base = i * ch;
        // Stereo-linked mean-square energy keeps left/right imaging 100% locked.
        double power = 0.0;
        for (std::size_t c = 0; c < ch; ++c) {
            const double s = interleaved[base + c];
            power += s * s;
        }
        power *= invCh;

        const double coeff = power > envSq ? m_attackCoeff : m_releaseCoeff;
        envSq = coeff * envSq + (1.0 - coeff) * power;

        // 10 * log10(envSq) == 20 * log10(rms), avoiding a sqrt per sample.
        const double levelDb = 10.0 * std::log10(std::max(envSq, 1e-12));
        const double overDb = levelDb - m_thresholdDb;

        double gainReductionDb = 0.0;
        if (overDb > halfKnee) {
            gainReductionDb = slope * overDb;
        } else if (overDb > -halfKnee) {
            const double x = overDb + halfKnee;
            gainReductionDb = kneeScale * x * x;
        }

        const double totalGain = m_makeupLinear * std::pow(10.0, -gainReductionDb / 20.0);
        for (std::size_t c = 0; c < ch; ++c) {
            interleaved[base + c] *= totalGain;
        }
    }
    m_envSq = envSq;
}

} // namespace opus::audio
