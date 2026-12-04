// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/core/Spring.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>

namespace opus::core {
namespace {

constexpr double kFrame = 1.0 / 60.0;

struct RunResult {
    double peak = 0.0;
    double settleSeconds = -1.0;
    bool finite = true;
};

/// Animates 0 -> 1 at 60 fps for up to `maxSeconds` and reports overshoot and settle time.
RunResult run(SpringParams params, double frame = kFrame, double maxSeconds = 4.0) {
    const SpringCoefficients c = coefficientsFor(params);
    SpringState state;
    RunResult result;
    for (double t = 0.0; t < maxSeconds; t += frame) {
        stepSpring(state, 1.0, c, frame);
        result.finite = result.finite && std::isfinite(state.position) && std::isfinite(state.velocity);
        result.peak = std::max(result.peak, state.position);
        if (result.settleSeconds < 0.0 && isSettled(state, 1.0)) {
            result.settleSeconds = t + frame;
        }
    }
    return result;
}

TEST(Spring, CoefficientsMatchDesignSystemTable) {
    // DESIGN_SYSTEM §7.2 lists k and c for unit mass.
    const auto snappy = coefficientsFor(springs::kSnappy);
    EXPECT_NEAR(snappy.stiffness, 438.6, 0.1);
    EXPECT_NEAR(snappy.damping, 36.0, 0.1);

    const auto smooth = coefficientsFor(springs::kSmooth);
    EXPECT_NEAR(smooth.stiffness, 195.0, 0.1);
    EXPECT_NEAR(smooth.damping, 27.9, 0.1);

    const auto interactive = coefficientsFor(springs::kInteractive);
    EXPECT_NEAR(interactive.stiffness, 1218.5, 0.1);
    EXPECT_NEAR(interactive.damping, 60.0, 0.1);
}

TEST(Spring, CriticallyDampedNeverOvershoots) {
    const RunResult r = run(springs::kSmooth);
    EXPECT_LE(r.peak, 1.0 + 1e-6);
    ASSERT_GT(r.settleSeconds, 0.0);
    EXPECT_LT(r.settleSeconds, 1.0);
}

TEST(Spring, UnderdampedPresetsBounceAndSettle) {
    const RunResult bouncy = run(springs::kBouncy);
    EXPECT_GT(bouncy.peak, 1.03);
    ASSERT_GT(bouncy.settleSeconds, 0.0);
    EXPECT_LT(bouncy.settleSeconds, 2.0);

    const RunResult lyric = run(springs::kLyric);
    EXPECT_GT(lyric.peak, 1.0);
    EXPECT_LT(lyric.peak, 1.06);
}

TEST(Spring, StiffSpringStaysStableOnLongFrames) {
    // A 50 ms hitch with the stiffest preset must not blow up thanks to sub-stepping.
    const RunResult r = run(springs::kInteractive, 0.05);
    EXPECT_TRUE(r.finite);
    EXPECT_GT(r.settleSeconds, 0.0);
}

TEST(Spring, NonPositiveTimeStepIsANoOp) {
    SpringState state{0.25, 1.5};
    stepSpring(state, 1.0, coefficientsFor(springs::kSmooth), 0.0);
    stepSpring(state, 1.0, coefficientsFor(springs::kSmooth), -1.0);
    EXPECT_DOUBLE_EQ(state.position, 0.25);
    EXPECT_DOUBLE_EQ(state.velocity, 1.5);
}

TEST(Spring, SettledRequiresPositionAndVelocity) {
    EXPECT_TRUE(isSettled({1.0, 0.0}, 1.0));
    EXPECT_FALSE(isSettled({1.0, 5.0}, 1.0));
    EXPECT_FALSE(isSettled({0.9, 0.0}, 1.0));
}

} // namespace
} // namespace opus::core
