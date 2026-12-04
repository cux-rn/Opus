// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <memory>
#include <span>
#include <vector>

namespace opus::audio {

/// Variable-rate resampler for Nightcore-style speed changes: speed and pitch move together
/// (ARCHITECTURE §4.5: soxr, high quality, variable-rate mode). The ratio can glide while
/// playing, so a speed slider never clicks. Input and output share one sample rate; `speed`
/// source frames go in for every frame that comes out.
/// [thread: audio-proc] — allocates in the constructor, and in process() only to grow `out`.
class Resampler {
public:
    static constexpr double kMaxSpeed = 4.0;

    Resampler(int channels, double speed);
    ~Resampler();
    Resampler(const Resampler&) = delete;
    Resampler& operator=(const Resampler&) = delete;

    /// Changes the speed, gliding over `glideFrames` output frames (0 = at once).
    void setSpeed(double speed, int glideFrames);
    [[nodiscard]] double speed() const { return m_speed; }

    /// Consumes all of `in` (interleaved) and appends what is ready to `out`.
    void process(std::span<const double> in, std::vector<double>& out);
    /// Frames of output still owed for input already consumed (the filter's delay).
    [[nodiscard]] double delayFrames() const;
    /// Forgets all history (after a seek).
    void clear();

private:
    struct State;
    std::unique_ptr<State> m_state;
    int m_channels;
    double m_speed;
};

/// Fixed-ratio ultra-high-quality resampler (soxr VHQ, 28-bit linear phase) for audiophile output
/// upsampling (e.g. 44.1 kHz → 88.2 / 96 / 192 kHz, FEATURE_MATRIX §1).
/// [thread: audio-proc]
class FixedResampler {
public:
    FixedResampler(int inputRate, int outputRate, int channels);
    ~FixedResampler();
    FixedResampler(const FixedResampler&) = delete;
    FixedResampler& operator=(const FixedResampler&) = delete;

    [[nodiscard]] int inputRate() const noexcept { return m_inputRate; }
    [[nodiscard]] int outputRate() const noexcept { return m_outputRate; }

    /// Consumes interleaved 64-bit PCM at `inputRate()` and appends resampled PCM at `outputRate()`.
    void process(std::span<const double> in, std::vector<double>& out);
    /// Flushes remaining filter tail at end of stream.
    void flush(std::vector<double>& out);
    /// Output frames currently held in the resampler's filter delay line.
    [[nodiscard]] double delayFrames() const;
    /// Resets filter state (used after seek).
    void clear();

private:
    struct State;
    std::unique_ptr<State> m_state;
    int m_inputRate = 48000;
    int m_outputRate = 48000;
    int m_channels = 2;
};

} // namespace opus::audio
