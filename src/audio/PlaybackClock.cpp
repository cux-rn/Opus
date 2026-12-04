// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/PlaybackClock.h"

#include <algorithm>
#include <cmath>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <chrono>
#endif

namespace opus::audio {

namespace {

double clampExtrapolated(const ClockSnapshot& snap, double hostNowSeconds,
                         double maxExtrapolationSeconds) noexcept {
    double pos = std::max(0.0, snap.sourceSeconds);
    if (snap.playing && snap.hostTimeSeconds > 0.0 && snap.rate > 0.0) {
        const double maxDt = std::max(0.0, maxExtrapolationSeconds);
        const double dt = std::clamp(hostNowSeconds - snap.hostTimeSeconds, 0.0, maxDt);
        pos += dt * snap.rate;
    }
    if (snap.durationSeconds > 0.0) {
        pos = std::clamp(pos, 0.0, snap.durationSeconds);
    }
    return pos;
}

} // namespace

double PlaybackClock::monotonicHostSeconds() noexcept {
#ifdef _WIN32
    static const double invFrequency = []() noexcept {
        LARGE_INTEGER freq{};
        QueryPerformanceFrequency(&freq);
        return freq.QuadPart > 0 ? (1.0 / static_cast<double>(freq.QuadPart)) : 0.0;
    }();
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart) * invFrequency;
#else
    using Clock = std::chrono::steady_clock;
    return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
#endif
}

void PlaybackClock::publish(const ClockSnapshot& snap) noexcept {
    const std::uint64_t seq = m_seq.load(std::memory_order_relaxed);
    m_seq.store(seq + 1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);

    m_trackIndex.store(snap.trackIndex, std::memory_order_relaxed);
    m_sourceSeconds.store(snap.sourceSeconds, std::memory_order_relaxed);
    m_durationSeconds.store(snap.durationSeconds, std::memory_order_relaxed);
    m_hostTimeSeconds.store(snap.hostTimeSeconds, std::memory_order_relaxed);
    m_rate.store(snap.rate, std::memory_order_relaxed);
    m_playing.store(snap.playing, std::memory_order_relaxed);
    m_generation.store(snap.generation, std::memory_order_relaxed);

    m_seq.store(seq + 2, std::memory_order_release);
}

void PlaybackClock::reset(std::uint64_t generation) noexcept {
    ClockSnapshot idle;
    idle.generation = generation;
    publish(idle);
}

ClockSnapshot PlaybackClock::snapshot() const noexcept {
    ClockSnapshot out;
    for (;;) {
        const std::uint64_t before = m_seq.load(std::memory_order_acquire);
        if ((before & 1u) != 0u) {
            continue; // writer in progress
        }
        out.trackIndex = m_trackIndex.load(std::memory_order_relaxed);
        out.sourceSeconds = m_sourceSeconds.load(std::memory_order_relaxed);
        out.durationSeconds = m_durationSeconds.load(std::memory_order_relaxed);
        out.hostTimeSeconds = m_hostTimeSeconds.load(std::memory_order_relaxed);
        out.rate = m_rate.load(std::memory_order_relaxed);
        out.playing = m_playing.load(std::memory_order_relaxed);
        out.generation = m_generation.load(std::memory_order_relaxed);

        std::atomic_thread_fence(std::memory_order_acquire);
        const std::uint64_t after = m_seq.load(std::memory_order_relaxed);
        if (before == after) {
            return out;
        }
    }
}

double PlaybackClock::extrapolateSeconds(double hostNowSeconds,
                                         double maxExtrapolationSeconds) const noexcept {
    return clampExtrapolated(snapshot(), hostNowSeconds, maxExtrapolationSeconds);
}

double ClockSmoother::sample(const PlaybackClock& clock, double hostNowSeconds) noexcept {
    const ClockSnapshot snap = clock.snapshot();
    const double raw = clampExtrapolated(snap, hostNowSeconds, 0.150);

    if (!m_initialized || snap.trackIndex != m_lastTrack || snap.generation != m_lastGeneration ||
        !snap.playing) {
        m_initialized = true;
        m_lastTrack = snap.trackIndex;
        m_lastGeneration = snap.generation;
        m_lastOutputSeconds = raw;
        return raw;
    }

    const double diff = raw - m_lastOutputSeconds;
    // Large discontinuity (> 50 ms, e.g. loop/underrun recovery): snap immediately.
    if (std::abs(diff) > 0.050) {
        m_lastOutputSeconds = raw;
        return raw;
    }
    // Small backward clock jitter (<= 15 ms): hold monotonic rather than stepping backwards.
    if (diff < 0.0) {
        return m_lastOutputSeconds;
    }
    // Monotonic forward progress: advance linearly without half-step oscillation at 120-240 Hz.
    m_lastOutputSeconds = raw;
    if (snap.durationSeconds > 0.0) {
        m_lastOutputSeconds = std::min(m_lastOutputSeconds, snap.durationSeconds);
    }
    return m_lastOutputSeconds;
}

void ClockSmoother::reset() noexcept {
    m_initialized = false;
    m_lastTrack = -1;
    m_lastGeneration = 0;
    m_lastOutputSeconds = 0.0;
}

} // namespace opus::audio
