// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace opus::audio {

enum class AbxSlot {
    A,
    B,
    X,
};

struct AbxTrial {
    bool xIsB = false;
    bool guessedB = false;
    bool answered = false;

    [[nodiscard]] bool correct() const noexcept { return answered && (xIsB == guessedB); }
};

struct AbxSummary {
    int totalTrials = 0;
    int completedTrials = 0;
    int correctCount = 0;
    double pValue = 1.0;
    bool finished = false;
    bool significant = false;
    std::vector<AbxTrial> trials;
};

/// Pure C++ randomized ABX blind listening test state machine and exact binomial test.
/// Follows standard double-blind protocol: hidden X identity is revealed only after all trials finish.
class AbxSession {
public:
    /// Begins a new ABX session with @p totalTrials (clamped to [4, 50]).
    /// When @p seed is 0, seeds from std::random_device and steady_clock.
    void start(int totalTrials = 10, std::uint64_t seed = 0);

    void reset();

    [[nodiscard]] bool isActive() const noexcept { return m_active; }
    [[nodiscard]] bool isFinished() const noexcept {
        return m_active && m_currentIndex >= static_cast<int>(m_trials.size());
    }
    [[nodiscard]] int currentTrialIndex() const noexcept { return m_currentIndex; }
    [[nodiscard]] int totalTrials() const noexcept { return static_cast<int>(m_trials.size()); }

    /// Returns whether X maps to configuration B on the current trial.
    [[nodiscard]] bool currentXIsB() const noexcept;

    /// Maps an audition slot (A / B / X) to whether configuration B should be active.
    [[nodiscard]] bool slotUsesB(AbxSlot slot) const noexcept;

    /// Records the listener's verdict for the current trial and advances to the next trial.
    bool submitGuess(bool guessedB);

    /// Snapshot of progress and (once finished) exact binomial p-value and trial breakdown.
    [[nodiscard]] AbxSummary summary() const;

    /// Exact one-tailed binomial probability P(K >= correct | n = total, p = 0.5).
    [[nodiscard]] static double binomialPValue(int correct, int total) noexcept;

    /// Formats a plain-text ABX summary suitable for clipboard sharing.
    [[nodiscard]] static std::string formatReport(std::string_view modeLabel, std::string_view trackLabel,
                                                  const AbxSummary& summary);

private:
    bool m_active = false;
    int m_currentIndex = 0;
    std::vector<AbxTrial> m_trials;
};

} // namespace opus::audio
