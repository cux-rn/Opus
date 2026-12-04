// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace opus::library {

/// Energy / tempo progression curve for the Opus-exclusive Auto-Mix DJ Set Planner.
enum class AutoMixCurve {
    Steady,   ///< Locks onto a consistent groove (+/-10% or 2x/0.5x double-time harmonic BPM).
    RampUp,   ///< Gradually builds energy from moderate tempo up toward high-BPM climax.
    CoolDown, ///< Gently steps down tempo for late-night / wind-down sessions.
};

struct AutoMixCandidate {
    int index = -1;
    double bpm = 0.0;
    double durationSeconds = 0.0;
    int rating = 0;
    bool loved = false;
    std::string artistKey;
};

struct AutoMixOptions {
    AutoMixCurve curve = AutoMixCurve::Steady;
    double targetMinutes = 30.0;
    int maxTracks = 24;
    /// Optional starting candidate index in the input pool (-1 = pick automatically).
    int seedPoolIndex = -1;
    std::uint64_t rngSeed = 0x4F5055534D4958ULL;
};

/// Parses "steady", "rampup", or "cooldown" into `AutoMixCurve`.
[[nodiscard]] AutoMixCurve parseAutoMixCurve(std::string_view name) noexcept;

/// Plans a seamless DJ-style track sequence (returned as `AutoMixCandidate::index` values)
/// balancing harmonic BPM progression (including 2x/0.5x double-time), artist cooldown diversity,
/// personal ratings/loved affinity, and target session duration. Pure C++, no Qt.
[[nodiscard]] std::vector<int> planAutoMix(const std::vector<AutoMixCandidate>& pool,
                                           const AutoMixOptions& options = {});

} // namespace opus::library
