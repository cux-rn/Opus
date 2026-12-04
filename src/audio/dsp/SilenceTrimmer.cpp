// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/SilenceTrimmer.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace opus::audio {

SilenceTrimResult SilenceTrimmer::process(std::span<double> interleaved, int channels, int sampleRate,
                                          SilenceSkipMode mode, bool nearTrackEnd) noexcept {
    if (channels <= 0 || interleaved.empty()) {
        return {};
    }
    const auto ch = static_cast<std::size_t>(channels);
    const std::size_t inFrames = interleaved.size() / ch;
    if (mode == SilenceSkipMode::Off) {
        return {inFrames, 0, false};
    }

    const int sr = std::max(8000, sampleRate);
    const std::size_t fadeFrames = std::max<std::size_t>(1, static_cast<std::size_t>(sr) / 200); // 5 ms
    const std::size_t trailHoldFrames = static_cast<std::size_t>(sr) * 35 / 100;                 // 350 ms
    const std::size_t midHoldFrames = static_cast<std::size_t>(sr) / 2;                          // 500 ms

    std::size_t outIdx = 0;
    std::size_t dropped = 0;
    bool earlyEof = false;

    for (std::size_t f = 0; f < inFrames; ++f) {
        const std::size_t base = f * ch;
        double peak = 0.0;
        for (std::size_t c = 0; c < ch; ++c) {
            peak = std::max(peak, std::abs(interleaved[base + c]));
        }
        const bool silent = peak < kThresholdLinear;

        if (!m_seenAudio) {
            if (silent) {
                m_droppedLeading = true;
                ++dropped;
                continue;
            }
            m_seenAudio = true;
            m_silentFrames = 0;
            if (m_droppedLeading) {
                m_fadeInTotal = fadeFrames;
                m_fadeInRemaining = fadeFrames;
                m_droppedLeading = false;
            }
        } else {
            if (silent) {
                ++m_silentFrames;
                if (nearTrackEnd && m_silentFrames >= trailHoldFrames) {
                    dropped += (inFrames - f);
                    earlyEof = true;
                    break;
                }
                if (mode == SilenceSkipMode::AllSilence && m_silentFrames > midHoldFrames) {
                    m_suppressing = true;
                    ++dropped;
                    continue;
                }
            } else {
                m_silentFrames = 0;
                if (m_suppressing) {
                    m_suppressing = false;
                    m_fadeInTotal = fadeFrames;
                    m_fadeInRemaining = fadeFrames;
                }
            }
        }

        double gain = 1.0;
        if (m_fadeInRemaining > 0 && m_fadeInTotal > 0) {
            const std::size_t step = m_fadeInTotal - m_fadeInRemaining + 1;
            const double t = static_cast<double>(step) / static_cast<double>(m_fadeInTotal);
            gain = 0.5 * (1.0 - std::cos(std::numbers::pi * t));
            --m_fadeInRemaining;
        }

        const std::size_t dstBase = outIdx * ch;
        if (dstBase != base || gain != 1.0) {
            for (std::size_t c = 0; c < ch; ++c) {
                interleaved[dstBase + c] = interleaved[base + c] * gain;
            }
        }
        ++outIdx;
    }

    return {outIdx, dropped, earlyEof};
}

} // namespace opus::audio
