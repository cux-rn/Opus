// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/library/TapTempo.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace opus::library {

void TapTempo::reset() {
    m_taps.clear();
    m_sessionCount = 0;
    m_last = {};
}

TapTempo::Estimate TapTempo::recordTap(std::int64_t timestampMs) {
    if (!m_taps.empty()) {
        const std::int64_t delta = timestampMs - m_taps.back();
        if (delta <= 0 || delta > kResetGapMs) {
            reset();
        } else if (delta < kDebounceMs) {
            return m_last;
        }
    }

    m_taps.push_back(timestampMs);
    if (m_taps.size() > kMaxWindowTaps) {
        m_taps.pop_front();
    }
    ++m_sessionCount;

    if (m_taps.size() < 2) {
        m_last = Estimate{0.0, m_sessionCount, 0.0};
        return m_last;
    }

    std::vector<double> intervals;
    intervals.reserve(m_taps.size() - 1);
    for (std::size_t i = 1; i < m_taps.size(); ++i) {
        intervals.push_back(static_cast<double>(m_taps[i] - m_taps[i - 1]));
    }

    // Compute median interval for robust single-outlier rejection when >= 4 intervals exist.
    std::vector<double> sorted = intervals;
    std::sort(sorted.begin(), sorted.end());
    const double median = sorted[sorted.size() / 2];

    if (intervals.size() >= 4) {
        auto worstIt = std::max_element(intervals.begin(), intervals.end(), [median](double a, double b) {
            return std::abs(a - median) < std::abs(b - median);
        });
        if (worstIt != intervals.end() && std::abs(*worstIt - median) > median * 0.15) {
            intervals.erase(worstIt);
        }
    }

    double sum = 0.0;
    for (double iv : intervals) {
        sum += iv;
    }
    const double meanMs = sum / static_cast<double>(intervals.size());
    if (meanMs <= 1.0) {
        m_last = Estimate{0.0, m_sessionCount, 0.0};
        return m_last;
    }

    double devSum = 0.0;
    for (double iv : intervals) {
        devSum += std::abs(iv - meanMs);
    }
    const double relMad = (devSum / static_cast<double>(intervals.size())) / meanMs;
    const double stability = std::clamp(1.0 - relMad * 4.0, 0.0, 1.0);

    const double rawBpm = std::clamp(60000.0 / meanMs, 40.0, 320.0);
    const double roundedBpm = std::round(rawBpm * 10.0) / 10.0;

    m_last = Estimate{roundedBpm, m_sessionCount, stability};
    return m_last;
}

} // namespace opus::library
