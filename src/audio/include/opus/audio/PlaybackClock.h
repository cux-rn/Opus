// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstdint>

namespace opus::audio {

/// Immutable timing snapshot published by the audio engine (ARCHITECTURE §4.2).
/// Consumed lock-free by UI, lyrics, storyboard and video renderers to extrapolate smooth
/// sub-millisecond playback positions between discrete audio device clock ticks.
struct ClockSnapshot {
    int trackIndex = -1;
    double sourceSeconds = 0.0;   ///< Authoritative source position at `hostTimeSeconds`.
    double durationSeconds = 0.0; ///< Track duration in source seconds (<= 0 if unknown).
    double hostTimeSeconds = 0.0; ///< Monotonic host clock timestamp (same domain as monotonicHostSeconds()).
    double rate = 1.0;            ///< Effective source seconds elapsed per host second (e.g. speed).
    bool playing = false;
    std::uint64_t generation = 0; ///< Monotonically bumped on track switch, seek, or stream reopen.
};

/// Single-writer, multi-reader wait-free seqlock clock (ARCHITECTURE §4.2).
/// Readers never block, allocate, or contend on mutexes — safe to query at 240 Hz from the
/// render thread, video decoder thread, or UI thread concurrently.
class PlaybackClock {
public:
    /// Monotonic high-resolution host timestamp in seconds (QPC on Windows).
    [[nodiscard]] static double monotonicHostSeconds() noexcept;

    /// Publishes a new authoritative snapshot. Must be called from one writer thread at a time.
    void publish(const ClockSnapshot& snapshot) noexcept;

    /// Resets the clock to an idle snapshot.
    void reset(std::uint64_t generation = 0) noexcept;

    /// Lock-free consistent read of the latest published snapshot.
    [[nodiscard]] ClockSnapshot snapshot() const noexcept;

    /// Extrapolates the source playback position at `hostNowSeconds`.
    /// Freezes cleanly when paused, scales by `rate`, clamps to `[0, durationSeconds]` when known,
    /// and bounds forward extrapolation to `maxExtrapolationSeconds` so a stalled stream never
    /// runs away.
    [[nodiscard]] double extrapolateSeconds(double hostNowSeconds,
                                            double maxExtrapolationSeconds = 0.150) const noexcept;

    /// Convenience overload querying `monotonicHostSeconds()` automatically.
    [[nodiscard]] double nowSeconds(double maxExtrapolationSeconds = 0.150) const noexcept {
        return extrapolateSeconds(monotonicHostSeconds(), maxExtrapolationSeconds);
    }

private:
    std::atomic<std::uint64_t> m_seq{0};
    std::atomic<int> m_trackIndex{-1};
    std::atomic<double> m_sourceSeconds{0.0};
    std::atomic<double> m_durationSeconds{0.0};
    std::atomic<double> m_hostTimeSeconds{0.0};
    std::atomic<double> m_rate{1.0};
    std::atomic<bool> m_playing{false};
    std::atomic<std::uint64_t> m_generation{0};
};

/// Stateful per-consumer smoother for high-refresh (60-240 Hz) visualizers, lyrics, and video.
/// Absorbs sub-2 ms driver clock jitter and enforces monotonic progress within a continuous
/// segment, while snapping immediately on seeks, track changes, or large discontinuities.
class ClockSmoother {
public:
    /// Samples `clock` at `hostNowSeconds` and returns a smooth, jitter-free source position.
    [[nodiscard]] double sample(const PlaybackClock& clock, double hostNowSeconds) noexcept;

    /// Convenience overload using `PlaybackClock::monotonicHostSeconds()`.
    [[nodiscard]] double sampleNow(const PlaybackClock& clock) noexcept {
        return sample(clock, PlaybackClock::monotonicHostSeconds());
    }

    void reset() noexcept;

private:
    bool m_initialized = false;
    int m_lastTrack = -1;
    std::uint64_t m_lastGeneration = 0;
    double m_lastOutputSeconds = 0.0;
};

} // namespace opus::audio
