// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/Limiter.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace opus::audio {

namespace {

/// Blackman-windowed sinc over ±halfWidth input samples: the interpolation kernel.
double windowedSinc(double t, double halfWidth) {
    if (std::abs(t) >= halfWidth) {
        return 0.0;
    }
    const double pt = std::numbers::pi * t;
    const double sinc = t == 0.0 ? 1.0 : std::sin(pt) / pt;
    const double x = pt / halfWidth;
    return sinc * (0.42 + 0.5 * std::cos(x) + 0.08 * std::cos(2.0 * x));
}

} // namespace

// How the gain is built, per frame (r = gain the rated sample needs, L = look-ahead):
//   envelope e = r on the way down, released exponentially on the way up (never above r);
//   minimum  m = min of the last L values of e;
//   gain     s = mean of the last L values of m.
// Each m in that mean is at most e of the sample L - 1 frames back, so s never exceeds the gain
// that sample needs; it is applied to that sample (hence the delay). The mean turns the step
// of the minimum into a straight ramp over L frames, so the gain never jumps.
Limiter::Limiter(int sampleRate, int channels, LimiterSettings settings)
    : m_channels(channels)
    , m_ceiling(std::pow(10.0, settings.ceilingDb / 20.0))
    , m_truePeak(settings.truePeak)
    , m_lookahead(std::max(1, static_cast<int>(std::lround(settings.lookaheadMs * sampleRate / 1000.0))))
    , m_detectionDelay(settings.truePeak ? kTaps / 2 : 0)
    , m_delay(m_detectionDelay + m_lookahead - 1)
    , m_releaseCoefficient(std::exp(-1000.0 / (std::max(settings.releaseMs, 0.01) * sampleRate)))
    , m_history(static_cast<std::size_t>(2 * kTaps * channels))
    , m_minValues(static_cast<std::size_t>(m_lookahead))
    , m_minIndex(static_cast<std::size_t>(m_lookahead))
    , m_box(static_cast<std::size_t>(m_lookahead))
    , m_audio(static_cast<std::size_t>((m_delay + 1) * channels)) {
    // Phase p estimates the signal at m + p / kOversampling, between the rated sample m
    // (tap kTaps / 2 - 1) and m + 1.
    for (int p = 1; p < kOversampling; ++p) {
        const double fraction = static_cast<double>(p) / kOversampling;
        double sum = 0.0;
        auto& phase = m_coefficients[static_cast<std::size_t>(p - 1)];
        for (int k = 0; k < kTaps; ++k) {
            const int offset = k - (kTaps / 2 - 1);
            phase[static_cast<std::size_t>(k)] = windowedSinc(fraction - offset, kTaps / 2.0);
            sum += phase[static_cast<std::size_t>(k)];
        }
        for (double& c : phase) {
            c /= sum; // unity gain at DC, so a constant level is rated exactly
        }
    }
    reset();
}

void Limiter::setCeilingDb(double ceilingDb) noexcept {
    m_ceiling = std::pow(10.0, std::clamp(ceilingDb, -6.0, -0.05) / 20.0);
}

void Limiter::reset() noexcept {
    std::fill(m_history.begin(), m_history.end(), 0.0);
    m_historyPos = 0;
    m_previousInterval = 0.0;
    m_envelope = 1.0;
    m_minHead = 0;
    m_minCount = 0;
    m_frame = 0;
    std::fill(m_box.begin(), m_box.end(), 1.0);
    m_boxPos = 0;
    m_boxSum = m_lookahead;
    m_belowUnity = 0;
    std::fill(m_audio.begin(), m_audio.end(), 0.0);
    m_audioPos = 0;
}

double Limiter::requiredGain(const double* frame) noexcept {
    double peak = 0.0;
    if (!m_truePeak) {
        for (int c = 0; c < m_channels; ++c) {
            peak = std::max(peak, std::abs(frame[c]));
        }
    } else {
        double interval = 0.0;
        for (int c = 0; c < m_channels; ++c) {
            const double* window = &m_history[static_cast<std::size_t>(c * 2 * kTaps + m_historyPos + 1)];
            peak = std::max(peak, std::abs(window[kTaps / 2 - 1]));
            for (const auto& phase : m_coefficients) {
                double v = 0.0;
                for (std::size_t k = 0; k < phase.size(); ++k) {
                    v += phase[k] * window[k];
                }
                interval = std::max(interval, std::abs(v));
            }
        }
        // The rated sample borders two intervals: the one after it and the one before.
        peak = std::max({peak, interval, m_previousInterval});
        m_previousInterval = interval;
    }
    return peak > m_ceiling ? m_ceiling / peak : 1.0;
}

double Limiter::slidingMinimum(double value) noexcept {
    const auto size = static_cast<std::size_t>(m_lookahead);
    while (m_minCount > 0 && m_minIndex[static_cast<std::size_t>(m_minHead)] <= m_frame - m_lookahead) {
        m_minHead = static_cast<int>((static_cast<std::size_t>(m_minHead) + 1) % size);
        --m_minCount;
    }
    while (m_minCount > 0) {
        const std::size_t back = (static_cast<std::size_t>(m_minHead + m_minCount) - 1) % size;
        if (m_minValues[back] < value) {
            break;
        }
        --m_minCount; // never the minimum again while `value` is in the window
    }
    const std::size_t slot = static_cast<std::size_t>(m_minHead + m_minCount) % size;
    m_minValues[slot] = value;
    m_minIndex[slot] = m_frame;
    ++m_minCount;
    return m_minValues[static_cast<std::size_t>(m_minHead)];
}

double Limiter::boxAverage(double value) noexcept {
    const auto pos = static_cast<std::size_t>(m_boxPos);
    const double old = m_box[pos];
    m_box[pos] = value;
    m_boxPos = (m_boxPos + 1) % m_lookahead;
    m_belowUnity += (value < 1.0 ? 1 : 0) - (old < 1.0 ? 1 : 0);
    if (m_belowUnity == 0) {
        m_boxSum = m_lookahead;
        return 1.0; // exactly: the transparent case stays bit-exact
    }
    m_boxSum += value - old;
    if (m_boxPos == 0) {
        m_boxSum = 0.0; // re-add once per window, so rounding never drifts
        for (const double v : m_box) {
            m_boxSum += v;
        }
    }
    return m_boxSum / m_lookahead;
}

void Limiter::process(std::span<double> interleaved) noexcept {
    const auto channels = static_cast<std::size_t>(m_channels);
    const auto ringFrames = static_cast<std::size_t>(m_delay + 1);
    for (std::size_t f = 0; f + channels <= interleaved.size(); f += channels) {
        double* frame = interleaved.data() + f;
        if (m_truePeak) {
            m_historyPos = (m_historyPos + 1) % kTaps;
            for (std::size_t c = 0; c < channels; ++c) {
                double* history = &m_history[c * 2 * kTaps];
                history[m_historyPos] = frame[c];
                history[m_historyPos + kTaps] = frame[c];
            }
        }

        const double required = requiredGain(frame);
        m_envelope =
            required < m_envelope ? required : required + (m_envelope - required) * m_releaseCoefficient;
        if (required - m_envelope < 1e-6) {
            // The release approaches from below and would never arrive: finish it (a -120 dB
            // step), so that a quiet passage is bit-exact again about 14 time constants later.
            m_envelope = required;
        }
        const double gain = boxAverage(slidingMinimum(m_envelope));
        ++m_frame;

        double* slot = &m_audio[static_cast<std::size_t>(m_audioPos) * channels];
        std::copy(frame, frame + channels, slot);
        const double* delayed =
            &m_audio[((static_cast<std::size_t>(m_audioPos) + 1) % ringFrames) * channels];
        for (std::size_t c = 0; c < channels; ++c) {
            double v = delayed[c] * gain;
            if (std::abs(v) > m_ceiling) {
                if (std::abs(v) > m_ceiling * (1.0 + 1e-12)) {
                    ++m_clamped; // not rounding: the gain was too high
                }
                v = std::copysign(m_ceiling, v);
            }
            frame[c] = v;
        }
        m_audioPos = static_cast<int>((static_cast<std::size_t>(m_audioPos) + 1) % ringFrames);
    }
}

} // namespace opus::audio
