// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/SpectrumAnalyzer.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace opus::audio {

namespace {

constexpr float kMinFreqHz = 32.0f;
constexpr float kMaxFreqHz = 16000.0f;
constexpr float kFloorDb = -62.0f;
constexpr float kCeilDb = -4.0f;
constexpr float kAttack = 0.58f;
constexpr float kDecay = 0.20f;
constexpr float kIdleDecay = 0.80f;

/// In-place iterative radix-2 Cooley-Tukey FFT. `n` must be a power of two.
void fftRadix2(float* real, float* imag, std::size_t n) {
    // Bit-reversal permutation.
    std::size_t j = 0;
    for (std::size_t i = 1; i < n; ++i) {
        std::size_t bit = n >> 1;
        for (; (j & bit) != 0u; bit >>= 1) {
            j ^= bit;
        }
        j ^= bit;
        if (i < j) {
            std::swap(real[i], real[j]);
            std::swap(imag[i], imag[j]);
        }
    }

    // Butterfly stages.
    for (std::size_t len = 2; len <= n; len <<= 1) {
        const double angle = -2.0 * std::numbers::pi / static_cast<double>(len);
        const float wLenR = static_cast<float>(std::cos(angle));
        const float wLenI = static_cast<float>(std::sin(angle));
        const std::size_t half = len >> 1;
        for (std::size_t start = 0; start < n; start += len) {
            float wR = 1.0f;
            float wI = 0.0f;
            for (std::size_t k = 0; k < half; ++k) {
                const std::size_t u = start + k;
                const std::size_t v = u + half;
                const float tR = real[v] * wR - imag[v] * wI;
                const float tI = real[v] * wI + imag[v] * wR;
                real[v] = real[u] - tR;
                imag[v] = imag[u] - tI;
                real[u] += tR;
                imag[u] += tI;
                const float nextWR = wR * wLenR - wI * wLenI;
                wI = wR * wLenI + wI * wLenR;
                wR = nextWR;
            }
        }
    }
}

} // namespace

SpectrumAnalyzer::SpectrumAnalyzer(std::size_t bandCount)
    : m_smoothed(std::max<std::size_t>(4, bandCount), 0.0f) {
    constexpr double kTwoPi = 2.0 * std::numbers::pi;
    for (std::size_t i = 0; i < kFftSize; ++i) {
        m_window[i] = static_cast<float>(
            0.5 * (1.0 - std::cos(kTwoPi * static_cast<double>(i) / static_cast<double>(kFftSize - 1))));
    }
}

void SpectrumAnalyzer::reset() {
    std::fill(m_smoothed.begin(), m_smoothed.end(), 0.0f);
    m_oscilloscope.fill(0.0f);
}

void SpectrumAnalyzer::decay() {
    for (float& v : m_smoothed) {
        v *= kIdleDecay;
        if (v < 0.002f) {
            v = 0.0f;
        }
    }
    for (float& s : m_oscilloscope) {
        s *= kIdleDecay;
        if (std::abs(s) < 0.002f) {
            s = 0.0f;
        }
    }
}

void SpectrumAnalyzer::analyze(std::span<const float> monoSamples, int sampleRate) {
    if (monoSamples.size() < kFftSize || sampleRate <= 0) {
        decay();
        return;
    }

    const std::size_t offset = monoSamples.size() - kFftSize;

    // Trigger-stabilized rising zero-crossing capture for the 64-point oscilloscope trace.
    constexpr std::size_t kOscStride = 4; // 64 * 4 = 256 samples (~5.3 ms @ 48 kHz)
    constexpr std::size_t kOscSpan = kOscilloscopePoints * kOscStride;
    std::size_t trig = 0;
    const std::size_t searchLimit = kFftSize - kOscSpan;
    for (std::size_t i = 1; i < searchLimit; ++i) {
        const float prev = monoSamples[offset + i - 1];
        const float curr = monoSamples[offset + i];
        if (prev <= 0.0f && curr > 0.0f) {
            trig = i;
            break;
        }
    }
    for (std::size_t p = 0; p < kOscilloscopePoints; ++p) {
        const float s = monoSamples[offset + trig + p * kOscStride];
        m_oscilloscope[p] = std::isfinite(s) ? std::clamp(s, -1.0f, 1.0f) : 0.0f;
    }

    for (std::size_t i = 0; i < kFftSize; ++i) {
        const float s = monoSamples[offset + i];
        m_real[i] = std::isfinite(s) ? (s * m_window[i]) : 0.0f;
        m_imag[i] = 0.0f;
    }

    fftRadix2(m_real.data(), m_imag.data(), kFftSize);

    const std::size_t numBins = kFftSize / 2;
    const float nyquist = static_cast<float>(sampleRate) * 0.5f;
    const float maxHz = std::min(kMaxFreqHz, nyquist * 0.96f);
    const float minHz = std::min(kMinFreqHz, maxHz * 0.25f);
    const float logMin = std::log(minHz);
    const float logSpan = std::log(maxHz) - logMin;
    const float invNorm = 2.0f / static_cast<float>(kFftSize); // Compensate FFT + Hann average gain.
    const std::size_t bands = m_smoothed.size();

    for (std::size_t b = 0; b < bands; ++b) {
        const float f0 = std::exp(logMin + logSpan * (static_cast<float>(b) / static_cast<float>(bands)));
        const float f1 = std::exp(logMin + logSpan * (static_cast<float>(b + 1) / static_cast<float>(bands)));
        const auto bin0 = std::clamp<std::size_t>(
            static_cast<std::size_t>(std::floor(f0 * kFftSize / sampleRate)), 1, numBins - 1);
        const auto bin1 = std::clamp<std::size_t>(
            static_cast<std::size_t>(std::ceil(f1 * kFftSize / sampleRate)), bin0, numBins - 1);

        float peakMag = 0.0f;
        for (std::size_t k = bin0; k <= bin1; ++k) {
            const float mag = std::hypot(m_real[k], m_imag[k]) * invNorm;
            if (mag > peakMag) {
                peakMag = mag;
            }
        }

        const float db = peakMag > 1e-7f ? (20.0f * std::log10(peakMag)) : -120.0f;
        const float norm = std::clamp((db - kFloorDb) / (kCeilDb - kFloorDb), 0.0f, 1.0f);
        const float prev = m_smoothed[b];
        const float coeff = norm > prev ? kAttack : kDecay;
        m_smoothed[b] = prev + (norm - prev) * coeff;
        if (m_smoothed[b] < 0.002f) {
            m_smoothed[b] = 0.0f;
        }
    }
}

} // namespace opus::audio
