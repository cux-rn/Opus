// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace opus::core {

/// A spring described the way designers think about it: how quickly it responds and how
/// much it bounces (the SwiftUI convention). See docs/DESIGN_SYSTEM.md §7.2.
struct SpringParams {
    double response = 0.45;    ///< Seconds; the period of the undamped oscillation.
    double dampingRatio = 1.0; ///< 1 is critically damped; below 1 overshoots.
};

/// Physical coefficients for a unit mass.
struct SpringCoefficients {
    double stiffness = 0.0;
    double damping = 0.0;
};

struct SpringState {
    double position = 0.0;
    double velocity = 0.0;
};

/// k = (2π / response)², c = 4π · dampingRatio / response.
/// [thread: any]
[[nodiscard]] SpringCoefficients coefficientsFor(SpringParams params) noexcept;

/// Advances `state` towards `target` by `dt` seconds with semi-implicit Euler, in sub-steps of at
/// most 1/240 s so that stiff springs stay stable at low frame rates. Callers should clamp `dt`
/// to a sane frame time (for example 50 ms); larger steps are split into at most 64 sub-steps.
/// Allocation-free and lock-free, so it is safe on real-time threads.
/// [thread: any]
void stepSpring(SpringState& state, double target, SpringCoefficients coefficients, double dt) noexcept;

/// True once the spring is close enough to `target`, and slow enough, to stop animating.
/// [thread: any]
[[nodiscard]] bool isSettled(const SpringState& state, double target, double positionEpsilon = 1e-3,
                             double velocityEpsilon = 1e-2) noexcept;

/// Design-system presets. Keep in sync with qml/Opus/Design/Motion.qml and DESIGN_SYSTEM §7.2.
namespace springs {
inline constexpr SpringParams kSnappy{0.30, 0.86};
inline constexpr SpringParams kSmooth{0.45, 1.00};
inline constexpr SpringParams kBouncy{0.50, 0.72};
inline constexpr SpringParams kGentle{0.70, 0.92};
inline constexpr SpringParams kLyric{0.62, 0.82};
inline constexpr SpringParams kInteractive{0.18, 0.86};
} // namespace springs

} // namespace opus::core
