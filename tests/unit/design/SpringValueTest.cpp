// SPDX-License-Identifier: GPL-3.0-or-later
#include "SpringValue.h"

#include <gtest/gtest.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QElapsedTimer>

namespace opus::design {
namespace {

QCoreApplication& app() {
    static int argc = 1;
    static char name[] = "opus_design_tests";
    static char* argv[] = {name, nullptr};
    static QCoreApplication instance(argc, argv);
    return instance;
}

void spinUntilSettled(SpringValue& spring, int timeoutMs) {
    QElapsedTimer timer;
    timer.start();
    while (spring.running() && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 16);
    }
}

TEST(SpringValue, FirstTargetIsTheRestingPosition) {
    app();
    SpringValue spring;
    spring.setTarget(42.0); // before componentComplete: no animation
    spring.componentComplete();
    EXPECT_DOUBLE_EQ(spring.value(), 42.0);
    EXPECT_FALSE(spring.running());
}

TEST(SpringValue, AnimatesToNewTargetAndStops) {
    app();
    SpringValue spring;
    spring.componentComplete();
    spring.setTarget(100.0);
    EXPECT_TRUE(spring.running());
    spinUntilSettled(spring, 3000);
    EXPECT_FALSE(spring.running());
    EXPECT_DOUBLE_EQ(spring.value(), 100.0);
}

TEST(SpringValue, NotAnimatedJumpsImmediately) {
    app();
    SpringValue spring;
    spring.componentComplete();
    spring.setAnimated(false);
    spring.setTarget(7.0);
    EXPECT_DOUBLE_EQ(spring.value(), 7.0);
    EXPECT_FALSE(spring.running());
}

TEST(SpringValue, SnapStopsMotion) {
    app();
    SpringValue spring;
    spring.componentComplete();
    spring.setTarget(50.0);
    spring.snap(-3.0);
    EXPECT_FALSE(spring.running());
    EXPECT_DOUBLE_EQ(spring.value(), -3.0);
    EXPECT_DOUBLE_EQ(spring.target(), -3.0);
}

} // namespace
} // namespace opus::design
