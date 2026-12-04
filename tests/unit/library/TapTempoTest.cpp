// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/library/TapTempo.h"

#include <gtest/gtest.h>

namespace opus::library {
namespace {

TEST(TapTempoTest, MeasuresSteadyBpmRejectsOutlierAndResetsAfterPause) {
    TapTempo tap;
    // 150 BPM => 400 ms per beat.
    EXPECT_DOUBLE_EQ(tap.recordTap(1000).bpm, 0.0);
    EXPECT_EQ(tap.recordTap(1400).tapCount, 2);
    const auto r3 = tap.recordTap(1800);
    EXPECT_NEAR(r3.bpm, 150.0, 0.1);
    EXPECT_GT(r3.stability, 0.95);

    // Accidental double-bounce < 120 ms is ignored cleanly.
    const auto bounce = tap.recordTap(1840);
    EXPECT_EQ(bounce.tapCount, 3);
    EXPECT_NEAR(bounce.bpm, 150.0, 0.1);

    // One mistimed beat followed by steady beats is trimmed out when >= 4 intervals exist.
    (void)tap.recordTap(2200);
    (void)tap.recordTap(2850); // +650 ms slip
    (void)tap.recordTap(3250); // back to 400 ms
    const auto recovered = tap.recordTap(3650);
    EXPECT_NEAR(recovered.bpm, 150.0, 0.5);

    // Pause > 2.5 s automatically starts a new session at 120 BPM (500 ms).
    const auto fresh1 = tap.recordTap(10000);
    EXPECT_EQ(fresh1.tapCount, 1);
    EXPECT_DOUBLE_EQ(fresh1.bpm, 0.0);
    const auto fresh2 = tap.recordTap(10500);
    EXPECT_NEAR(fresh2.bpm, 120.0, 0.1);
}

} // namespace
} // namespace opus::library
