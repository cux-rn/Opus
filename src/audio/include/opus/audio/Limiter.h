// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace opus::audio {

struct LimiterSettings {
    double ceilingDb = -1.0;  ///< dBTP when truePeak, else dBFS.
    double lookaheadMs = 2.0; ///< The gain reaches its target over this time, before the peak.
    double releaseMs = 80.0;  ///< Time constant of the return to unity gain.
    bool truePeak = true;     ///< Also catch peaks between samples (8x oversampled detection).
};

/// Brick-wall look-ahead limiter (ARCHITECTURE §4.1 "限幅", §4.5): keeps speed changes, EQ
/// boosts and positive ReplayGain from clipping.
///
/// - Every output sample stays within the ceiling, exactly. Peaks between samples stay within
///   it to the accuracy of the 8x oversampled detector (see kTaps).
/// - The gain is the same for all channels, so the stereo image does not move.
/// - Below the ceiling it is transparent: the output is the input, delayed, bit for bit.
///
/// Output is the input delayed by latencyFrames(). Allocates only in the constructor.
/// [thread: audio-proc]
class Limiter {
public:
    Limiter(int sampleRate, int channels, LimiterSettings settings = {});

    /// Limits interleaved frames in place.
    void process(std::span<double> interleaved) noexcept;
    /// Forgets all history (after a seek). The next latencyFrames() frames out are silence.
    void reset() noexcept;

    [[nodiscard]] int latencyFrames() const { return m_delay; }
    [[nodiscard]] double ceiling() const { return m_ceiling; }
    /// Updates the brick-wall ceiling in dBTP/dBFS [-6.0, -0.05] in place (zero allocation).
    void setCeilingDb(double ceilingDb) noexcept;
    /// Samples the final safety clamp had to cut. Stays 0 unless the gain logic is wrong.
    [[nodiscard]] std::uint64_t clampedSamples() const { return m_clamped; }

private:
    // 8x, 32 taps per phase: on isolated transients this under-reads true peaks by at most
    // 0.11 dB below 16 kHz and 0.5 dB below 18 kHz (tools/spike_b/tpdetector.py). A 4x / 12-tap
    // detector like ITU-R BS.1770's misses up to 1-2 dB there.
    static constexpr int kOversampling = 8;
    static constexpr int kTaps = 32; ///< Per phase; the rated sample is tap kTaps / 2 - 1.

    [[nodiscard]] double requiredGain(const double* frame) noexcept;
    [[nodiscard]] double slidingMinimum(double value) noexcept;
    [[nodiscard]] double boxAverage(double value) noexcept;

    int m_channels;
    double m_ceiling;
    bool m_truePeak;
    int m_lookahead;      ///< L frames: window of the minimum and of the average.
    int m_detectionDelay; ///< Frames the true-peak detector looks ahead of the sample it rates.
    int m_delay;          ///< Total audio delay.
    double m_releaseCoefficient;
    std::array<std::array<double, kTaps>, kOversampling - 1> m_coefficients{};

    // Detector history: the last kTaps samples per channel, written twice so that
    // [m_historyPos + 1, m_historyPos + kTaps] is always contiguous, oldest first.
    std::vector<double> m_history;
    int m_historyPos = 0;
    double m_previousInterval = 0.0; ///< Peak between the rated sample and the one before.

    double m_envelope = 1.0; ///< Required gain with the release applied (never above it).

    // Sliding minimum over the last L envelope values (monotonic queue in a ring).
    std::vector<double> m_minValues;
    std::vector<std::int64_t> m_minIndex;
    int m_minHead = 0;
    int m_minCount = 0;
    std::int64_t m_frame = 0;

    // Moving average over the last L minima.
    std::vector<double> m_box;
    int m_boxPos = 0;
    double m_boxSum = 0.0;
    int m_belowUnity = 0; ///< Values in m_box below 1; at 0 the gain is exactly 1.

    // Audio delay line, m_delay + 1 frames.
    std::vector<double> m_audio;
    int m_audioPos = 0;

    std::uint64_t m_clamped = 0;
};

} // namespace opus::audio
