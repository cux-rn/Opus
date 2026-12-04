// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/library/AutoMixPlanner.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>
#include <unordered_set>

namespace opus::library {

namespace {

bool isValidBpm(double bpm) noexcept {
    return std::isfinite(bpm) && bpm >= 45.0 && bpm <= 300.0;
}

/// Harmonic BPM distance in log2 space, treating 1x, 2x, and 0.5x tempos as beat-compatible.
double harmonicBpmDistance(double candidateBpm, double targetBpm) noexcept {
    if (!isValidBpm(candidateBpm) || !isValidBpm(targetBpm)) {
        return 0.45; // Unknown BPM gets a neutral moderate penalty so BPM-tagged songs lead.
    }
    const double d1 = std::abs(std::log2(candidateBpm / targetBpm));
    const double d2 = std::abs(std::log2((candidateBpm * 2.0) / targetBpm)) + 0.04;
    const double dHalf = std::abs(std::log2((candidateBpm * 0.5) / targetBpm)) + 0.04;
    return std::min({d1, d2, dHalf});
}

double effectiveDuration(double durationSeconds) noexcept {
    return (std::isfinite(durationSeconds) && durationSeconds > 15.0) ? durationSeconds : 180.0;
}

} // namespace

AutoMixCurve parseAutoMixCurve(std::string_view name) noexcept {
    if (name == "rampup" || name == "ramp" || name == "warmup") {
        return AutoMixCurve::RampUp;
    }
    if (name == "cooldown" || name == "chill" || name == "night") {
        return AutoMixCurve::CoolDown;
    }
    return AutoMixCurve::Steady;
}

std::vector<int> planAutoMix(const std::vector<AutoMixCandidate>& pool, const AutoMixOptions& options) {
    if (pool.empty() || options.maxTracks <= 0) {
        return {};
    }

    // Filter out tiny sound-effect clips (< 25 s) unless everything is short.
    std::vector<std::size_t> eligible;
    eligible.reserve(pool.size());
    for (std::size_t i = 0; i < pool.size(); ++i) {
        if (pool[i].durationSeconds <= 0.0 || pool[i].durationSeconds >= 25.0) {
            eligible.push_back(i);
        }
    }
    if (eligible.empty()) {
        for (std::size_t i = 0; i < pool.size(); ++i) {
            eligible.push_back(i);
        }
    }

    std::mt19937_64 rng(options.rngSeed);
    std::uniform_real_distribution<double> jitter(0.0, 0.06);

    // 1. Choose starting track.
    std::size_t startPos = eligible.front();
    if (options.seedPoolIndex >= 0 && static_cast<std::size_t>(options.seedPoolIndex) < pool.size()) {
        startPos = static_cast<std::size_t>(options.seedPoolIndex);
    } else {
        const double idealStartBpm = options.curve == AutoMixCurve::RampUp     ? 115.0
                                     : options.curve == AutoMixCurve::CoolDown ? 172.0
                                                                               : 145.0;
        double bestScore = -std::numeric_limits<double>::infinity();
        for (const std::size_t idx : eligible) {
            const AutoMixCandidate& c = pool[idx];
            double score = -harmonicBpmDistance(c.bpm, idealStartBpm);
            if (isValidBpm(c.bpm)) {
                score += 0.25;
            }
            if (c.loved) {
                score += 0.18;
            }
            score += 0.04 * static_cast<double>(std::clamp(c.rating, 0, 5));
            score += jitter(rng);
            if (score > bestScore) {
                bestScore = score;
                startPos = idx;
            }
        }
    }

    const double targetSeconds = std::clamp(options.targetMinutes, 5.0, 180.0) * 60.0;
    const int maxTracks = std::clamp(options.maxTracks, 1, 80);

    std::vector<std::size_t> chosenPoolIndices;
    chosenPoolIndices.reserve(static_cast<std::size_t>(maxTracks));
    std::unordered_set<std::size_t> used;
    used.reserve(static_cast<std::size_t>(maxTracks) * 2);

    chosenPoolIndices.push_back(startPos);
    used.insert(startPos);
    double totalSeconds = effectiveDuration(pool[startPos].durationSeconds);

    const double startBpm = isValidBpm(pool[startPos].bpm)
                                ? pool[startPos].bpm
                                : (options.curve == AutoMixCurve::RampUp     ? 115.0
                                   : options.curve == AutoMixCurve::CoolDown ? 170.0
                                                                             : 140.0);
    const double endBpm = options.curve == AutoMixCurve::RampUp     ? std::min(220.0, startBpm * 1.48)
                          : options.curve == AutoMixCurve::CoolDown ? std::max(78.0, startBpm * 0.65)
                                                                    : startBpm;

    // 2. Greedily append the best beat-matched & artist-diverse next track along the energy curve.
    while (static_cast<int>(chosenPoolIndices.size()) < maxTracks && totalSeconds < targetSeconds) {
        const double progress = std::clamp(totalSeconds / targetSeconds, 0.0, 1.0);
        const double targetBpm = startBpm + (endBpm - startBpm) * progress;

        const std::string& prevArtist1 = pool[chosenPoolIndices.back()].artistKey;
        const std::string prevArtist2 = chosenPoolIndices.size() >= 2
                                            ? pool[chosenPoolIndices[chosenPoolIndices.size() - 2]].artistKey
                                            : std::string{};

        std::size_t bestIdx = std::numeric_limits<std::size_t>::max();
        double bestScore = -std::numeric_limits<double>::infinity();

        for (const std::size_t idx : eligible) {
            if (used.contains(idx)) {
                continue;
            }
            const AutoMixCandidate& c = pool[idx];
            double score = -harmonicBpmDistance(c.bpm, targetBpm) * 1.4;
            if (c.loved) {
                score += 0.14;
            }
            score += 0.03 * static_cast<double>(std::clamp(c.rating, 0, 5));
            if (!c.artistKey.empty()) {
                if (c.artistKey == prevArtist1) {
                    score -= 0.55; // Strongly avoid back-to-back same artist
                } else if (!prevArtist2.empty() && c.artistKey == prevArtist2) {
                    score -= 0.25;
                }
            }
            score += jitter(rng);
            if (score > bestScore) {
                bestScore = score;
                bestIdx = idx;
            }
        }

        if (bestIdx == std::numeric_limits<std::size_t>::max()) {
            break;
        }
        chosenPoolIndices.push_back(bestIdx);
        used.insert(bestIdx);
        totalSeconds += effectiveDuration(pool[bestIdx].durationSeconds);
    }

    std::vector<int> result;
    result.reserve(chosenPoolIndices.size());
    for (const std::size_t idx : chosenPoolIndices) {
        result.push_back(pool[idx].index);
    }
    return result;
}

} // namespace opus::library
