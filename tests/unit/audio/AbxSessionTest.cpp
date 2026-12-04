// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/AbxSession.h"

#include <gtest/gtest.h>

using namespace opus::audio;

TEST(AbxSessionTest, BinomialPValuesMatchExactCombinatorics) {
    // 10 / 10 -> 1 / 1024
    EXPECT_NEAR(AbxSession::binomialPValue(10, 10), 1.0 / 1024.0, 1e-12);
    // 9 / 10 -> (1 + 10) / 1024 = 11 / 1024
    EXPECT_NEAR(AbxSession::binomialPValue(9, 10), 11.0 / 1024.0, 1e-12);
    // 8 / 10 -> (1 + 10 + 45) / 1024 = 56 / 1024
    EXPECT_NEAR(AbxSession::binomialPValue(8, 10), 56.0 / 1024.0, 1e-12);
    // 5 / 10 -> 638 / 1024
    EXPECT_NEAR(AbxSession::binomialPValue(5, 10), 638.0 / 1024.0, 1e-12);
    // 16 / 16 -> 1 / 65536
    EXPECT_NEAR(AbxSession::binomialPValue(16, 16), 1.0 / 65536.0, 1e-12);
    // 0 / 10 -> 1.0
    EXPECT_DOUBLE_EQ(AbxSession::binomialPValue(0, 10), 1.0);
}

TEST(AbxSessionTest, SessionTracksTrialsAndSignificance) {
    AbxSession session;
    session.start(10, /*seed=*/123456789ULL);
    ASSERT_TRUE(session.isActive());
    ASSERT_FALSE(session.isFinished());
    EXPECT_EQ(session.totalTrials(), 10);

    // Perfect listener always identifies X correctly.
    for (int i = 0; i < 10; ++i) {
        EXPECT_FALSE(session.slotUsesB(AbxSlot::A));
        EXPECT_TRUE(session.slotUsesB(AbxSlot::B));
        const bool expectedB = session.currentXIsB();
        EXPECT_EQ(session.slotUsesB(AbxSlot::X), expectedB);
        EXPECT_TRUE(session.submitGuess(expectedB));
    }

    EXPECT_TRUE(session.isFinished());
    EXPECT_FALSE(session.submitGuess(false));

    const AbxSummary summary = session.summary();
    EXPECT_TRUE(summary.finished);
    EXPECT_TRUE(summary.significant);
    EXPECT_EQ(summary.correctCount, 10);
    EXPECT_EQ(summary.completedTrials, 10);
    EXPECT_NEAR(summary.pValue, 1.0 / 1024.0, 1e-12);

    const std::string report =
        AbxSession::formatReport("Rubber Band R3 vs Signalsmith", "Test Track", summary);
    EXPECT_NE(report.find("10 / 10"), std::string::npos);
    EXPECT_NE(report.find("Statistically significant"), std::string::npos);
}
