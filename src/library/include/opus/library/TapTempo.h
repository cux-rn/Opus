// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <deque>

namespace opus::library {

/// Pure C++ rolling-window BPM tap-tempo estimator with automatic idle reset, debounce,
/// and single-outlier rejection so a mistimed tap never skews the measured tempo.
class TapTempo {
public:
    struct Estimate {
        double bpm = 0.0;       ///< Rounded to 0.1 BPM in [40.0, 320.0], or 0.0 until >=2 taps.
        int tapCount = 0;       ///< Number of accepted taps in the current session.
        double stability = 0.0; ///< Tempo consistency in [0.0, 1.0] (1.0 = rock steady).
    };

    /// Records a tap at `timestampMs` (monotonic or epoch milliseconds) and returns the updated
    /// tempo estimate. Gaps > 2500 ms automatically start a fresh session; double-bounces < 120 ms
    /// are ignored without disturbing the active session.
    Estimate recordTap(std::int64_t timestampMs);

    void reset();

private:
    static constexpr std::size_t kMaxWindowTaps = 8;
    static constexpr std::int64_t kResetGapMs = 2500;
    static constexpr std::int64_t kDebounceMs = 120;

    std::deque<std::int64_t> m_taps;
    int m_sessionCount = 0;
    Estimate m_last{};
};

} // namespace opus::library
