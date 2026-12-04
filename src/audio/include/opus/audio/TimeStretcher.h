// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace opus::audio {

/// How playback speed changes are applied when speed != 1.0.
enum class SpeedMode {
    Nightcore,     ///< Pitch follows speed (soxr HQ variable-rate resampler).
    PreservePitch, ///< Time-stretch without changing pitch.
};

/// Pitch-preserving time-stretch engine used when SpeedMode::PreservePitch is active.
enum class StretchAlgorithm {
    RubberBandR3, ///< Rubber Band Library v3 finer engine (highest clarity).
    Signalsmith,  ///< Signalsmith Stretch default preset (lighter, lower latency).
};

/// Real-time pitch-preserving time-stretcher (ARCHITECTURE §4.5).
///
/// Mirrors Resampler's streaming interface so Player can swap between Nightcore (soxr) and
/// PreservePitch (Rubber Band R3 / Signalsmith Stretch) transparently. Start padding and initial
/// latency are trimmed internally so the first emitted frame aligns with input frame 0.
/// [thread: audio-proc]
class TimeStretcher {
public:
    static constexpr double kMinSpeed = 0.25;
    static constexpr double kMaxSpeed = 4.0;
    static constexpr double kMinPitchSemitones = -12.0;
    static constexpr double kMaxPitchSemitones = 12.0;

    TimeStretcher(int sampleRate, int channels, StretchAlgorithm algorithm, double speed = 1.0,
                  double pitchSemitones = 0.0);
    ~TimeStretcher();
    TimeStretcher(const TimeStretcher&) = delete;
    TimeStretcher& operator=(const TimeStretcher&) = delete;

    [[nodiscard]] StretchAlgorithm algorithm() const { return m_algorithm; }
    [[nodiscard]] double speed() const { return m_speed; }
    [[nodiscard]] double pitchSemitones() const { return m_pitchSemitones; }

    /// Updates playback speed live without resetting the window state.
    void setSpeed(double speed);
    /// Updates pitch transpose in semitones [-12, +12] live without resetting window state.
    void setPitchSemitones(double semitones);

    /// Appends stretched interleaved 64-bit samples for `in` to `out`.
    void process(std::span<const double> in, std::vector<double>& out);

    /// Flushes remaining buffered audio at the end of a queue (does not reset).
    void flush(std::vector<double>& out);

    /// Output frames currently held inside the stretcher before the next input frame emerges.
    [[nodiscard]] double delayFrames() const;

    /// Discards internal state and re-primes start padding (used on seek or chain re-plumb).
    void clear();

private:
    struct State;
    void processRubberBand(std::span<const double> in, std::vector<double>& out);
    void processSignalsmith(std::span<const double> in, std::vector<double>& out);
    void drainRubberBand(std::vector<double>* out, std::size_t maxEmit = static_cast<std::size_t>(-1));

    std::unique_ptr<State> m_state;
    int m_sampleRate = 48000;
    int m_channels = 2;
    StretchAlgorithm m_algorithm = StretchAlgorithm::RubberBandR3;
    double m_speed = 1.0;
    double m_pitchSemitones = 0.0;
    std::size_t m_pendingDrop = 0;
    double m_owedOut = 0.0;
    double m_expectedOut = 0.0;
    std::int64_t m_emittedOut = 0;
};

} // namespace opus::audio
