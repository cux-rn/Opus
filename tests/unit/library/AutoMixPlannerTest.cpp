// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/library/AutoMixPlanner.h"

#include <gtest/gtest.h>

#include <unordered_set>
#include <vector>

namespace opus::library {
namespace {

TEST(AutoMixPlannerTest, PlansSteadyHarmonicGrooveAndAvoidsBackToBackArtists) {
    std::vector<AutoMixCandidate> pool = {
        {0, 128.0, 210.0, 5, true, "alpha"},  // seed
        {1, 129.0, 200.0, 4, false, "alpha"}, // same artist as seed -> penalized
        {2, 130.0, 200.0, 4, true, "beta"},   // harmonic match + different artist -> wins slot 1
        {3, 64.0, 210.0, 5, true, "gamma"},   // 0.5x harmonic match (64 * 2 = 128)
        {4, 175.0, 200.0, 3, false, "delta"}, // off-tempo
        {5, 127.5, 220.0, 4, false, "epsilon"},
    };

    AutoMixOptions opts;
    opts.curve = AutoMixCurve::Steady;
    opts.seedPoolIndex = 0;
    opts.targetMinutes = 15.0;
    opts.maxTracks = 5;
    opts.rngSeed = 42;

    const std::vector<int> mix = planAutoMix(pool, opts);
    ASSERT_GE(mix.size(), 4u);
    EXPECT_EQ(mix[0], 0);
    // Slot 1 must avoid repeating artist "alpha" when an equally beat-compatible track exists.
    EXPECT_NE(pool[static_cast<std::size_t>(mix[1])].artistKey, "alpha");
    // No duplicate tracks.
    const std::unordered_set<int> uniq(mix.begin(), mix.end());
    EXPECT_EQ(uniq.size(), mix.size());
}

TEST(AutoMixPlannerTest, PlansRampUpAndCoolDownTempoProgressions) {
    std::vector<AutoMixCandidate> pool;
    const double bpms[] = {85, 95, 105, 118, 128, 140, 154, 168, 182, 196, 210};
    for (int i = 0; i < 11; ++i) {
        pool.push_back({i, bpms[i], 200.0, 4, false, "artist_" + std::to_string(i)});
    }

    AutoMixOptions ramp;
    ramp.curve = AutoMixCurve::RampUp;
    ramp.seedPoolIndex = 2; // 105 BPM
    ramp.targetMinutes = 18.0;
    ramp.maxTracks = 6;
    ramp.rngSeed = 7;
    const std::vector<int> up = planAutoMix(pool, ramp);
    ASSERT_GE(up.size(), 4u);
    EXPECT_LT(pool[static_cast<std::size_t>(up.front())].bpm, pool[static_cast<std::size_t>(up.back())].bpm);

    AutoMixOptions cool;
    cool.curve = AutoMixCurve::CoolDown;
    cool.seedPoolIndex = 9; // 196 BPM
    cool.targetMinutes = 18.0;
    cool.maxTracks = 6;
    cool.rngSeed = 7;
    const std::vector<int> down = planAutoMix(pool, cool);
    ASSERT_GE(down.size(), 4u);
    EXPECT_GT(pool[static_cast<std::size_t>(down.front())].bpm,
              pool[static_cast<std::size_t>(down.back())].bpm);
}

} // namespace
} // namespace opus::library
