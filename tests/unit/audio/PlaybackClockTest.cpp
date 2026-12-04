// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/PlaybackClock.h"

#include <gtest/gtest.h>

#include <atomic>
#include <thread>

namespace opus::audio {
namespace {

TEST(PlaybackClockTest, ExtrapolatesPlayingTimeScalesByRateAndFreezesWhenPaused) {
    PlaybackClock clock;
    ClockSnapshot snap;
    snap.trackIndex = 2;
    snap.sourceSeconds = 10.0;
    snap.durationSeconds = 12.0;
    snap.hostTimeSeconds = 100.0;
    snap.rate = 1.5;
    snap.playing = true;
    snap.generation = 1;
    clock.publish(snap);

    // 20 ms later at 1.5x speed -> +30 ms in source time.
    EXPECT_NEAR(clock.extrapolateSeconds(100.020), 10.030, 1e-6);

    // Runaway guard caps forward extrapolation at maxExtrapolationSeconds (default 150 ms).
    EXPECT_NEAR(clock.extrapolateSeconds(105.0, 0.150), 10.0 + 0.150 * 1.5, 1e-6);

    // Duration clamp prevents overshooting track end.
    snap.sourceSeconds = 11.95;
    clock.publish(snap);
    EXPECT_NEAR(clock.extrapolateSeconds(100.100), 12.0, 1e-6);

    // Pause freezes position at authoritative sourceSeconds regardless of host elapsed time.
    snap.sourceSeconds = 4.25;
    snap.playing = false;
    clock.publish(snap);
    EXPECT_DOUBLE_EQ(clock.extrapolateSeconds(105.0), 4.25);
}

TEST(PlaybackClockTest, SmootherAbsorbsJitterKeepsMonotonicityAndSnapsOnSeek) {
    PlaybackClock clock;
    ClockSmoother smoother;

    ClockSnapshot snap;
    snap.trackIndex = 0;
    snap.sourceSeconds = 5.000;
    snap.durationSeconds = 60.0;
    snap.hostTimeSeconds = 200.000;
    snap.rate = 1.0;
    snap.playing = true;
    snap.generation = 1;
    clock.publish(snap);

    const double t0 = smoother.sample(clock, 200.016);
    EXPECT_NEAR(t0, 5.016, 1e-6);

    // Simulate a -3 ms backward jitter from the audio driver: smoother holds monotonic.
    snap.sourceSeconds = 5.013;
    snap.hostTimeSeconds = 200.016;
    clock.publish(snap);
    const double t1 = smoother.sample(clock, 200.016);
    EXPECT_GE(t1, t0);

    // Simulate a seek (generation bump): smoother snaps immediately backwards to target.
    snap.sourceSeconds = 1.250;
    snap.hostTimeSeconds = 200.032;
    snap.generation = 2;
    clock.publish(snap);
    const double tSeek = smoother.sample(clock, 200.032);
    EXPECT_NEAR(tSeek, 1.250, 1e-6);

    // Track change also snaps immediately.
    snap.trackIndex = 1;
    snap.sourceSeconds = 0.050;
    snap.hostTimeSeconds = 200.048;
    clock.publish(snap);
    EXPECT_NEAR(smoother.sample(clock, 200.048), 0.050, 1e-6);
}

TEST(PlaybackClockTest, SmootherAdvancesLinearlyAtHighRefreshRates) {
    PlaybackClock clock;
    ClockSmoother smoother;

    ClockSnapshot snap;
    snap.trackIndex = 0;
    snap.sourceSeconds = 10.0;
    snap.durationSeconds = 120.0;
    snap.hostTimeSeconds = 500.0;
    snap.rate = 1.0;
    snap.playing = true;
    snap.generation = 1;
    clock.publish(snap);

    // Sample at 144 Hz (6.944 ms) and 240 Hz (4.167 ms) between audio ticks: must advance linearly
    // without half-step judder.
    constexpr double kDt144 = 1.0 / 144.0;
    double prev = smoother.sample(clock, 500.0);
    for (int i = 1; i <= 10; ++i) {
        const double cur = smoother.sample(clock, 500.0 + static_cast<double>(i) * kDt144);
        EXPECT_NEAR(cur - prev, kDt144, 1e-6) << "frame " << i;
        prev = cur;
    }

    constexpr double kDt240 = 1.0 / 240.0;
    const double baseHost = 500.0 + 10.0 * kDt144;
    for (int i = 1; i <= 10; ++i) {
        const double cur = smoother.sample(clock, baseHost + static_cast<double>(i) * kDt240);
        EXPECT_NEAR(cur - prev, kDt240, 1e-6) << "240Hz frame " << i;
        prev = cur;
    }
}

TEST(PlaybackClockTest, SeqlockStaysConsistentUnderConcurrentReadsAndWrites) {
    PlaybackClock clock;
    std::atomic_bool stop{false};

    std::thread writer([&] {
        for (int i = 1; i <= 50000; ++i) {
            ClockSnapshot snap;
            snap.trackIndex = i;
            snap.sourceSeconds = static_cast<double>(i) * 0.001;
            snap.durationSeconds = static_cast<double>(i) * 0.01;
            snap.hostTimeSeconds = static_cast<double>(i) * 0.002;
            snap.rate = 1.0;
            snap.playing = true;
            snap.generation = static_cast<std::uint64_t>(i);
            clock.publish(snap);
        }
        stop.store(true, std::memory_order_release);
    });

    int reads = 0;
    while (!stop.load(std::memory_order_acquire) || reads < 100) {
        const ClockSnapshot s = clock.snapshot();
        if (s.trackIndex > 0) {
            // Every field in a published snapshot must agree on the same sequence index.
            EXPECT_EQ(s.generation, static_cast<std::uint64_t>(s.trackIndex));
            EXPECT_NEAR(s.sourceSeconds, static_cast<double>(s.trackIndex) * 0.001, 1e-9);
            EXPECT_NEAR(s.hostTimeSeconds, static_cast<double>(s.trackIndex) * 0.002, 1e-9);
        }
        ++reads;
    }
    writer.join();
    EXPECT_GT(reads, 0);
}

TEST(PlaybackClockTest, MonotonicHostSecondsAdvancesNonDecreasing) {
    const double t0 = PlaybackClock::monotonicHostSeconds();
    const double t1 = PlaybackClock::monotonicHostSeconds();
    EXPECT_GT(t0, 0.0);
    EXPECT_GE(t1, t0);
}

} // namespace
} // namespace opus::audio
