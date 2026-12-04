// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/core/Spring.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace opus::core {

namespace {
constexpr double kMaxSubstep = 1.0 / 240.0;
constexpr int kMaxSubsteps = 64;
constexpr double kMinResponse = 1e-3;
} // namespace

SpringCoefficients coefficientsFor(SpringParams params) noexcept {
    const double response = std::max(params.response, kMinResponse);
    const double omega = 2.0 * std::numbers::pi / response;
    return {omega * omega, 2.0 * params.dampingRatio * omega};
}

void stepSpring(SpringState& state, double target, SpringCoefficients coefficients, double dt) noexcept {
    if (!(dt > 0.0)) {
        return;
    }
    const int steps = std::clamp(static_cast<int>(std::ceil(dt / kMaxSubstep)), 1, kMaxSubsteps);
    const double h = dt / steps;
    for (int i = 0; i < steps; ++i) {
        const double acceleration =
            -coefficients.stiffness * (state.position - target) - coefficients.damping * state.velocity;
        state.velocity += acceleration * h;
        state.position += state.velocity * h;
    }
}

bool isSettled(const SpringState& state, double target, double positionEpsilon,
               double velocityEpsilon) noexcept {
    return std::abs(state.position - target) < positionEpsilon && std::abs(state.velocity) < velocityEpsilon;
}

} // namespace opus::core
