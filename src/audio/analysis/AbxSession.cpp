// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/AbxSession.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <random>
#include <sstream>

namespace opus::audio {

void AbxSession::start(int totalTrials, std::uint64_t seed) {
    const int clamped = std::clamp(totalTrials, 4, 50);
    if (seed == 0) {
        std::random_device rd;
        const auto now =
            static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
        seed = (static_cast<std::uint64_t>(rd()) << 32) ^ static_cast<std::uint64_t>(rd()) ^ now;
    }
    std::mt19937_64 rng(seed);
    std::bernoulli_distribution coin(0.5);

    m_trials.clear();
    m_trials.reserve(static_cast<std::size_t>(clamped));
    for (int i = 0; i < clamped; ++i) {
        AbxTrial trial;
        trial.xIsB = coin(rng);
        m_trials.push_back(trial);
    }
    m_currentIndex = 0;
    m_active = true;
}

void AbxSession::reset() {
    m_active = false;
    m_currentIndex = 0;
    m_trials.clear();
}

bool AbxSession::currentXIsB() const noexcept {
    if (!m_active || m_trials.empty()) {
        return false;
    }
    const int idx = std::clamp(m_currentIndex, 0, static_cast<int>(m_trials.size()) - 1);
    return m_trials[static_cast<std::size_t>(idx)].xIsB;
}

bool AbxSession::slotUsesB(AbxSlot slot) const noexcept {
    switch (slot) {
    case AbxSlot::A:
        return false;
    case AbxSlot::B:
        return true;
    case AbxSlot::X:
        return currentXIsB();
    }
    return false;
}

bool AbxSession::submitGuess(bool guessedB) {
    if (!m_active || m_currentIndex < 0 || m_currentIndex >= static_cast<int>(m_trials.size())) {
        return false;
    }
    AbxTrial& trial = m_trials[static_cast<std::size_t>(m_currentIndex)];
    trial.guessedB = guessedB;
    trial.answered = true;
    ++m_currentIndex;
    return true;
}

double AbxSession::binomialPValue(int correct, int total) noexcept {
    if (total <= 0) {
        return 1.0;
    }
    if (correct <= 0) {
        return 1.0;
    }
    if (correct > total) {
        return 0.0;
    }
    // Exact upper-tail binomial sum via Pascal's row scaled by 2^-total at each step,
    // avoiding overflow for any n up to 1000+.
    std::vector<double> probs(static_cast<std::size_t>(total) + 1, 0.0);
    probs[0] = 1.0;
    for (int n = 1; n <= total; ++n) {
        for (int k = n; k >= 1; --k) {
            probs[static_cast<std::size_t>(k)] =
                0.5 * (probs[static_cast<std::size_t>(k)] + probs[static_cast<std::size_t>(k - 1)]);
        }
        probs[0] *= 0.5;
    }
    double tail = 0.0;
    for (int k = correct; k <= total; ++k) {
        tail += probs[static_cast<std::size_t>(k)];
    }
    return std::clamp(tail, 0.0, 1.0);
}

AbxSummary AbxSession::summary() const {
    AbxSummary out;
    out.totalTrials = static_cast<int>(m_trials.size());
    out.completedTrials = std::min(m_currentIndex, out.totalTrials);
    out.finished = m_active && out.totalTrials > 0 && out.completedTrials >= out.totalTrials;
    out.trials = m_trials;

    int hits = 0;
    for (const AbxTrial& t : m_trials) {
        if (t.correct()) {
            ++hits;
        }
    }
    out.correctCount = hits;
    out.pValue = out.finished ? binomialPValue(hits, out.totalTrials) : 1.0;
    out.significant = out.finished && out.pValue < 0.05;
    return out;
}

std::string AbxSession::formatReport(std::string_view modeLabel, std::string_view trackLabel,
                                     const AbxSummary& summary) {
    std::ostringstream oss;
    oss << "Opus ABX Blind Listening Test Report\n";
    oss << "Mode: " << modeLabel << "\n";
    if (!trackLabel.empty()) {
        oss << "Track: " << trackLabel << "\n";
    }
    oss << "Score: " << summary.correctCount << " / " << summary.totalTrials << "\n";
    oss << std::fixed << std::setprecision(4) << "Probability of guessing (p): " << summary.pValue << "\n";
    oss << "Result: "
        << (summary.significant ? "Statistically significant (p < 0.05)"
                                : "Consistent with guessing (p >= 0.05)")
        << "\n";
    if (!summary.trials.empty()) {
        oss << "Trials: ";
        for (std::size_t i = 0; i < summary.trials.size(); ++i) {
            const AbxTrial& t = summary.trials[i];
            if (i > 0) {
                oss << ' ';
            }
            oss << (i + 1) << ':' << (t.xIsB ? 'B' : 'A') << '/' << (t.guessedB ? 'B' : 'A')
                << (t.correct() ? '+' : '-');
        }
        oss << "\n";
    }
    return oss.str();
}

} // namespace opus::audio
