// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/BeatGridEstimator.h"

#include "opus/audio/Decoder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <numeric>
#include <vector>

namespace opus::audio {

namespace {

constexpr double kHopMs = 10.0;          // 100 Hz onset envelope
constexpr double kMaxAnalyzeSec = 900.0; // full-song coverage up to 15 min (incl. long medleys/trance mixes)
constexpr double kMinBpm = 65.0;
constexpr double kMinHintBpm = 45.0;
constexpr double kMaxBpm = 270.0;
constexpr double kPriorCenterBpm = 140.0;
constexpr double kPriorSigmaOct = 0.85;

double sampleLinear(std::span<const float> env, double index) {
    if (env.empty() || index < 0.0) {
        return 0.0;
    }
    const auto i0 = static_cast<std::size_t>(index);
    if (i0 >= env.size()) {
        return 0.0;
    }
    const std::size_t i1 = std::min(i0 + 1, env.size() - 1);
    const double frac = index - static_cast<double>(i0);
    return static_cast<double>(env[i0]) * (1.0 - frac) + static_cast<double>(env[i1]) * frac;
}

/// Fast in-place radix-2 Cooley-Tukey FFT with precomputed tables (pure C++20, zero deps).
struct Radix2Fft {
    std::size_t n = 0;
    std::vector<std::size_t> bitRev;
    std::vector<float> cosTable;
    std::vector<float> sinTable;

    explicit Radix2Fft(std::size_t size)
        : n(size)
        , bitRev(size, 0)
        , cosTable(size / 2, 0.0f)
        , sinTable(size / 2, 0.0f) {
        std::size_t bits = 0;
        while ((std::size_t{1} << bits) < n) {
            ++bits;
        }
        for (std::size_t i = 0; i < n; ++i) {
            std::size_t r = 0;
            for (std::size_t b = 0; b < bits; ++b) {
                r = (r << 1) | ((i >> b) & 1u);
            }
            bitRev[i] = r;
        }
        const double invN = -2.0 * std::numbers::pi / static_cast<double>(n);
        for (std::size_t k = 0; k < n / 2; ++k) {
            const double angle = invN * static_cast<double>(k);
            cosTable[k] = static_cast<float>(std::cos(angle));
            sinTable[k] = static_cast<float>(std::sin(angle));
        }
    }

    void transform(float* re, float* im, bool inverse = false) const {
        const std::size_t* rev = bitRev.data();
        for (std::size_t i = 0; i < n; ++i) {
            const std::size_t j = rev[i];
            if (i < j) {
                std::swap(re[i], re[j]);
                std::swap(im[i], im[j]);
            }
        }
        const float* ct = cosTable.data();
        const float* st = sinTable.data();
        const float sign = inverse ? -1.0f : 1.0f;
        for (std::size_t len = 2; len <= n; len <<= 1) {
            const std::size_t half = len >> 1;
            const std::size_t stride = n / len;
            for (std::size_t i = 0; i < n; i += len) {
                for (std::size_t j = 0; j < half; ++j) {
                    const float wr = ct[j * stride];
                    const float wi = sign * st[j * stride];
                    const std::size_t u = i + j;
                    const std::size_t v = u + half;
                    const float tr = wr * re[v] - wi * im[v];
                    const float ti = wr * im[v] + wi * re[v];
                    re[v] = re[u] - tr;
                    im[v] = im[u] - ti;
                    re[u] += tr;
                    im[u] += ti;
                }
            }
        }
        if (inverse) {
            const float invN = 1.0f / static_cast<float>(n);
            for (std::size_t i = 0; i < n; ++i) {
                re[i] *= invN;
                im[i] *= invN;
            }
        }
    }
};

/// O(N log N) unbiased autocorrelation via Wiener-Khinchin FFT.
std::vector<double> computeAutocorrelationFft(std::span<const float> env, std::size_t maxLag,
                                              bool subtractMean = false) {
    const std::size_t n = env.size();
    std::size_t fftN = 1;
    while (fftN < n * 2) {
        fftN <<= 1;
    }
    const Radix2Fft fft(fftN);
    float mean = 0.0f;
    if (subtractMean && n > 0) {
        double sum = 0.0;
        for (float v : env) {
            sum += static_cast<double>(v);
        }
        mean = static_cast<float>(sum / static_cast<double>(n));
    }
    std::vector<float> re(fftN, 0.0f);
    std::vector<float> im(fftN, 0.0f);
    for (std::size_t i = 0; i < n; ++i) {
        re[i] = env[i] - mean;
    }
    fft.transform(re.data(), im.data(), /*inverse=*/false);
    for (std::size_t k = 0; k < fftN; ++k) {
        re[k] = re[k] * re[k] + im[k] * im[k];
        im[k] = 0.0f;
    }
    fft.transform(re.data(), im.data(), /*inverse=*/true);

    const std::size_t limit = std::min(maxLag, n - 1);
    std::vector<double> ac(limit + 1, 0.0);
    for (std::size_t lag = 0; lag <= limit; ++lag) {
        ac[lag] = std::max(0.0, static_cast<double>(re[lag]) / static_cast<double>(n - lag));
    }
    return ac;
}

/// Adaptive local whitening: subtract ±100 ms mean, half-wave rectify, divide by ±1.5 s RMS.
bool whitenEnvelope(std::span<const float> raw, double hopMs, std::vector<float>& out) {
    const std::size_t n = raw.size();
    out.assign(n, 0.0f);
    if (n < 16) {
        return false;
    }

    std::vector<double> prefix(n + 1, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        prefix[i + 1] = prefix[i] + static_cast<double>(raw[i]);
    }

    const std::size_t meanHalfWin =
        static_cast<std::size_t>(std::max(2, static_cast<int>(std::llround(100.0 / hopMs))));
    std::vector<float> rect(n, 0.0f);
    double sumSq = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t lo = i > meanHalfWin ? i - meanHalfWin : 0;
        const std::size_t hi = std::min(n - 1, i + meanHalfWin);
        const double mean = (prefix[hi + 1] - prefix[lo]) / static_cast<double>(hi - lo + 1);
        const float v = std::max(0.0f, raw[i] - static_cast<float>(mean));
        rect[i] = v;
        sumSq += static_cast<double>(v) * static_cast<double>(v);
    }
    if (sumSq <= 1e-9) {
        return false;
    }
    const double globalRms = std::sqrt(sumSq / static_cast<double>(n));

    std::vector<double> sqPrefix(n + 1, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        const double v = static_cast<double>(rect[i]);
        sqPrefix[i + 1] = sqPrefix[i] + v * v;
    }
    const std::size_t rmsHalfWin =
        static_cast<std::size_t>(std::max(10, static_cast<int>(std::llround(1500.0 / hopMs))));
    const double rmsFloor = globalRms * 0.20;
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t lo = i > rmsHalfWin ? i - rmsHalfWin : 0;
        const std::size_t hi = std::min(n - 1, i + rmsHalfWin);
        const double localRms =
            std::sqrt((sqPrefix[hi + 1] - sqPrefix[lo]) / static_cast<double>(hi - lo + 1));
        const double norm = static_cast<double>(rect[i]) / std::max(localRms, rmsFloor);
        out[i] = static_cast<float>(std::min(norm, 4.5));
    }
    return true;
}

double evaluateCombRange(std::span<const float> env, double startMs, double endMs, double phaseMs,
                         double beatLengthMs, double hopMs) {
    if (env.empty() || beatLengthMs <= 0.0) {
        return 0.0;
    }
    const double maxMs = std::min(endMs, static_cast<double>(env.size() - 1) * hopMs);
    double tMs = phaseMs;
    if (tMs < startMs) {
        tMs += std::ceil((startMs - tMs) / beatLengthMs) * beatLengthMs;
    }
    double comb = 0.0;
    int hits = 0;
    for (; tMs <= maxMs; tMs += beatLengthMs) {
        const double idx = tMs / hopMs;
        comb += 0.25 * sampleLinear(env, idx - 0.5) + 0.50 * sampleLinear(env, idx) +
                0.25 * sampleLinear(env, idx + 0.5);
        ++hits;
    }
    return hits > 0 ? (comb / static_cast<double>(hits)) : 0.0;
}

double evaluateComb(std::span<const float> env, double phaseMs, double beatLengthMs, double hopMs) {
    const double totalMs = static_cast<double>(env.size() - 1) * hopMs;
    return evaluateCombRange(env, 0.0, totalMs, phaseMs, beatLengthMs, hopMs);
}

double wrapOffset(double t0, double period) {
    if (period <= 0.0 || !std::isfinite(t0)) {
        return 0.0;
    }
    double r = std::fmod(t0, period);
    if (r < 0.0) {
        r += period;
    }
    return r;
}

struct TempoEstimate {
    double beatLengthMs = 500.0;
    double clarity = 0.0;
    /// Strength of `refBeatLengthMs` in this window relative to the window's best lag (0..1+).
    double refRatio = 0.0;
};

/// Estimates tempo from whitened full-band + optional kick-band envelopes over a span.
/// Combines dual-channel gated harmonic scoring with 2:1 double-time and 3:2 triplet-alias resolution.
TempoEstimate estimateTempoFromSlices(std::span<const float> fullEnv, std::span<const float> kickEnv,
                                      double hopMs, bool refineMultiBar, double refBeatLengthMs = 0.0) {
    TempoEstimate res;
    const std::size_t n = fullEnv.size();
    const std::size_t minLag =
        std::max<std::size_t>(4, static_cast<std::size_t>(std::floor((60000.0 / kMaxBpm) / hopMs)));
    const std::size_t maxLag =
        std::min<std::size_t>(n / 3, static_cast<std::size_t>(std::ceil((60000.0 / kMinBpm) / hopMs)));
    if (n < 120 || maxLag <= minLag + 2) {
        return res;
    }

    const std::size_t maxAcLag = std::min(n / 2, maxLag * (refineMultiBar ? 8 : 4) + 4);
    const std::vector<double> acFull = computeAutocorrelationFft(fullEnv, maxAcLag);
    const bool hasKick = (kickEnv.size() == n);
    const std::vector<double> acKick =
        hasKick ? computeAutocorrelationFft(kickEnv, maxAcLag) : std::vector<double>{};

    double maxFull = 1e-12;
    double maxKick = 1e-12;
    for (std::size_t lag = minLag; lag <= maxLag; ++lag) {
        maxFull = std::max(maxFull, acFull[lag]);
        if (hasKick) {
            maxKick = std::max(maxKick, acKick[lag]);
        }
    }

    // Fuse normalized full-band and kick-band autocorrelations so kick-driven 4/4 pulses
    // override rolling 16th-note trance basslines and dotted-8th synth delays.
    std::vector<double> ac(maxAcLag + 1, 0.0);
    for (std::size_t lag = 0; lag <= maxAcLag; ++lag) {
        const double nf = acFull[lag] / maxFull;
        if (hasKick && maxKick > 1e-9) {
            const double nk = acKick[lag] / maxKick;
            ac[lag] = 0.52 * nf + 0.48 * nk;
        } else {
            ac[lag] = nf;
        }
    }

    double maxAcInRange = 1e-12;
    double sumAcInRange = 0.0;
    for (std::size_t lag = minLag; lag <= maxLag; ++lag) {
        maxAcInRange = std::max(maxAcInRange, ac[lag]);
        sumAcInRange += ac[lag];
    }
    const double meanAcInRange = sumAcInRange / static_cast<double>(maxLag - minLag + 1);

    // Gated harmonic scoring: `ac[lag]` itself must be strong, preventing 3/2 troughs from winning.
    std::size_t bestLag = minLag;
    double bestScore = -1.0;
    for (std::size_t lag = minLag; lag <= maxLag; ++lag) {
        const double a1 = ac[lag];
        const double bpm = 60000.0 / (static_cast<double>(lag) * hopMs);
        double harmonicBoost = 1.0;
        if (lag * 2 <= maxAcLag) {
            harmonicBoost += 0.50 * (ac[lag * 2] / maxAcInRange);
        }
        if (lag * 3 <= maxAcLag) {
            // Above 230 BPM, 3*lag coincides with the 2-beat harmonic of a 2/3-tempo track
            // (e.g. 3*lag(270) == 2*lag(180)), so keep its boost restrained there.
            const double w3 = bpm > 230.0 ? 0.08 : 0.20;
            harmonicBoost += w3 * (ac[lag * 3] / maxAcInRange);
        }
        if (lag * 4 <= maxAcLag) {
            harmonicBoost += 0.30 * (ac[lag * 4] / maxAcInRange);
        }
        const double oct = std::log2(bpm / kPriorCenterBpm) / kPriorSigmaOct;
        double prior = std::exp(-0.5 * oct * oct);
        if (bpm > 235.0) {
            const double hiOct = std::log2(bpm / 235.0) / 0.30;
            prior *= std::exp(-0.5 * hiOct * hiOct);
        }
        const double s = a1 * harmonicBoost * (0.78 + 0.22 * prior);
        if (s > bestScore) {
            bestScore = s;
            bestLag = lag;
        }
    }

    // 2:1 double-time octave disambiguation (kick-snare 140..220 BPM vs half-time 70..110 BPM).
    auto localPeakAround = [&](std::size_t center) -> std::size_t {
        std::size_t pk = center;
        const std::size_t lo = center > minLag ? center - 1 : minLag;
        const std::size_t hi = std::min(maxLag, center + 1);
        for (std::size_t l = lo; l <= hi; ++l) {
            if (ac[l] > ac[pk]) {
                pk = l;
            }
        }
        return pk;
    };

    const double bpmAfterScore = 60000.0 / (static_cast<double>(bestLag) * hopMs);
    if (bpmAfterScore < 115.0) {
        const std::size_t halfCenter =
            static_cast<std::size_t>(std::llround(static_cast<double>(bestLag) * 0.5));
        if (halfCenter >= minLag + 1 && halfCenter + 1 <= maxLag) {
            const std::size_t halfPeak = localPeakAround(halfCenter);
            const double halfBpm = 60000.0 / (static_cast<double>(halfPeak) * hopMs);
            const double doubleThreshold = bpmAfterScore < 82.0 ? 0.32 : 0.56;
            // For 82..115 BPM songs (e.g. 90 BPM acoustic/pop ballads with 8th-note guitar strums),
            // only double to 164..220 BPM when the low-end kick channel ALSO genuinely pulses at
            // the faster tempo — otherwise keep the natural kick-driven quarter-note tempo.
            const bool kickConfirmsDouble = !hasKick || maxKick <= 1e-9 || bpmAfterScore < 82.0 ||
                                            (acKick[halfPeak] >= 0.62 * acKick[bestLag]);
            if (halfBpm <= 220.0 && kickConfirmsDouble && ac[halfPeak] >= doubleThreshold * ac[bestLag]) {
                bestLag = halfPeak;
            }
        }
    }

    // 3:2 triplet / dotted-quarter alias resolution (e.g. 113.3 BPM -> 170 BPM on Speedotrance,
    // or 120 BPM -> 180 BPM on Hardcore). On a genuine 120 BPM 4/4 track, BOTH 2/3*lag (180 BPM)
    // AND 4/3*lag (90 BPM) lie off-grid (near zero); on a false 3:2 alias, BOTH are strong peaks!
    // 3:2 triplet / dotted-quarter alias resolution (e.g. 113.3 -> 170 BPM on Speedotrance,
    // 133.3 -> 200 BPM on KiLLKiSS, 146.7 -> 220 BPM on Matusa Bomber).
    // By the periodic comb-filter property: on a genuine T-BPM track (e.g. 120 BPM), a 1.5*T comb
    // lands 2 out of 3 taps off-beat (lower mean comb than T); on a true 1.5*T-BPM track caught at
    // a 2:3 alias T, the T comb lands half its taps off-beat while 1.5*T hits every beat (higher
    // mean comb than T). Verifying with a fast 32-phase comb test cleanly separates both cases!
    const double bpmBeforeTriplet = 60000.0 / (static_cast<double>(bestLag) * hopMs);
    if (bpmBeforeTriplet >= 95.0 && bpmBeforeTriplet <= 155.0) {
        const std::size_t twoThirdsCenter =
            static_cast<std::size_t>(std::llround(static_cast<double>(bestLag) * (2.0 / 3.0)));
        if (twoThirdsCenter >= minLag + 1 && twoThirdsCenter + 1 <= maxLag) {
            // Select around 2/3*bestLag by pair score `ac[l] + 0.70*ac[2*l]` so a sharp intro
            // artifact at `twoThirdsCenter - 1` (whose 2*l lands in a trough) cannot steal the
            // true harmonic lag (e.g. KiLLKiSS lag=30/60 at 200/100 BPM vs lag=29/58).
            std::size_t ttPeak = twoThirdsCenter;
            double bestPairScore = -1.0;
            for (std::size_t l = twoThirdsCenter - 1; l <= twoThirdsCenter + 1; ++l) {
                const double pairSc = ac[l] + (l * 2 <= maxAcLag ? 0.70 * ac[l * 2] : 0.0);
                if (pairSc > bestPairScore) {
                    bestPairScore = pairSc;
                    ttPeak = l;
                }
            }
            const std::size_t twoTt = ttPeak * 2;
            const double ttBpm = 60000.0 / (static_cast<double>(ttPeak) * hopMs);
            if (ttBpm <= 232.0 && twoTt <= maxAcLag) {
                const double ac1 = ac[ttPeak];
                const double ac2 = ac[twoTt];
                const double fullRatio1 =
                    (maxFull > 1e-9 && acFull[bestLag] > 1e-9) ? (acFull[ttPeak] / acFull[bestLag]) : 1.0;
                const bool strongPair =
                    (ac1 >= 0.78 * ac[bestLag] && ac2 >= 0.68 * ac[bestLag] && fullRatio1 >= 0.72);
                const bool kickPrefersFast =
                    hasKick && maxKick > 1e-9 && (acKick[ttPeak] > acKick[bestLag] * 1.12);
                bool combPrefersFast = false;
                if (!strongPair && !kickPrefersFast && refineMultiBar && ac1 >= 0.58 * ac[bestLag] &&
                    ac2 >= 0.50 * ac[bestLag]) {
                    auto maxComb = [&](double periodMs) {
                        double best = 0.0;
                        constexpr int kSteps = 32;
                        for (int s = 0; s < kSteps; ++s) {
                            const double off =
                                (static_cast<double>(s) / static_cast<double>(kSteps)) * periodMs;
                            best = std::max(best, evaluateComb(fullEnv, off, periodMs, hopMs));
                        }
                        return best;
                    };
                    const double slowP = static_cast<double>(bestLag) * hopMs;
                    const double fastP = static_cast<double>(ttPeak) * hopMs;
                    combPrefersFast = maxComb(fastP) > maxComb(slowP) * 1.03;
                }
                if (strongPair || kickPrefersFast || combPrefersFast) {
                    bestLag = ttPeak;
                }
            }
        }
    }

    // Symmetric 2:3 fast-alias rejection above 235 BPM: prevents a 180 BPM track's 3:2 subdivision
    // (260-270 BPM) from beating the true 180 BPM pulse, while preserving genuine 220-265 BPM tracks
    // like Matusa Bomber (220 BPM) and Nyan-Nyan Eternal (242 BPM) where the fast pulse dominates.
    const double bpmAfterTriplet = 60000.0 / (static_cast<double>(bestLag) * hopMs);
    if (bpmAfterTriplet > 235.0) {
        const std::size_t slowCenter =
            static_cast<std::size_t>(std::llround(static_cast<double>(bestLag) * 1.5));
        if (slowCenter >= minLag + 2 && slowCenter + 2 <= maxLag) {
            std::size_t slowPeak = slowCenter;
            for (std::size_t l = slowCenter - 2; l <= slowCenter + 2; ++l) {
                if (ac[l] > ac[slowPeak]) {
                    slowPeak = l;
                }
            }
            const std::size_t twoFast = bestLag * 2;
            const std::size_t twoSlow = slowPeak * 2;
            if (twoFast <= maxAcLag && twoSlow <= maxAcLag) {
                const double fastPair = ac[bestLag] + 0.70 * ac[twoFast];
                const double slowPair = ac[slowPeak] + 0.70 * ac[twoSlow];
                const bool kickSupportsSlow =
                    !hasKick || maxKick <= 1e-9 || (acKick[slowPeak] >= acKick[bestLag] * 0.88);
                if (slowPair >= fastPair * 0.98 && ac[slowPeak] >= ac[bestLag] * 0.85 && kickSupportsSlow) {
                    bestLag = slowPeak;
                }
            }
        }
    }

    // 4:3 dotted-eighth / tresillo kick-syncopation alias resolution on whole-song global estimates
    // (e.g. Anamanaguchi "Miku" at 128 BPM whose 3-sixteenth / 3/4-beat kick pattern creates a
    // dominant kick AC peak at 170.67 BPM while full-spectrum melody/snare/chords and phase-locked
    // combs remain aligned to 128 BPM). Strictly requires:
    //  1) full-spectrum AC at 4/3*lag already matches/beats fast lag (both 1x and 2x),
    //  2) kick AC is specifically depressed at 4/3*lag (<= 0.72x fast lag, distinguishing kick-only
    //     tresillo syncopation from genuine ~168 BPM trance tracks like SHIKI "AIR" where kick AC
    //     stays strong at both lags), and
    //  3) both full-spectrum and kick phase-locked combs score higher at 4/3*lag.
    if (refineMultiBar && hasKick && maxFull > 1e-9 && maxKick > 1e-9) {
        const double bpmBefore43 = 60000.0 / (static_cast<double>(bestLag) * hopMs);
        if (bpmBefore43 >= 150.0 && bpmBefore43 <= 220.0) {
            const std::size_t fourThirdsCenter =
                static_cast<std::size_t>(std::llround(static_cast<double>(bestLag) * (4.0 / 3.0)));
            if (fourThirdsCenter >= minLag + 2 && fourThirdsCenter + 2 <= maxLag) {
                std::size_t ftPeak = fourThirdsCenter;
                for (std::size_t l = fourThirdsCenter - 2; l <= fourThirdsCenter + 2; ++l) {
                    if (acFull[l] > acFull[ftPeak]) {
                        ftPeak = l;
                    }
                }
                const std::size_t twoFast = bestLag * 2;
                const std::size_t twoFt = ftPeak * 2;
                if (twoFast <= maxAcLag && twoFt <= maxAcLag && acFull[bestLag] > 1e-9 &&
                    acFull[twoFast] > 1e-9 && acKick[bestLag] > 1e-9) {
                    const bool fullPrefers43 = (acFull[ftPeak] >= acFull[bestLag] * 0.88) &&
                                               (acFull[twoFt] >= acFull[twoFast] * 0.88);
                    const bool kickOnlySyncopation = (acKick[ftPeak] <= acKick[bestLag] * 0.65);
                    if (fullPrefers43 && kickOnlySyncopation) {
                        bestLag = ftPeak;
                    }
                }
            }
        }
    }

    // 2:1 double-time demotion on whole-song global tempo estimates (`refineMultiBar`):
    // (a) Above 248 BPM (e.g. 135 BPM vocal/Eurobeat tracked at 8th-note 270 BPM like `Don't let you down`),
    //     prefer the natural half-speed quarter-note tempo when `2 * bestLag` is strongly supported
    //     in both fused and kick autocorrelation (keeps genuine 242 BPM `Nyan-Nyan Eternal` untouched).
    // (b) In 205..248 BPM (e.g. 110 BPM orchestral ballad `GIRAFFE BLUES` whose dense 8th-note backing
    //     let 220 BPM edge past 110 BPM), demote to half-speed ONLY when BOTH fused & kick AC stay
    //     strong at `2 * bestLag` AND zero-mean autocovariance retains strong bar/half-bar periodicity
    //     at `4 * bestLag` (genuine 220-242 BPM hardcore like `Matusa Bomber` and `Nyan-Nyan Eternal`
    //     decay sharply at `2 * bestLag` in kick AC and `4 * bestLag` in zero-mean AC).
    if (refineMultiBar) {
        const double bpmBeforeDoubleDemote = 60000.0 / (static_cast<double>(bestLag) * hopMs);
        const std::size_t doubleCenter = bestLag * 2;
        if (doubleCenter >= minLag + 2 && doubleCenter + 2 <= maxLag) {
            std::size_t doublePeak = doubleCenter;
            for (std::size_t l = doubleCenter - 2; l <= doubleCenter + 2; ++l) {
                if (ac[l] > ac[doublePeak]) {
                    doublePeak = l;
                }
            }
            const double preClarity = meanAcInRange > 1e-9 ? (ac[bestLag] / meanAcInRange) : 0.0;
            const bool kickStrongAtDouble = !hasKick || maxKick <= 1e-9 || acKick[bestLag] <= 1e-9 ||
                                            (acKick[doublePeak] >= acKick[bestLag] * 0.84);
            if (bpmBeforeDoubleDemote > 248.0 && ac[doublePeak] >= ac[bestLag] * 0.78 &&
                (!hasKick || maxKick <= 1e-9 || acKick[bestLag] <= 1e-9 ||
                 acKick[doublePeak] >= acKick[bestLag] * 0.75)) {
                bestLag = doublePeak;
            } else if (hasKick && preClarity < 1.80 && bpmBeforeDoubleDemote >= 205.0 &&
                       bpmBeforeDoubleDemote <= 248.0 && ac[doublePeak] >= ac[bestLag] * 0.85 &&
                       kickStrongAtDouble && doublePeak * 2 <= maxAcLag) {
                const std::vector<double> zmFull =
                    computeAutocorrelationFft(fullEnv, maxAcLag, /*subtractMean=*/true);
                const std::vector<double> zmKick =
                    hasKick ? computeAutocorrelationFft(kickEnv, maxAcLag, /*subtractMean=*/true)
                            : std::vector<double>{};
                const std::size_t quadLag = doublePeak * 2;
                const bool fullBarStrong =
                    zmFull[bestLag] > 1e-9 && (zmFull[quadLag] >= zmFull[bestLag] * 0.50);
                const bool kickBarStrong =
                    !hasKick || zmKick[bestLag] <= 1e-9 || (zmKick[quadLag] >= zmKick[bestLag] * 0.40);
                if (fullBarStrong && kickBarStrong) {
                    bestLag = doublePeak;
                }
            }
        }
    }

    // Parabolic + multi-bar harmonic lag refinement.
    auto parabolicLag = [&](std::size_t center) -> double {
        const double y0 = ac[center - 1];
        const double y1 = ac[center];
        const double y2 = ac[center + 1];
        const double denom = y0 - 2.0 * y1 + y2;
        if (denom < -1e-12) {
            return static_cast<double>(center) + std::clamp(0.5 * (y0 - y2) / denom, -0.5, 0.5);
        }
        return static_cast<double>(center);
    };

    double refinedLag = static_cast<double>(bestLag);
    if (bestLag > minLag && bestLag < maxLag) {
        refinedLag = parabolicLag(bestLag);
    }

    if (refineMultiBar) {
        for (int mult : {8, 4, 3, 2}) {
            const auto target =
                static_cast<std::size_t>(std::llround(refinedLag * static_cast<double>(mult)));
            const std::size_t radius = static_cast<std::size_t>(mult) + 2;
            if (target <= radius + 1 || target + radius + 1 > maxAcLag) {
                continue;
            }
            std::size_t bestM = target;
            double bestMVal = -1.0;
            for (std::size_t lag = target - radius; lag <= target + radius; ++lag) {
                if (ac[lag] > bestMVal) {
                    bestMVal = ac[lag];
                    bestM = lag;
                }
            }
            if (bestMVal > ac[bestLag] * 0.42 && bestM > target - radius && bestM < target + radius) {
                refinedLag = parabolicLag(bestM) / static_cast<double>(mult);
                break;
            }
        }
    }

    res.beatLengthMs = std::clamp(refinedLag * hopMs, 60000.0 / kMaxBpm, 60000.0 / kMinBpm);
    res.clarity = meanAcInRange > 1e-9 ? (ac[bestLag] / meanAcInRange) : 0.0;

    // Low-contrast dense-mix fallback: when positive DC baseline swamps raw autocorrelation
    // (`clarity < 1.15`, e.g. brickwall-mastered Vocaloid/pop mixes like `my crush` 165 BPM),
    // re-propose top lags via zero-mean autocovariance and verify with a phase-locked comb filter.
    if (refineMultiBar && res.clarity < 1.10) {
        const std::vector<double> zmFull =
            computeAutocorrelationFft(fullEnv, maxAcLag, /*subtractMean=*/true);
        const std::vector<double> zmKick =
            hasKick ? computeAutocorrelationFft(kickEnv, maxAcLag, /*subtractMean=*/true)
                    : std::vector<double>{};
        double maxZmF = 1e-12;
        double maxZmK = 1e-12;
        for (std::size_t l = minLag; l <= maxLag; ++l) {
            maxZmF = std::max(maxZmF, zmFull[l]);
            if (hasKick) {
                maxZmK = std::max(maxZmK, zmKick[l]);
            }
        }
        std::vector<double> zm(maxAcLag + 1, 0.0);
        for (std::size_t l = 0; l <= maxAcLag; ++l) {
            const double nf = zmFull[l] / maxZmF;
            zm[l] = (hasKick && maxZmK > 1e-9) ? (0.52 * nf + 0.48 * (zmKick[l] / maxZmK)) : nf;
        }
        auto combP2m = [&](double periodMs) {
            double bestV = 0.0;
            double sumV = 0.0;
            constexpr int kSteps = 32;
            for (int s = 0; s < kSteps; ++s) {
                const double off = (static_cast<double>(s) / static_cast<double>(kSteps)) * periodMs;
                const double v = evaluateComb(fullEnv, off, periodMs, hopMs);
                sumV += v;
                bestV = std::max(bestV, v);
            }
            return bestV / std::max(1e-9, sumV / static_cast<double>(kSteps));
        };
        auto parabolicZm = [&](std::size_t c) -> double {
            if (c == 0 || c >= maxAcLag) {
                return static_cast<double>(c);
            }
            const double d = zm[c - 1] - 2.0 * zm[c] + zm[c + 1];
            return d < -1e-12
                       ? (static_cast<double>(c) + std::clamp(0.5 * (zm[c - 1] - zm[c + 1]) / d, -0.5, 0.5))
                       : static_cast<double>(c);
        };
        const double curP2m = combP2m(res.beatLengthMs);
        double bestCandP2m = curP2m;
        double bestCandPeriodMs = res.beatLengthMs;
        double bestCandScore = curP2m;
        if (curP2m < 1.30) {
            for (std::size_t l = minLag + 1; l + 1 <= maxLag; ++l) {
                if (zm[l] < zm[l - 1] || zm[l] < zm[l + 1] || zm[l] < 0.25) {
                    continue;
                }
                const double bpm = 60000.0 / (static_cast<double>(l) * hopMs);
                if (bpm < 78.0 || bpm > 225.0) {
                    continue;
                }
                double rLag = parabolicZm(l);
                for (int mult : {8, 4, 2}) {
                    const auto tgt = static_cast<std::size_t>(std::llround(rLag * static_cast<double>(mult)));
                    const std::size_t rad = static_cast<std::size_t>(mult) + 2;
                    if (tgt <= rad + 1 || tgt + rad + 1 > maxAcLag) {
                        continue;
                    }
                    std::size_t bm = tgt;
                    for (std::size_t k = tgt - rad; k <= tgt + rad; ++k) {
                        if (zm[k] > zm[bm]) {
                            bm = k;
                        }
                    }
                    if (zm[bm] > zm[l] * 0.35 && bm > tgt - rad && bm < tgt + rad) {
                        rLag = parabolicZm(bm) / static_cast<double>(mult);
                        break;
                    }
                }
                const double pMs = rLag * hopMs;
                const double p2m = combP2m(pMs);
                const double rBpm = 60000.0 / pMs;
                // Gentle natural-tempo preference (105..205 BPM) over half-time < 95 BPM or extreme > 215
                // BPM.
                const double pref = (rBpm >= 105.0 && rBpm <= 205.0) ? 1.12 : (rBpm < 95.0 ? 0.96 : 0.94);
                const double sc = p2m * pref;
                if (sc > bestCandScore) {
                    bestCandScore = sc;
                    bestCandP2m = p2m;
                    bestCandPeriodMs = pMs;
                }
            }
            if (bestCandP2m > curP2m * 1.18) {
                res.beatLengthMs = std::clamp(bestCandPeriodMs, 60000.0 / kMaxBpm, 60000.0 / kMinBpm);
                res.clarity = std::max(res.clarity, bestCandP2m);
            }
        }
    }
    if (refBeatLengthMs > 0.0 && ac[bestLag] > 1e-9) {
        const auto refLag = static_cast<std::size_t>(std::llround(refBeatLengthMs / hopMs));
        if (refLag >= minLag && refLag <= maxLag) {
            const std::size_t lo = refLag > minLag ? refLag - 1 : minLag;
            const std::size_t hi = std::min(maxLag, refLag + 1);
            double refPeak = 0.0;
            for (std::size_t l = lo; l <= hi; ++l) {
                refPeak = std::max(refPeak, ac[l]);
            }
            // Also verify the 2-beat (half-bar) period `2 * refLag` so a 4:3 dotted-8th coincidence
            // (e.g. 132 BPM's 3/4-beat echo landing near 180 BPM) cannot impersonate globalBpm!
            const std::size_t ref2 = refLag * 2;
            if (ref2 + 1 <= maxAcLag && ref2 > 1) {
                const double ref2Peak = std::max({ac[ref2 - 1], ac[ref2], ac[ref2 + 1]});
                res.refRatio = std::min(refPeak, ref2Peak) / ac[bestLag];
            } else {
                res.refRatio = refPeak / ac[bestLag];
            }
        }
    }
    return res;
}

/// Time-varying Ellis (2007) dynamic-programming beat tracker supporting both constant and variable BPM.
/// When `localPeriodHops` is provided (size == n), each frame transitions against its local tempo P(t).
std::vector<double> trackBeatsDp(std::span<const float> localScore, double defaultPeriodHops,
                                 std::span<const double> localPeriodHops, double tightness, double hopMs) {
    const std::size_t n = localScore.size();
    if (n < 16 || defaultPeriodHops < 4.0) {
        return {};
    }

    const bool timeVarying = (localPeriodHops.size() == n);
    const int globalMinStep = std::max(4, static_cast<int>(std::floor((60000.0 / (kMaxBpm * 1.15)) / hopMs)));
    const int globalMaxStep =
        std::min(static_cast<int>(n) - 1, static_cast<int>(std::ceil((60000.0 / (kMinBpm * 0.85)) / hopMs)));

    std::vector<double> cumScore(n, 0.0);
    std::vector<int> backlink(n, -1);
    const float* scorePtr = localScore.data();
    double* cumPtr = cumScore.data();
    int* backPtr = backlink.data();

    if (!timeVarying) {
        const int minStep = std::max(4, static_cast<int>(std::floor(0.50 * defaultPeriodHops)));
        const int maxStep =
            std::min(static_cast<int>(n) - 1, static_cast<int>(std::ceil(2.00 * defaultPeriodHops)));
        if (maxStep <= minStep) {
            return {};
        }
        std::vector<double> penalty(static_cast<std::size_t>(maxStep + 1), 0.0);
        for (int d = minStep; d <= maxStep; ++d) {
            const double ratio = std::log(static_cast<double>(d) / defaultPeriodHops);
            penalty[static_cast<std::size_t>(d)] = tightness * ratio * ratio;
        }
        const double* penPtr = penalty.data();
        for (std::size_t t = 0; t < n; ++t) {
            const double obs = static_cast<double>(scorePtr[t]);
            if (static_cast<int>(t) < minStep) {
                cumPtr[t] = obs;
                continue;
            }
            const int dMax = std::min(maxStep, static_cast<int>(t));
            double bestPrev = -std::numeric_limits<double>::infinity();
            int bestIdx = -1;
            for (int d = minStep; d <= dMax; ++d) {
                const int prev = static_cast<int>(t) - d;
                const double cand = cumPtr[prev] - penPtr[d];
                if (cand > bestPrev) {
                    bestPrev = cand;
                    bestIdx = prev;
                }
            }
            if (static_cast<double>(t) <= defaultPeriodHops * 2.0 && 0.0 > bestPrev) {
                cumPtr[t] = obs;
            } else {
                cumPtr[t] = obs + bestPrev;
                backPtr[t] = bestIdx;
            }
        }
    } else {
        // Precompute log(d) table for ultra-fast time-varying transition evaluation.
        std::vector<double> logD(static_cast<std::size_t>(globalMaxStep + 2), 0.0);
        for (int d = 1; d <= globalMaxStep + 1; ++d) {
            logD[static_cast<std::size_t>(d)] = std::log(static_cast<double>(d));
        }
        const double* logDPtr = logD.data();
        const double* perPtr = localPeriodHops.data();

        for (std::size_t t = 0; t < n; ++t) {
            const double obs = static_cast<double>(scorePtr[t]);
            const double p =
                std::clamp(perPtr[t], static_cast<double>(globalMinStep), static_cast<double>(globalMaxStep));
            const double logP = std::log(p);
            const int minStep = std::max(globalMinStep, static_cast<int>(std::floor(0.62 * p)));
            const int maxStep =
                std::min({globalMaxStep, static_cast<int>(t), static_cast<int>(std::ceil(1.60 * p))});
            if (static_cast<int>(t) < minStep || maxStep < minStep) {
                cumPtr[t] = obs;
                continue;
            }
            double bestPrev = -std::numeric_limits<double>::infinity();
            int bestIdx = -1;
            for (int d = minStep; d <= maxStep; ++d) {
                const int prev = static_cast<int>(t) - d;
                const double diff = logDPtr[d] - logP;
                const double cand = cumPtr[prev] - tightness * diff * diff;
                if (cand > bestPrev) {
                    bestPrev = cand;
                    bestIdx = prev;
                }
            }
            if (static_cast<double>(t) <= p * 2.0 && 0.0 > bestPrev) {
                cumPtr[t] = obs;
            } else {
                cumPtr[t] = obs + bestPrev;
                backPtr[t] = bestIdx;
            }
        }
    }

    const double endPeriod = timeVarying ? localPeriodHops.back() : defaultPeriodHops;
    const std::size_t tailStart = n > static_cast<std::size_t>(std::ceil(endPeriod * 2.0))
                                      ? n - static_cast<std::size_t>(std::ceil(endPeriod * 2.0))
                                      : 0;
    std::size_t bestEnd = tailStart;
    double bestEndScore = -std::numeric_limits<double>::infinity();
    for (std::size_t t = tailStart; t < n; ++t) {
        if (cumPtr[t] > bestEndScore) {
            bestEndScore = cumPtr[t];
            bestEnd = t;
        }
    }

    std::vector<int> beatFrames;
    beatFrames.reserve(static_cast<std::size_t>(static_cast<double>(n) / defaultPeriodHops) + 16);
    int cur = static_cast<int>(bestEnd);
    while (cur >= 0) {
        beatFrames.push_back(cur);
        cur = backPtr[cur];
    }
    std::reverse(beatFrames.begin(), beatFrames.end());

    std::vector<double> beatMs;
    beatMs.reserve(beatFrames.size());
    for (int f : beatFrames) {
        double refined = static_cast<double>(f);
        if (f > 0 && f + 1 < static_cast<int>(n)) {
            const double y0 = static_cast<double>(scorePtr[f - 1]);
            const double y1 = static_cast<double>(scorePtr[f]);
            const double y2 = static_cast<double>(scorePtr[f + 1]);
            const double denom = y0 - 2.0 * y1 + y2;
            if (y1 >= y0 && y1 >= y2 && denom < -1e-9) {
                refined += std::clamp(0.5 * (y0 - y2) / denom, -0.5, 0.5);
            }
        }
        beatMs.push_back(refined * hopMs);
    }
    return beatMs;
}

/// Partition tracked beats into clean piecewise-constant timing segments for variable-BPM tracks,
/// aligning long constant plateaus to the 8th-note metrical grid.
std::vector<BeatSegment> buildPiecewiseSegments(const std::vector<double>& beatMs, std::span<const float> env,
                                                double hopMs, double defaultBeatLenMs) {
    std::vector<BeatSegment> segments;
    if (beatMs.size() < 2) {
        return segments;
    }

    auto fitLinear = [&](std::size_t lo, std::size_t hi) -> std::pair<double, double> {
        const std::size_t count = hi - lo;
        if (count < 2) {
            return {beatMs[lo], defaultBeatLenMs};
        }
        double sumK = 0.0;
        double sumT = 0.0;
        double sumKK = 0.0;
        double sumKT = 0.0;
        for (std::size_t i = 0; i < count; ++i) {
            const double k = static_cast<double>(i);
            const double t = beatMs[lo + i];
            sumK += k;
            sumT += t;
            sumKK += k * k;
            sumKT += k * t;
        }
        const double denom = static_cast<double>(count) * sumKK - sumK * sumK;
        if (std::abs(denom) < 1e-9) {
            return {beatMs[lo], defaultBeatLenMs};
        }
        const double slope = (static_cast<double>(count) * sumKT - sumK * sumT) / denom;
        const double intercept = (sumT - slope * sumK) / static_cast<double>(count);
        return {std::max(0.0, intercept), std::clamp(slope, 60000.0 / kMaxBpm, 60000.0 / kMinBpm)};
    };

    auto finalizeSegment = [&](std::size_t lo, std::size_t hi) -> BeatSegment {
        auto [t0, B] = fitLinear(lo, hi);
        // For steady plateaus (>= 16 beats), snap phase via metrical comb inside [startMs, endMs]
        // so even plateaus inside variable-BPM tracks avoid syncopated off-grid phase drift.
        if (hi - lo >= 16 && !env.empty()) {
            const double startMs = beatMs[lo];
            const double endMs = beatMs[hi - 1];
            double bestP = t0;
            double bestScore = -1.0;
            for (double dp = -B * 0.5; dp <= B * 0.5; dp += 2.0) {
                const double cand = t0 + dp;
                const double s = evaluateCombRange(env, startMs, endMs, cand, B, hopMs) +
                                 0.45 * evaluateCombRange(env, startMs, endMs, cand + B * 0.5, B, hopMs);
                if (s > bestScore) {
                    bestScore = s;
                    bestP = cand;
                }
            }
            while (bestP < startMs - B * 0.5) {
                bestP += B;
            }
            while (bestP > startMs + B * 0.5) {
                bestP -= B;
            }
            t0 = std::max(0.0, bestP);
        }
        return {t0, B, 4};
    };

    constexpr std::size_t kMinSegBeats = 4;
    std::size_t segStart = 0;
    auto [segT0, segB] = fitLinear(0, std::min(beatMs.size(), std::size_t{8}));

    int consecutiveDrift = 0;
    for (std::size_t i = kMinSegBeats; i < beatMs.size(); ++i) {
        const double expected = segT0 + static_cast<double>(i - segStart) * segB;
        const double err = std::abs(beatMs[i] - expected);
        const double localIv = beatMs[i] - beatMs[i - 1];
        const double relIvDiff = std::abs(localIv - segB) / std::max(1.0, segB);

        if (err > 26.0 || relIvDiff > 0.045) {
            ++consecutiveDrift;
        } else {
            consecutiveDrift = 0;
        }

        if (consecutiveDrift >= 3 && (i - segStart) >= kMinSegBeats + 2) {
            const std::size_t cut = i - 2;
            segments.push_back(finalizeSegment(segStart, cut));
            segStart = cut;
            const std::size_t fitEnd = std::min(beatMs.size(), segStart + 6);
            auto [nextT0, nextB] = fitLinear(segStart, fitEnd);
            segT0 = nextT0;
            segB = nextB;
            consecutiveDrift = 0;
        } else if ((i - segStart) <= 32 && ((i - segStart) % 4) == 0) {
            auto [updT0, updB] = fitLinear(segStart, i + 1);
            segT0 = updT0;
            segB = updB;
        }
    }

    segments.push_back(finalizeSegment(segStart, beatMs.size()));
    return segments;
}

/// Detects and solves discrete step-change multi-BPM songs (e.g. 105 <-> 155 BPM in `Positive Parade`)
/// even when the two tempos sit near a 3:2 or 4:3 ratio, by using phase-locked comb peak-to-mean
/// contrast + zero-mean autocovariance + 1 s Viterbi section labeling + joint per-mode BPM polish +
/// density-invariant change-point boundary refinement. Returns empty vector on constant-BPM tracks.
std::vector<BeatSegment> solveDiscreteMultiTempo(std::span<const float> env, std::span<const float> kickEnv,
                                                 bool hasKick, std::span<const float> phaseEnv,
                                                 std::span<const double> rawPrefix, double globalMeanRaw,
                                                 double hopMs, double initBeatLengthMs, double globalBpm,
                                                 std::span<const double> winEnergyRatio,
                                                 std::size_t winFrames, std::size_t stepFrames) {
    const std::size_t n = env.size();
    const std::size_t numWin = winEnergyRatio.size();
    if (numWin < 6 || n < winFrames || hopMs <= 0.0) {
        return {};
    }

    auto combP2mRange = [&](std::span<const float> e, double startMs, double endMs, double periodMs,
                            int steps) -> double {
        if (e.empty() || periodMs <= 0.0 || endMs <= startMs + periodMs) {
            return 0.0;
        }
        double bestV = 0.0;
        double sumV = 0.0;
        for (int s = 0; s < steps; ++s) {
            const double off = (static_cast<double>(s) / static_cast<double>(steps)) * periodMs;
            const double v = evaluateCombRange(e, startMs, endMs, off, periodMs, hopMs);
            sumV += v;
            bestV = std::max(bestV, v);
        }
        return bestV / std::max(1e-9, sumV / static_cast<double>(steps));
    };

    auto combP2mSlice = [&](std::span<const float> sl, double periodMs, int steps) -> double {
        if (sl.empty() || periodMs <= 0.0) {
            return 0.0;
        }
        const double spanMs = static_cast<double>(sl.size() - 1) * hopMs;
        return combP2mRange(sl, 0.0, spanMs, periodMs, steps);
    };

    auto isExactOctave = [](double a, double b) -> bool {
        const double r = a / std::max(1e-6, b);
        return std::abs(r - 0.5) < 0.045 || std::abs(r - 2.0) < 0.065;
    };

    // Pass 1: Scan sliding windows for sustained regions where `globalBpm` loses phase-locked comb
    // contrast (`gP2m < 2.25`) while a coherent alternate tempo locks tightly (`lP2m >= 2.35`,
    // `lP2m >= 1.52 * gP2m`). Skips FFT work completely whenever `gP2m >= 2.30`.
    std::vector<double> shiftBpm(numWin, 0.0);
    std::vector<double> shiftP2m(numWin, 0.0);
    const std::size_t minL =
        std::max<std::size_t>(4, static_cast<std::size_t>(std::floor((60000.0 / 225.0) / hopMs)));
    const std::size_t maxL =
        std::min<std::size_t>(winFrames / 3, static_cast<std::size_t>(std::ceil((60000.0 / 75.0) / hopMs)));
    const std::size_t maxAcL = std::min(winFrames / 2, maxL * 2 + 4);

    for (std::size_t w = 0; w < numWin; ++w) {
        if (winEnergyRatio[w] < 0.35) {
            continue;
        }
        const std::size_t start = w * stepFrames;
        if (start + winFrames > n) {
            break;
        }
        const auto fSlice = env.subspan(start, winFrames);
        const double gP2m = combP2mSlice(fSlice, initBeatLengthMs, 24);
        if (gP2m >= 2.30) {
            continue;
        }

        const auto kSlice = hasKick ? kickEnv.subspan(start, winFrames) : std::span<const float>{};
        const std::vector<double> zmF = computeAutocorrelationFft(fSlice, maxAcL, /*subtractMean=*/true);
        const std::vector<double> zmK = hasKick
                                            ? computeAutocorrelationFft(kSlice, maxAcL, /*subtractMean=*/true)
                                            : std::vector<double>{};
        double maxF = 1e-12;
        double maxK = 1e-12;
        for (std::size_t l = minL; l <= maxL; ++l) {
            maxF = std::max(maxF, zmF[l]);
            if (hasKick) {
                maxK = std::max(maxK, zmK[l]);
            }
        }
        std::vector<double> zm(maxAcL + 1, 0.0);
        for (std::size_t l = 0; l <= maxAcL; ++l) {
            const double nf = zmF[l] / maxF;
            zm[l] = (hasKick && maxK > 1e-9) ? (0.55 * nf + 0.45 * (zmK[l] / maxK)) : nf;
        }

        double bestLocalBpm = globalBpm;
        double bestLocalP2m = gP2m;
        double bestScore = gP2m;
        for (std::size_t l = minL + 1; l + 1 <= maxL; ++l) {
            if (zm[l] < zm[l - 1] || zm[l] < zm[l + 1] || zm[l] < 0.35) {
                continue;
            }
            const double d = zm[l - 1] - 2.0 * zm[l] + zm[l + 1];
            double rLag =
                d < -1e-12
                    ? (static_cast<double>(l) + std::clamp(0.5 * (zm[l - 1] - zm[l + 1]) / d, -0.5, 0.5))
                    : static_cast<double>(l);
            const std::size_t l2 = static_cast<std::size_t>(std::llround(rLag * 2.0));
            if (l2 > 2 && l2 + 2 <= maxAcL) {
                std::size_t p2 = l2;
                for (std::size_t k = l2 - 2; k <= l2 + 2; ++k) {
                    if (zm[k] > zm[p2]) {
                        p2 = k;
                    }
                }
                if (zm[p2] > zm[l] * 0.45) {
                    const double d2 = zm[p2 - 1] - 2.0 * zm[p2] + zm[p2 + 1];
                    const double r2 = d2 < -1e-12
                                          ? (static_cast<double>(p2) +
                                             std::clamp(0.5 * (zm[p2 - 1] - zm[p2 + 1]) / d2, -0.5, 0.5))
                                          : static_cast<double>(p2);
                    rLag = r2 * 0.5;
                }
            }
            const double pMs = rLag * hopMs;
            const double bpm = 60000.0 / pMs;
            if (std::abs(bpm - globalBpm) / std::max(1.0, globalBpm) <= 0.05 ||
                isExactOctave(bpm, globalBpm)) {
                continue;
            }
            const double p2m = combP2mSlice(fSlice, pMs, 24);
            const double pref = (bpm >= 85.0 && bpm <= 190.0) ? 1.06 : 0.96;
            if (p2m * pref > bestScore) {
                bestScore = p2m * pref;
                bestLocalP2m = p2m;
                bestLocalBpm = bpm;
            }
        }

        // Fold double-time > 195 BPM down to natural quarter-note tempo when the half-tempo locks cleanly.
        if (bestLocalBpm > 195.0 && bestLocalBpm * 0.5 >= 80.0 &&
            !isExactOctave(bestLocalBpm * 0.5, globalBpm)) {
            const double halfP2m = combP2mSlice(fSlice, 60000.0 / (bestLocalBpm * 0.5), 24);
            if (halfP2m >= bestLocalP2m * 0.88) {
                bestLocalBpm *= 0.5;
                bestLocalP2m = halfP2m;
            }
        } else if (bestLocalBpm < 95.0 && bestLocalBpm * 2.0 <= 190.0 &&
                   !isExactOctave(bestLocalBpm * 2.0, globalBpm)) {
            const double dblP2m = combP2mSlice(fSlice, 60000.0 / (bestLocalBpm * 2.0), 24);
            if (dblP2m >= bestLocalP2m * 0.94) {
                bestLocalBpm *= 2.0;
                bestLocalP2m = dblP2m;
            }
        }

        if (gP2m < 2.25 && bestLocalP2m >= 2.35 && bestLocalP2m >= gP2m * 1.52 &&
            std::abs(bestLocalBpm - globalBpm) / std::max(1.0, globalBpm) > 0.05 &&
            !isExactOctave(bestLocalBpm, globalBpm)) {
            shiftBpm[w] = bestLocalBpm;
            shiftP2m[w] = bestLocalP2m;
        }
    }

    // Pass 2: Cluster coherent shifted windows into confirmed alternate tempo modes (tight +-3.2% band
    // prevents scattered rubato outliers from smearing a clean step-change tempo).
    struct TempoCluster {
        double sumWeightedBpm = 0.0;
        double sumWeight = 0.0;
        std::vector<std::size_t> winIndices;
        double meanBpm() const { return sumWeight > 1e-9 ? (sumWeightedBpm / sumWeight) : 0.0; }
    };
    std::vector<TempoCluster> clusters;
    for (std::size_t w = 0; w < numWin; ++w) {
        if (shiftBpm[w] <= 0.0) {
            continue;
        }
        double b = shiftBpm[w];
        std::size_t matchIdx = clusters.size();
        for (std::size_t c = 0; c < clusters.size(); ++c) {
            const double cb = clusters[c].meanBpm();
            if (std::abs(b - cb) / std::max(1.0, cb) < 0.032) {
                matchIdx = c;
                break;
            }
            if (std::abs(b * 0.5 - cb) / std::max(1.0, cb) < 0.032) {
                b *= 0.5;
                matchIdx = c;
                break;
            }
            if (std::abs(b * 2.0 - cb) / std::max(1.0, cb) < 0.032) {
                b *= 2.0;
                matchIdx = c;
                break;
            }
        }
        if (matchIdx == clusters.size()) {
            clusters.push_back({});
        }
        clusters[matchIdx].sumWeightedBpm += b * shiftP2m[w];
        clusters[matchIdx].sumWeight += shiftP2m[w];
        clusters[matchIdx].winIndices.push_back(w);
    }

    std::vector<double> modes{globalBpm};
    // Sort clusters by total evidence descending so strongest alternate tempos come first.
    std::sort(clusters.begin(), clusters.end(),
              [](const TempoCluster& a, const TempoCluster& b) { return a.sumWeight > b.sumWeight; });

    for (const TempoCluster& cl : clusters) {
        if (modes.size() >= 4) {
            break;
        }
        if (cl.winIndices.size() < 4) {
            continue;
        }
        int maxRun = 0;
        int curRun = 0;
        int runsGe3 = 0;
        std::size_t prevW = cl.winIndices.front();
        for (std::size_t idx = 0; idx < cl.winIndices.size(); ++idx) {
            const std::size_t w = cl.winIndices[idx];
            if (idx == 0) {
                curRun = 1;
            } else if (w <= prevW + 2) {
                // Allow a 1-window noisy transient bridge inside an otherwise contiguous section.
                ++curRun;
            } else {
                if (curRun >= 3) {
                    ++runsGe3;
                }
                curRun = 1;
            }
            maxRun = std::max(maxRun, curRun);
            prevW = w;
        }
        if (curRun >= 3) {
            ++runsGe3;
        }
        if (maxRun >= 4 || (runsGe3 >= 2 && cl.winIndices.size() >= 6)) {
            double candBpm = cl.meanBpm();
            if (candBpm > 195.0 && candBpm * 0.5 >= 80.0 && !isExactOctave(candBpm * 0.5, globalBpm)) {
                candBpm *= 0.5;
            }
            modes.push_back(candBpm);
        }
    }

    if (modes.size() < 2) {
        return {};
    }

    // Pass 3: 1-second resolution Viterbi section labeling across all discovered tempo modes.
    const double totalMs = static_cast<double>(n - 1) * hopMs;
    const std::size_t numSteps = static_cast<std::size_t>(std::max(1.0, std::floor(totalMs / 1000.0)));
    const std::size_t numModes = modes.size();
    std::vector<double> modePeriods(numModes, 500.0);
    for (std::size_t m = 0; m < numModes; ++m) {
        modePeriods[m] = 60000.0 / modes[m];
    }

    std::vector<std::vector<double>> dp(numSteps, std::vector<double>(numModes, -1e18));
    std::vector<std::vector<std::size_t>> back(numSteps, std::vector<std::size_t>(numModes, 0));
    constexpr double kSwitchPenalty = 4.0;

    for (std::size_t k = 0; k < numSteps; ++k) {
        const double centerMs = (static_cast<double>(k) + 0.5) * 1000.0;
        const double wLo = std::max(0.0, centerMs - 3000.0);
        const double wHi = std::min(totalMs, centerMs + 3000.0);
        const std::size_t fLo = static_cast<std::size_t>(std::floor(wLo / hopMs));
        const std::size_t fHi = std::min(n - 1, static_cast<std::size_t>(std::ceil(wHi / hopMs)));
        const double localEr = (rawPrefix[fHi + 1] - rawPrefix[fLo]) /
                               (std::max<std::size_t>(1, fHi - fLo + 1) * std::max(1e-9, globalMeanRaw));

        for (std::size_t m = 0; m < numModes; ++m) {
            double score = combP2mRange(env, wLo, wHi, modePeriods[m], 24);
            if (m == 0 && localEr < 0.35) {
                score += 0.25;
            }
            if (k == 0) {
                dp[0][m] = score;
                back[0][m] = m;
            } else {
                double bestPrev = -1e18;
                std::size_t bestP = m;
                for (std::size_t p = 0; p < numModes; ++p) {
                    const double cand = dp[k - 1][p] - (p == m ? 0.0 : kSwitchPenalty);
                    if (cand > bestPrev) {
                        bestPrev = cand;
                        bestP = p;
                    }
                }
                dp[k][m] = bestPrev + score;
                back[k][m] = bestP;
            }
        }
    }

    std::vector<std::size_t> statePath(numSteps, 0);
    std::size_t bestLast = 0;
    for (std::size_t m = 1; m < numModes; ++m) {
        if (dp[numSteps - 1][m] > dp[numSteps - 1][bestLast]) {
            bestLast = m;
        }
    }
    statePath[numSteps - 1] = bestLast;
    for (std::size_t k = numSteps - 1; k > 0; --k) {
        statePath[k - 1] = back[k][statePath[k]];
    }

    struct RawSection {
        double startMs = 0.0;
        double endMs = 0.0;
        std::size_t mode = 0;
        double periodMs = 500.0;
        double phaseMs = 0.0;
    };
    auto collapseSections = [&](const std::vector<std::size_t>& path) {
        std::vector<RawSection> secs;
        std::size_t sStart = 0;
        for (std::size_t k = 1; k <= path.size(); ++k) {
            if (k == path.size() || path[k] != path[sStart]) {
                secs.push_back({static_cast<double>(sStart) * 1000.0,
                                (k == path.size()) ? totalMs : static_cast<double>(k) * 1000.0, path[sStart],
                                modePeriods[path[sStart]], 0.0});
                sStart = k;
            }
        }
        return secs;
    };

    std::vector<RawSection> sections = collapseSections(statePath);
    // Merge any tiny artifact section shorter than 6 s into its stronger neighbor.
    bool merged = true;
    while (merged && sections.size() > 1) {
        merged = false;
        for (std::size_t i = 0; i < sections.size(); ++i) {
            if (sections[i].endMs - sections[i].startMs < 6000.0) {
                if (i == 0) {
                    sections[1].startMs = sections[0].startMs;
                    sections.erase(sections.begin());
                } else if (i + 1 == sections.size()) {
                    sections[i - 1].endMs = sections[i].endMs;
                    sections.pop_back();
                } else {
                    const double leftLen = sections[i - 1].endMs - sections[i - 1].startMs;
                    const double rightLen = sections[i + 1].endMs - sections[i + 1].startMs;
                    if (leftLen >= rightLen) {
                        sections[i - 1].endMs = sections[i].endMs;
                    } else {
                        sections[i + 1].startMs = sections[i].startMs;
                    }
                    sections.erase(sections.begin() + static_cast<std::ptrdiff_t>(i));
                }
                // Re-coalesce identical adjacent modes.
                for (std::size_t j = 0; j + 1 < sections.size();) {
                    if (sections[j].mode == sections[j + 1].mode) {
                        sections[j].endMs = sections[j + 1].endMs;
                        sections.erase(sections.begin() + static_cast<std::ptrdiff_t>(j + 1));
                    } else {
                        ++j;
                    }
                }
                merged = true;
                break;
            }
        }
    }

    if (sections.size() < 2) {
        return {};
    }

    // Pass 4a: Joint per-mode sub-millisecond period polish (independent optimal phase per section so
    // phase resets across tempo switches never degrade BPM accuracy).
    auto metricalCombRange = [&](double sLo, double sHi, double phaseMs, double periodMs) -> double {
        const double onBeat = evaluateCombRange(phaseEnv, sLo, sHi, phaseMs, periodMs, hopMs);
        const double halfBeat = evaluateCombRange(
            phaseEnv, sLo, sHi, wrapOffset(phaseMs + periodMs * 0.5, periodMs), periodMs, hopMs);
        return onBeat + 0.42 * halfBeat;
    };

    auto bestPhaseForRange = [&](double sLo, double sHi, double periodMs,
                                 int steps) -> std::pair<double, double> {
        double bestM = -1.0;
        double sumM = 0.0;
        double bestP = 0.0;
        for (int s = 0; s < steps; ++s) {
            const double p = (static_cast<double>(s) / static_cast<double>(steps)) * periodMs;
            const double m = metricalCombRange(sLo, sHi, p, periodMs);
            sumM += m;
            if (m > bestM) {
                bestM = m;
                bestP = p;
            }
        }
        const double meanM = sumM / static_cast<double>(std::max(1, steps));
        return {bestP, meanM > 1e-9 ? (bestM / meanM) : 0.0};
    };

    auto scoreModePeriod = [&](std::size_t m, double candB, int phaseSteps) -> double {
        double weightedP2m = 0.0;
        double totalDur = 0.0;
        for (const RawSection& sec : sections) {
            if (sec.mode != m) {
                continue;
            }
            const double trim = std::min(1500.0, (sec.endMs - sec.startMs) * 0.15);
            const double sLo = sec.startMs + (sec.startMs > 1.0 ? trim : 0.0);
            const double sHi = sec.endMs - (sec.endMs + 1.0 < totalMs ? trim : 0.0);
            const double dur = std::max(1000.0, sHi - sLo);
            const auto [_, p2m] = bestPhaseForRange(sLo, sHi, candB, phaseSteps);
            weightedP2m += p2m * dur;
            totalDur += dur;
        }
        return totalDur > 1e-9 ? (weightedP2m / totalDur) : 0.0;
    };

    for (std::size_t m = 0; m < numModes; ++m) {
        bool used = false;
        for (const RawSection& sec : sections) {
            if (sec.mode == m) {
                used = true;
                break;
            }
        }
        if (!used) {
            continue;
        }
        double bestB = modePeriods[m];
        double bestSc = scoreModePeriod(m, bestB, 48);
        for (double dB = -10.0; dB <= 10.0; dB += 0.5) {
            const double cB = modePeriods[m] + dB;
            if (cB < 60000.0 / kMaxBpm || cB > 60000.0 / kMinBpm) {
                continue;
            }
            const double sc = scoreModePeriod(m, cB, 48);
            if (sc > bestSc) {
                bestSc = sc;
                bestB = cB;
            }
        }
        const double medBase = bestB;
        for (double dB = -0.5; dB <= 0.5; dB += 0.05) {
            const double cB = medBase + dB;
            const double sc = scoreModePeriod(m, cB, 64);
            if (sc > bestSc) {
                bestSc = sc;
                bestB = cB;
            }
        }
        const double fineBase = bestB;
        for (double dB = -0.05; dB <= 0.05; dB += 0.005) {
            const double cB = fineBase + dB;
            const double sc = scoreModePeriod(m, cB, 72);
            if (sc > bestSc) {
                bestSc = sc;
                bestB = cB;
            }
        }
        modePeriods[m] = bestB;
    }

    auto lockSectionPhase = [&](RawSection& sec, double trimMs) {
        sec.periodMs = modePeriods[sec.mode];
        const double sLo = sec.startMs + (sec.startMs > 1.0 ? trimMs : 0.0);
        const double sHi = sec.endMs - (sec.endMs + 1.0 < totalMs ? trimMs : 0.0);
        const int steps = std::max(32, static_cast<int>(std::ceil(sec.periodMs / 4.0)));
        const auto [coarseP, _] = bestPhaseForRange(sLo, sHi, sec.periodMs, steps);
        double bestP = coarseP;
        double bestM = evaluateCombRange(phaseEnv, sLo, sHi, coarseP, sec.periodMs, hopMs);
        for (double d = -5.0; d <= 5.0; d += 0.5) {
            const double p = wrapOffset(coarseP + d, sec.periodMs);
            const double m = evaluateCombRange(phaseEnv, sLo, sHi, p, sec.periodMs, hopMs);
            if (m > bestM) {
                bestM = m;
                bestP = p;
            }
        }
        sec.phaseMs = bestP;
    };

    for (RawSection& sec : sections) {
        lockSectionPhase(sec, std::min(1500.0, (sec.endMs - sec.startMs) * 0.15));
    }

    // Use locally whitened full-band `env` (without `energyGate`) and beat-minus-offbeat contrast
    // for change-point scoring: quiet breakdowns/pickups right before a tempo change retain full
    // rhythmic visibility, and silent gaps score 0 on both sides so neither section steals beats
    // across a breakdown.
    auto hitAtEnv = [&](double tMs) -> double {
        const double idx = tMs / hopMs;
        return 0.25 * sampleLinear(env, idx - 0.5) + 0.50 * sampleLinear(env, idx) +
               0.25 * sampleLinear(env, idx + 0.5);
    };

    auto beatContrast = [&](double tMs, double periodMs) -> double {
        const double on = hitAtEnv(tMs);
        const double off = 0.5 * (hitAtEnv(tMs - periodMs * 0.25) + hitAtEnv(tMs + periodMs * 0.25));
        return on - off;
    };

    auto sectionContrastSpan = [&](double sLo, double sHi, double phaseMs, double periodMs) -> double {
        double sumC = 0.0;
        int cnt = 0;
        double t = phaseMs + std::ceil(std::max(0.0, sLo - phaseMs) / periodMs) * periodMs;
        for (; t <= sHi; t += periodMs) {
            sumC += beatContrast(t, periodMs);
            ++cnt;
        }
        const double meanC = cnt > 0 ? (sumC / static_cast<double>(cnt)) : 1.0;
        return std::max(0.20, meanC);
    };

    // Pass 4b: Silence-neutral, amplitude-normalized, density-invariant change-point refinement
    // between every adjacent section pair.
    for (std::size_t j = 0; j + 1 < sections.size(); ++j) {
        RawSection& left = sections[j];
        RawSection& right = sections[j + 1];
        const double coarseCut = left.endMs;
        const double winLo = std::max(left.startMs, coarseCut - 5000.0);
        const double winHi = std::min(right.endMs, coarseCut + 5000.0);
        const double searchLo = std::max(left.startMs + 3000.0, coarseCut - 4000.0);
        const double searchHi = std::min(right.endMs - 3000.0, coarseCut + 4000.0);
        if (searchHi <= searchLo + 200.0) {
            continue;
        }
        const double leftSpan = sectionContrastSpan(
            left.startMs, std::max(left.startMs + 2000.0, coarseCut - 2000.0), left.phaseMs, left.periodMs);
        const double rightSpan = sectionContrastSpan(std::min(right.endMs - 2000.0, coarseCut + 2000.0),
                                                     right.endMs, right.phaseMs, right.periodMs);

        double bestCut = coarseCut;
        double bestObj = -1e18;
        for (double tCut = searchLo; tCut <= searchHi; tCut += 100.0) {
            double obj = 0.0;
            double tA =
                left.phaseMs + std::ceil(std::max(0.0, winLo - left.phaseMs) / left.periodMs) * left.periodMs;
            for (; tA < tCut; tA += left.periodMs) {
                const double z = std::clamp(beatContrast(tA, left.periodMs) / leftSpan, -0.75, 1.5);
                obj += z * left.periodMs;
            }
            double tB = right.phaseMs +
                        std::ceil(std::max(0.0, tCut - right.phaseMs) / right.periodMs) * right.periodMs;
            for (; tB <= winHi; tB += right.periodMs) {
                const double z = std::clamp(beatContrast(tB, right.periodMs) / rightSpan, -0.75, 1.5);
                obj += z * right.periodMs;
            }
            if (obj > bestObj) {
                bestObj = obj;
                bestCut = tCut;
            }
        }
        left.endMs = bestCut;
        right.startMs = bestCut;
    }

    // Re-lock each section's exact phase on its final boundary-refined span, then snap discrete
    // BPM transitions onto zero-delay beat or half-beat boundaries of the preceding section when
    // beat continuity holds (eliminating per-section phase drift and 180-deg half-beat flips on
    // multi-tempo tracks like Positive Parade 105 <-> 155 BPM).
    std::vector<BeatSegment> out;
    out.reserve(sections.size());
    std::vector<bool> continuousWithPrev(sections.size(), false);

    for (std::size_t j = 0; j < sections.size(); ++j) {
        lockSectionPhase(sections[j], std::min(400.0, (sections[j].endMs - sections[j].startMs) * 0.05));
        const double b = std::clamp(sections[j].periodMs, 60000.0 / kMaxBpm, 60000.0 / kMinBpm);
        if (j == 0) {
            out.push_back({sections[j].phaseMs, b, 4});
            continue;
        }

        const BeatSegment& prevSeg = out.back();
        const double tPrev = prevSeg.timeMs;
        const double bPrev = prevSeg.beatLengthMs;
        const double halfPrev = bPrev * 0.5;
        const double sLo =
            sections[j].startMs + std::min(400.0, (sections[j].endMs - sections[j].startMs) * 0.05);
        const double sHi =
            sections[j].endMs - std::min(400.0, (sections[j].endMs - sections[j].startMs) * 0.05);

        auto smoothComb = [&](double pMs) {
            return 0.25 * evaluateCombRange(phaseEnv, sLo, sHi, wrapOffset(pMs - hopMs, b), b, hopMs) +
                   0.50 * evaluateCombRange(phaseEnv, sLo, sHi, pMs, b, hopMs) +
                   0.25 * evaluateCombRange(phaseEnv, sLo, sHi, wrapOffset(pMs + hopMs, b), b, hopMs);
        };
        const double refEnv = std::max(1e-6, smoothComb(sections[j].phaseMs));
        auto sectionCombAt = [&](double pMs) -> double {
            return smoothComb(pMs) / refEnv;
        };

        const double unconstrainedScore = sectionCombAt(sections[j].phaseMs);
        // Snap strictly to the nearest zero-delay beat/half-beat boundary around Pass 4b's
        // change-point cut (within +-1.5 beats of the preceding section) so near-rational tempo
        // ratios (like 105:155 ~= 2:3) can never slide the BPM change 2-7 beats early/late as a
        // phase vernier.
        const double maxSnapRadiusMs = std::max(600.0, bPrev * 1.5);
        const double searchLo = std::max(tPrev + bPrev, sections[j].startMs - maxSnapRadiusMs);
        const double searchHi = std::min(sections[j].endMs - 2000.0, sections[j].startMs + maxSnapRadiusMs);
        const double winLo = std::max(tPrev, sections[j].startMs - 4500.0);
        const double winHi = std::min(sections[j].endMs, sections[j].startMs + 4500.0);
        const double leftSpan = sectionContrastSpan(
            sections[j - 1].startMs, std::max(sections[j - 1].startMs + 2000.0, sections[j].startMs - 1500.0),
            wrapOffset(tPrev, bPrev), bPrev);
        const double rightSpan =
            sectionContrastSpan(std::min(sections[j].endMs - 2000.0, sections[j].startMs + 1500.0),
                                sections[j].endMs, sections[j].phaseMs, b);

        double bestContT = -1.0;
        double bestContSecScore = -1.0;
        double bestContObj = -1e18;
        const double maxPhaseTolMs = std::min(30.0, b * 0.08);
        if (searchHi > searchLo + halfPrev && unconstrainedScore > 1e-9) {
            const auto mMin = static_cast<std::int64_t>(std::ceil((searchLo - tPrev) / halfPrev));
            const auto mMax = static_cast<std::int64_t>(std::floor((searchHi - tPrev) / halfPrev));
            for (std::int64_t m = mMin; m <= mMax; ++m) {
                const double tCand = tPrev + static_cast<double>(m) * halfPrev;
                const double pCand = wrapOffset(tCand, b);
                double phaseDiff = std::fmod(pCand - sections[j].phaseMs, b);
                if (phaseDiff > b * 0.5) {
                    phaseDiff -= b;
                }
                if (phaseDiff < -b * 0.5) {
                    phaseDiff += b;
                }
                const double secSc = sectionCombAt(pCand);
                const bool nearLocked = std::abs(phaseDiff) <= maxPhaseTolMs && secSc >= 0.65;
                const bool nearHalfBeat =
                    !nearLocked && std::abs(std::abs(phaseDiff) - b * 0.5) <= maxPhaseTolMs && secSc >= 0.85;
                if (!nearLocked && !nearHalfBeat) {
                    continue;
                }
                double cutObj = 0.0;
                double tA = tPrev + std::ceil(std::max(0.0, winLo - tPrev) / bPrev) * bPrev;
                for (; tA < tCand - 1.0; tA += bPrev) {
                    const double z = std::clamp(beatContrast(tA, bPrev) / leftSpan, -0.75, 1.5);
                    cutObj += z * bPrev;
                }
                for (double tB = tCand; tB <= winHi; tB += b) {
                    const double z = std::clamp(beatContrast(tB, b) / rightSpan, -0.75, 1.5);
                    cutObj += z * b;
                }
                const double beatBonus = (m % 8 == 0) ? 1.020 : ((m % 2 == 0) ? 1.010 : 1.0);
                const double normCut = cutObj / std::max(1.0, winHi - winLo);
                const double distPenalty =
                    std::abs(tCand - sections[j].startMs) / std::max(1.0, maxSnapRadiusMs);
                const double totalObj = normCut * 2.50 + beatBonus * 0.25 - distPenalty * 0.12;
                if (totalObj > bestContObj) {
                    bestContObj = totalObj;
                    bestContT = tCand;
                    bestContSecScore = secSc;
                }
            }
        }

        if (bestContT > tPrev + b * 0.5 && bestContSecScore >= 0.65) {
            sections[j - 1].endMs = bestContT;
            sections[j].startMs = bestContT;
            sections[j].phaseMs = wrapOffset(bestContT, b);
            out.push_back({bestContT, b, 4});
            continuousWithPrev[j] = true;
        } else {
            const double snapped =
                sections[j].phaseMs +
                std::ceil(std::max(0.0, sections[j].startMs - sections[j].phaseMs) / b) * b;
            if (snapped > out.back().timeMs + b * 0.5) {
                out.push_back({snapped, b, 4});
            }
        }
    }

    // Joint global micro-phase polish across a fully continuous chain: shifts all linked segments
    // together by a single tiny delta in [-24, +24] ms so loud choruses and verses agree on the
    // exact downbeat without breaking zero-delay beat/half-beat continuity between segments.
    bool allContinuous = out.size() >= 2;
    for (std::size_t j = 1; j < out.size() && j < continuousWithPrev.size(); ++j) {
        if (!continuousWithPrev[j]) {
            allContinuous = false;
            break;
        }
    }
    if (allContinuous) {
        auto evalChainAtDelta = [&](double deltaMs) -> double {
            double total = 0.0;
            for (std::size_t j = 0; j < out.size(); ++j) {
                const double sLo = std::max(0.0, out[j].timeMs + deltaMs);
                const double sHi =
                    (j + 1 < out.size()) ? std::max(sLo + 1.0, out[j + 1].timeMs + deltaMs) : totalMs;
                const double lenSec = std::max(0.0, (sHi - sLo) * 0.001);
                if (lenSec < 2.0) {
                    continue;
                }
                const double p = wrapOffset(out[j].timeMs + deltaMs, out[j].beatLengthMs);
                const double sc = evaluateCombRange(phaseEnv, sLo, sHi, p, out[j].beatLengthMs, hopMs);
                total += sc * lenSec;
            }
            return total;
        };
        double bestDelta = 0.0;
        double bestChainScore = evalChainAtDelta(0.0);
        for (double d = -24.0; d <= 24.0; d += 1.0) {
            if (out.front().timeMs + d < 0.0) {
                continue;
            }
            const double sc = evalChainAtDelta(d);
            if (sc > bestChainScore) {
                bestChainScore = sc;
                bestDelta = d;
            }
        }
        const double fineCenter = bestDelta;
        for (double d = fineCenter - 1.5; d <= fineCenter + 1.5; d += 0.25) {
            if (out.front().timeMs + d < 0.0) {
                continue;
            }
            const double sc = evalChainAtDelta(d);
            if (sc > bestChainScore) {
                bestChainScore = sc;
                bestDelta = d;
            }
        }
        if (std::abs(bestDelta) > 0.1) {
            for (BeatSegment& seg : out) {
                seg.timeMs += bestDelta;
            }
        }
    }
    return out;
}

BeatGrid estimateBeatGridInternal(std::span<const float> fullRaw, std::span<const float> kickRaw,
                                  std::span<const float> lowEnergy, double hopMs, double hintBpm = 0.0) {
    BeatGrid grid;
    if (hopMs <= 0.0 || fullRaw.size() < 200) {
        return grid;
    }

    const std::size_t n = fullRaw.size();
    const bool hasLowEnergy = (lowEnergy.size() == n);
    std::vector<float> env;
    if (!whitenEnvelope(fullRaw, hopMs, env)) {
        return grid;
    }
    std::vector<float> kickEnv;
    const bool hasKick = (kickRaw.size() == n) && whitenEnvelope(kickRaw, hopMs, kickEnv);
    const std::span<const float> kickSpan =
        hasKick ? std::span<const float>(kickEnv) : std::span<const float>{};

    double globalMeanRaw = 0.0;
    std::vector<double> rawPrefix(n + 1, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        const double v = static_cast<double>(fullRaw[i]);
        globalMeanRaw += v;
        rawPrefix[i + 1] = rawPrefix[i] + v;
    }
    globalMeanRaw = std::max(1e-9, globalMeanRaw / static_cast<double>(n));

    // Weight the global tempo estimation envelopes by smooth local energy so quiet ambient or
    // orchestral prologues (e.g. a 40 s symphonic intro before a 200 BPM metal chorus) cannot
    // drown out the dominant main body of the song in global autocorrelation.
    std::vector<float> globalEnv(n, 0.0f);
    std::vector<float> globalKickEnv;
    if (hasKick) {
        globalKickEnv.resize(n, 0.0f);
    }
    const std::size_t gateHalf =
        static_cast<std::size_t>(std::max(10, static_cast<int>(std::llround(1000.0 / hopMs))));
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t lo = i > gateHalf ? i - gateHalf : 0;
        const std::size_t hi = std::min(n - 1, i + gateHalf);
        const double localMean = (rawPrefix[hi + 1] - rawPrefix[lo]) / static_cast<double>(hi - lo + 1);
        const double energyWeight = std::clamp(0.25 + 0.75 * (localMean / globalMeanRaw), 0.25, 1.0);
        globalEnv[i] = static_cast<float>(static_cast<double>(env[i]) * energyWeight);
        if (hasKick) {
            globalKickEnv[i] = static_cast<float>(static_cast<double>(kickEnv[i]) * energyWeight);
        }
    }
    const std::span<const float> globalKickSpan =
        hasKick ? std::span<const float>(globalKickEnv) : std::span<const float>{};

    // 1. Global dominant tempo estimate (dual-channel kick + full with 2:1 & 3:2 resolution + 8-bar polish).
    const TempoEstimate globalEst =
        estimateTempoFromSlices(globalEnv, globalKickSpan, hopMs, /*refineMultiBar=*/true);
    const double initBeatLengthMs = globalEst.beatLengthMs;
    const double globalBpm = 60000.0 / initBeatLengthMs;

    // 2. Sliding-window local tempogram (10 s windows, 2.5 s hop) to detect true variable-BPM songs
    //    (e.g. 180 -> 132 -> 180 BPM or continuous accelerandos) without getting fooled by quiet
    //    ambient intros or brief vocal breakdowns on constant-BPM tracks.
    const std::size_t winFrames =
        static_cast<std::size_t>(std::max(300, static_cast<int>(std::llround(10000.0 / hopMs))));
    const std::size_t stepFrames =
        static_cast<std::size_t>(std::max(100, static_cast<int>(std::llround(2500.0 / hopMs))));

    auto isHarmonicAlias = [](double a, double b) -> bool {
        const double r = a / std::max(1e-6, b);
        for (double target : {0.5, 2.0 / 3.0, 4.0 / 3.0, 1.5, 2.0}) {
            const double tol = (target == 4.0 / 3.0) ? 0.042 : (target > 1.0 ? 0.065 : 0.035);
            if (std::abs(r - target) < tol) {
                return true;
            }
        }
        return false;
    };

    std::vector<double> winCenterFrame;
    std::vector<double> winBpm;
    std::vector<double> winClarity;
    std::vector<double> winRefRatio;
    std::vector<double> winEnergyRatio;
    if (n >= winFrames + stepFrames * 2) {
        for (std::size_t start = 0; start + winFrames <= n; start += stepFrames) {
            const auto fSlice = std::span<const float>(env).subspan(start, winFrames);
            const auto kSlice = hasKick ? std::span<const float>(kickEnv).subspan(start, winFrames)
                                        : std::span<const float>{};
            const TempoEstimate wEst =
                estimateTempoFromSlices(fSlice, kSlice, hopMs, /*refineMultiBar=*/false,
                                        /*refBeatLengthMs=*/initBeatLengthMs);
            double bpm = 60000.0 / wEst.beatLengthMs;
            if (bpm < globalBpm * 0.62 && bpm * 2.0 <= kMaxBpm &&
                std::abs(bpm * 2.0 - globalBpm) / globalBpm < 0.08) {
                bpm *= 2.0;
            } else if (bpm > globalBpm * 1.60 && bpm * 0.5 >= kMinBpm &&
                       std::abs(bpm * 0.5 - globalBpm) / globalBpm < 0.08) {
                bpm *= 0.5;
            }
            double sumRaw = 0.0;
            for (std::size_t i = start; i < start + winFrames; ++i) {
                sumRaw += static_cast<double>(fullRaw[i]);
            }
            const double energyRatio = (sumRaw / static_cast<double>(winFrames)) / globalMeanRaw;

            winCenterFrame.push_back(static_cast<double>(start) + static_cast<double>(winFrames) * 0.5);
            winBpm.push_back(bpm);
            winClarity.push_back(wEst.clarity);
            winRefRatio.push_back(wEst.refRatio);
            winEnergyRatio.push_back(energyRatio);
        }
    }

    // Detect genuine sustained tempo shift: >= 7 consecutive loud, high-clarity, tempo-coherent
    // windows (~25 s) where the global tempo fails (`refRatio < 0.56`) and the local tempo is
    // not a 2:1, 3:2, or 4:3 metrical alias of globalBpm. Once a coherent shifted section is
    // established (`shiftedRun >= 2`), allow high-energy high-clarity continuation windows
    // (`er >= 0.90`, `clarity >= 2.65`, `refRatio < 0.78`) to bridge brief harmonic overlap
    // without breaking the run. Rejects 10-15 s breakdowns on constant-BPM tracks while reliably
    // catching multi-section variable-BPM tracks like Deity Mode.
    bool isVariableBpm = false;
    int shiftedRun = 0;
    double prevShiftedBpm = 0.0;
    for (std::size_t w = 0; w < winBpm.size(); ++w) {
        const double relDiff = std::abs(winBpm[w] - globalBpm) / std::max(1.0, globalBpm);
        const bool nonAliasShift = relDiff > 0.050 && !isHarmonicAlias(winBpm[w], globalBpm);
        const bool strongNonGlobal =
            nonAliasShift && winEnergyRatio[w] >= 0.38 && winClarity[w] >= 1.95 && winRefRatio[w] < 0.56;
        const bool coherentBridge =
            nonAliasShift && shiftedRun >= 2 &&
            std::abs(winBpm[w] - prevShiftedBpm) / std::max(1.0, prevShiftedBpm) < 0.04 &&
            winEnergyRatio[w] >= 0.90 && winClarity[w] >= 2.65 && winRefRatio[w] < 0.78;
        if (strongNonGlobal || coherentBridge) {
            if (shiftedRun == 0 ||
                std::abs(winBpm[w] - prevShiftedBpm) / std::max(1.0, prevShiftedBpm) < 0.08) {
                ++shiftedRun;
            } else {
                shiftedRun = 1;
            }
            prevShiftedBpm = winBpm[w];
            if (shiftedRun >= 7) {
                isVariableBpm = true;
                break;
            }
        } else {
            shiftedRun = 0;
        }
    }

    // Build denoised local tempo trajectory for variable-BPM tracks: verify globalBpm fit via
    // phase-locked comb peak-to-mean (`gP2m`) so low-clarity breakdowns inside a shifted section
    // (e.g. Deity Mode 3:02-3:18 inside the 132 BPM section) hold or interpolate cleanly across
    // neighbors instead of snapping back to globalBpm due to raw-AC DC floor. Then rescue 2:3
    // triplet drops during accelerandos and apply a 5-window median filter.
    std::vector<double> smoothBpm = winBpm;
    if (isVariableBpm && winBpm.size() >= 3) {
        auto winCombP2mAt = [&](std::size_t w, double periodMs) -> double {
            const std::size_t start = w * stepFrames;
            if (start + winFrames > n || periodMs <= 0.0) {
                return 0.0;
            }
            const auto sl = std::span<const float>(env).subspan(start, winFrames);
            double bestV = 0.0;
            double sumV = 0.0;
            constexpr int kSteps = 24;
            for (int s = 0; s < kSteps; ++s) {
                const double off = (static_cast<double>(s) / static_cast<double>(kSteps)) * periodMs;
                const double v = evaluateComb(sl, off, periodMs, hopMs);
                sumV += v;
                bestV = std::max(bestV, v);
            }
            return bestV / std::max(1e-9, sumV / static_cast<double>(kSteps));
        };

        const std::size_t nw = winBpm.size();
        std::vector<double> cleaned(nw, globalBpm);
        std::vector<double> gP2mCache(nw, 0.0);
        std::vector<int> state(nw, 0); // 0 = uncertain, 1 = confident global, 2 = confident local

        for (std::size_t w = 0; w < nw; ++w) {
            const double gP2m = winCombP2mAt(w, initBeatLengthMs);
            gP2mCache[w] = gP2m;
            const double relDiff = std::abs(winBpm[w] - globalBpm) / std::max(1.0, globalBpm);
            const bool alias = isHarmonicAlias(winBpm[w], globalBpm);
            if (winEnergyRatio[w] < 0.20 ||
                (gP2m >= 2.25 && (winRefRatio[w] >= 0.62 || alias || relDiff <= 0.05))) {
                cleaned[w] = globalBpm;
                state[w] = 1;
            } else if (winEnergyRatio[w] >= 0.30 && winClarity[w] >= 1.65 && gP2m < 2.25 && !alias) {
                cleaned[w] = winBpm[w];
                state[w] = 2;
            } else if (alias && gP2m >= 1.90) {
                cleaned[w] = globalBpm;
                state[w] = 1;
            } else {
                state[w] = 0;
            }
        }

        // Fill uncertain low-clarity windows using comb-verified neighbor hold or linear interpolation.
        for (std::size_t w = 0; w < nw; ++w) {
            if (state[w] != 0) {
                continue;
            }
            int leftIdx = -1;
            for (int k = static_cast<int>(w) - 1; k >= 0; --k) {
                if (state[static_cast<std::size_t>(k)] != 0) {
                    leftIdx = k;
                    break;
                }
            }
            int rightIdx = -1;
            for (std::size_t k = w + 1; k < nw; ++k) {
                if (state[k] != 0) {
                    rightIdx = static_cast<int>(k);
                    break;
                }
            }
            const double gP2m = std::max(1.0, gP2mCache[w]);
            bool held = false;
            if (leftIdx >= 0) {
                const double bL = cleaned[static_cast<std::size_t>(leftIdx)];
                if (std::abs(bL - globalBpm) / std::max(1.0, globalBpm) > 0.05 &&
                    winCombP2mAt(w, 60000.0 / bL) >= gP2m * 1.25) {
                    cleaned[w] = bL;
                    held = true;
                }
            }
            if (!held && rightIdx >= 0) {
                const double bR = cleaned[static_cast<std::size_t>(rightIdx)];
                if (std::abs(bR - globalBpm) / std::max(1.0, globalBpm) > 0.05 &&
                    winCombP2mAt(w, 60000.0 / bR) >= gP2m * 1.25) {
                    cleaned[w] = bR;
                    held = true;
                }
            }
            if (!held) {
                if (leftIdx >= 0 && rightIdx >= 0) {
                    const double u = static_cast<double>(static_cast<int>(w) - leftIdx) /
                                     static_cast<double>(rightIdx - leftIdx);
                    cleaned[w] = cleaned[static_cast<std::size_t>(leftIdx)] * (1.0 - u) +
                                 cleaned[static_cast<std::size_t>(rightIdx)] * u;
                } else if (leftIdx >= 0) {
                    cleaned[w] = cleaned[static_cast<std::size_t>(leftIdx)];
                } else if (rightIdx >= 0) {
                    cleaned[w] = cleaned[static_cast<std::size_t>(rightIdx)];
                } else {
                    cleaned[w] = globalBpm;
                }
            }
        }

        // Rescue 2:3 triplet drops sandwiched inside an accelerando/ritardando (e.g. 111.7 BPM between
        // 157.5 and 180.0 BPM where 1.5 * 111.7 = 167.6 BPM lies directly on the ramp).
        for (std::size_t w = 1; w + 1 < nw; ++w) {
            const double b = cleaned[w];
            if (b * 1.5 > kMaxBpm) {
                continue;
            }
            double bL = b;
            for (int k = static_cast<int>(w) - 1; k >= 0; --k) {
                if (std::abs(cleaned[static_cast<std::size_t>(k)] - b) / std::max(1.0, b) > 0.08) {
                    bL = cleaned[static_cast<std::size_t>(k)];
                    break;
                }
            }
            double bR = b;
            for (std::size_t k = w + 1; k < nw; ++k) {
                if (std::abs(cleaned[k] - b) / std::max(1.0, b) > 0.08) {
                    bR = cleaned[k];
                    break;
                }
            }
            const double loAnchor = std::min(bL, bR);
            const double hiAnchor = std::max(bL, bR);
            const double promoted = b * 1.5;
            if (loAnchor > b * 1.14 && hiAnchor > b * 1.35 && promoted >= loAnchor * 0.94 &&
                promoted <= hiAnchor * 1.06) {
                cleaned[w] = promoted;
            }
        }

        smoothBpm = cleaned;
        for (std::size_t w = 0; w < nw; ++w) {
            const std::size_t lo = w >= 2 ? w - 2 : 0;
            const std::size_t hi = std::min(nw - 1, w + 2);
            std::array<double, 5> vals{};
            std::size_t cnt = 0;
            for (std::size_t k = lo; k <= hi; ++k) {
                vals[cnt++] = cleaned[k];
            }
            std::sort(vals.begin(), vals.begin() + static_cast<std::ptrdiff_t>(cnt));
            smoothBpm[w] = vals[cnt / 2];
        }
    }

    // 3. Build smoothed unit-RMS onset score for Ellis DP and an energy-weighted dual-channel
    //    phase envelope (`phaseEnv`) so phase locking anchors onto loud chorus drum transients
    //    rather than quiet rubato piano intros or off-beat hi-hats.
    std::vector<float> phaseEnv(n, 0.0f);
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t lo = i > gateHalf ? i - gateHalf : 0;
        const std::size_t hi = std::min(n - 1, i + gateHalf);
        const double localMean = (rawPrefix[hi + 1] - rawPrefix[lo]) / static_cast<double>(hi - lo + 1);
        const double energyGate = 0.20 + 0.80 * std::clamp(localMean / globalMeanRaw, 0.0, 2.0);
        const float fused = hasKick ? (0.56f * env[i] + 0.44f * kickEnv[i]) : env[i];
        phaseEnv[i] = static_cast<float>(static_cast<double>(fused) * energyGate);
    }

    std::vector<float> localScore(n, 0.0f);
    double scoreSq = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const float prev = i > 0 ? env[i - 1] : 0.0f;
        const float next = (i + 1 < n) ? env[i + 1] : 0.0f;
        const float s = 0.20f * prev + 0.60f * env[i] + 0.20f * next;
        localScore[i] = s;
        scoreSq += static_cast<double>(s) * static_cast<double>(s);
    }
    const double scoreRms = std::sqrt(scoreSq / static_cast<double>(n));
    if (scoreRms > 1e-9) {
        const float invRms = static_cast<float>(1.0 / scoreRms);
        for (float& s : localScore) {
            s *= invRms;
        }
    }

    // 3.5. Soft BPM hint prior (e.g. authoritative NetEase Music Wiki BPM such as 63 BPM slow
    //      ballads or 113 BPM mixes that pure-audio estimation can double or shatter into piecewise
    //      segments): refine within +-1.5% on the real audio onset envelope and lock ONLY when the
    //      audio confirms genuine rhythmic structure at the hinted tempo (peakToMean >= 1.12).
    if (std::isfinite(hintBpm) && hintBpm >= kMinHintBpm && hintBpm <= kMaxBpm) {
        const double hintPeriodMs = 60000.0 / hintBpm;
        const double totalMs = static_cast<double>(n - 1) * hopMs;
        auto metricalHintComb = [&](double phaseMs, double periodMs) -> double {
            const double onBeat = evaluateComb(phaseEnv, phaseMs, periodMs, hopMs);
            const double halfBeat =
                evaluateComb(phaseEnv, wrapOffset(phaseMs + periodMs * 0.5, periodMs), periodMs, hopMs);
            return onBeat + 0.42 * halfBeat;
        };

        double bestB = hintPeriodMs;
        double bestP = 0.0;
        double bestRatio = 0.0;
        const double spanB = hintPeriodMs * 0.015;
        const double stepB = std::max(0.20, hintPeriodMs * 0.0025);
        for (double candB = hintPeriodMs - spanB; candB <= hintPeriodMs + spanB + 1e-6; candB += stepB) {
            if (candB < 60000.0 / kMaxBpm || candB > 60000.0 / kMinHintBpm) {
                continue;
            }
            double bestM = -1.0;
            double sumM = 0.0;
            double localBestP = 0.0;
            const int steps = std::max(32, static_cast<int>(std::ceil(candB / 4.0)));
            for (int s = 0; s < steps; ++s) {
                const double p = (static_cast<double>(s) * candB) / static_cast<double>(steps);
                const double m = metricalHintComb(p, candB);
                sumM += m;
                if (m > bestM) {
                    bestM = m;
                    localBestP = p;
                }
            }
            const double meanM = sumM / static_cast<double>(steps);
            const double ratio = meanM > 1e-9 ? (bestM / meanM) : 0.0;
            if (ratio > bestRatio) {
                bestRatio = ratio;
                bestB = candB;
                bestP = localBestP;
            }
        }

        if (bestRatio >= 1.12) {
            // Fine 0.02 ms + ultra-fine 0.005 ms period/phase polish
            double bestFineM = metricalHintComb(bestP, bestB);
            const double baseB = bestB;
            const double baseP = bestP;
            for (double dB = -stepB; dB <= stepB; dB += 0.05) {
                const double candB = baseB + dB;
                for (double dP = -6.0; dP <= 6.0; dP += 1.0) {
                    const double p = wrapOffset(baseP + dP, candB);
                    const double m = metricalHintComb(p, candB);
                    if (m > bestFineM) {
                        bestFineM = m;
                        bestB = candB;
                        bestP = p;
                    }
                }
            }
            const double ultraB = bestB;
            const double ultraP = bestP;
            for (double dB = -0.05; dB <= 0.05; dB += 0.005) {
                const double candB = ultraB + dB;
                for (double dP = -2.0; dP <= 2.0; dP += 0.5) {
                    const double p = wrapOffset(ultraP + dP, candB);
                    const double m = metricalHintComb(p, candB);
                    if (m > bestFineM) {
                        bestFineM = m;
                        bestB = candB;
                        bestP = p;
                    }
                }
            }

            // Full-period phase re-scan + 180-deg low-end kick verification + +-10 ms micro-polish
            double bestPhase = bestP;
            double bestCoarse = -1.0;
            const int rescanSteps = std::max(48, static_cast<int>(std::ceil(bestB / 3.0)));
            for (int s = 0; s < rescanSteps; ++s) {
                const double candPhase = (static_cast<double>(s) * bestB) / static_cast<double>(rescanSteps);
                const double m = metricalHintComb(candPhase, bestB);
                if (m > bestCoarse) {
                    bestCoarse = m;
                    bestPhase = candPhase;
                }
            }
            if (hasLowEnergy && totalMs >= 30000.0 && bestB >= 200.0) {
                const double antiPhase = wrapOffset(bestPhase + bestB * 0.5, bestB);
                const double env0 = evaluateComb(env, bestPhase, bestB, hopMs);
                const double env1 = evaluateComb(env, antiPhase, bestB, hopMs);
                if (env1 >= env0 * 0.48) {
                    auto evalLowPostRange = [&](double pMs, double loMs, double hiMs) -> double {
                        double sum = 0.0;
                        int cnt = 0;
                        const double start = pMs + std::ceil(std::max(0.0, loMs - pMs) / bestB) * bestB;
                        for (double t = start; t + 50.0 < hiMs; t += bestB) {
                            sum += (sampleLinear(lowEnergy, (t + 15.0) / hopMs) +
                                    sampleLinear(lowEnergy, (t + 30.0) / hopMs) +
                                    sampleLinear(lowEnergy, (t + 45.0) / hopMs)) /
                                   3.0;
                            ++cnt;
                        }
                        return cnt > 0 ? (sum / static_cast<double>(cnt)) : 0.0;
                    };
                    auto evalLowRise = [&](double pMs) -> double {
                        double sum = 0.0;
                        int cnt = 0;
                        for (double t = pMs + bestB; t + 50.0 < totalMs; t += bestB) {
                            const double pre = 0.5 * (sampleLinear(lowEnergy, (t - 30.0) / hopMs) +
                                                      sampleLinear(lowEnergy, (t - 15.0) / hopMs));
                            const double post = (sampleLinear(lowEnergy, (t + 15.0) / hopMs) +
                                                 sampleLinear(lowEnergy, (t + 30.0) / hopMs) +
                                                 sampleLinear(lowEnergy, (t + 45.0) / hopMs)) /
                                                3.0;
                            sum += std::max(0.0, post - pre);
                            ++cnt;
                        }
                        return cnt > 0 ? (sum / static_cast<double>(cnt)) : 0.0;
                    };
                    const double low0 = evalLowPostRange(bestPhase, 0.0, totalMs);
                    const double low1 = evalLowPostRange(antiPhase, 0.0, totalMs);
                    if (low0 > 1e-7 && low1 >= low0 * 1.25) {
                        int win0 = 0;
                        int win1 = 0;
                        for (double s = 0.0; s + 15000.0 <= totalMs; s += 15000.0) {
                            if (evalLowPostRange(antiPhase, s, s + 15000.0) >
                                evalLowPostRange(bestPhase, s, s + 15000.0)) {
                                ++win1;
                            } else {
                                ++win0;
                            }
                        }
                        const int totalWins = win0 + win1;
                        const double winRatio =
                            totalWins > 0 ? static_cast<double>(win1) / static_cast<double>(totalWins) : 0.0;
                        const bool edmFlip =
                            (env1 >= env0 * 0.72) && (low1 >= low0 * 1.28) && (winRatio >= 0.70);
                        bool snareFlip = false;
                        if (!edmFlip && winRatio >= 0.75) {
                            const double rise0 = evalLowRise(bestPhase);
                            const double rise1 = evalLowRise(antiPhase);
                            snareFlip = (rise0 > 1e-7 && rise1 >= rise0 * 2.60);
                        }
                        if (edmFlip || snareFlip) {
                            bestPhase = antiPhase;
                        }
                    }
                }
            }
            {
                const double anchor = bestPhase;
                double bestEnvVal = evaluateComb(env, anchor, bestB, hopMs);
                for (double delta = -10.0; delta <= 10.0; delta += 0.5) {
                    const double cPh = wrapOffset(anchor + delta, bestB);
                    const double v = evaluateComb(env, cPh, bestB, hopMs);
                    if (v > bestEnvVal) {
                        bestEnvVal = v;
                        bestPhase = cPh;
                    }
                }
            }
            grid.offsetMs = bestPhase;
            grid.beatLengthMs = std::clamp(bestB, 60000.0 / kMaxBpm, 60000.0 / kMinHintBpm);
            grid.segments.push_back({grid.offsetMs, grid.beatLengthMs, 4});
            grid.confidence = std::clamp((bestRatio - 1.05) / 1.8, 0.25, 1.0);
            return grid;
        }
    }

    // 4a. Variable-BPM path:
    //     First check discrete step-change multi-tempo songs (e.g. 105 <-> 155 BPM in Positive Parade)
    //     via phase-locked comb contrast + Viterbi segmentation, which produces razor-sharp chart-grade
    //     timing points even across 3:2 / 4:3 tempo ratios. Otherwise, if `isVariableBpm` triggered on
    //     continuous ramps or rapid switches (e.g. Deity Mode), run time-varying Ellis DP.
    if (!isVariableBpm && winEnergyRatio.size() >= 6) {
        std::vector<BeatSegment> discreteSegs =
            solveDiscreteMultiTempo(env, kickSpan, hasKick, phaseEnv, rawPrefix, globalMeanRaw, hopMs,
                                    initBeatLengthMs, globalBpm, winEnergyRatio, winFrames, stepFrames);
        if (discreteSegs.size() >= 2) {
            grid.segments = std::move(discreteSegs);
            grid.offsetMs = grid.segments.front().timeMs;
            grid.beatLengthMs = grid.segments.front().beatLengthMs;
            // Average on-beat comb contrast across all sections for an honest confidence score.
            double sumP2m = 0.0;
            const double totalMs = static_cast<double>(n - 1) * hopMs;
            for (std::size_t s = 0; s < grid.segments.size(); ++s) {
                const double sLo = grid.segments[s].timeMs;
                const double sHi = (s + 1 < grid.segments.size()) ? grid.segments[s + 1].timeMs : totalMs;
                const double b = grid.segments[s].beatLengthMs;
                const double onHit = evaluateCombRange(env, sLo, sHi, sLo, b, hopMs);
                double avgHit = 0.0;
                constexpr int kSamples = 16;
                for (int k = 0; k < kSamples; ++k) {
                    const double ph = (static_cast<double>(k) / static_cast<double>(kSamples)) * b;
                    avgHit += evaluateCombRange(env, sLo, sHi, ph, b, hopMs);
                }
                sumP2m += onHit / std::max(1e-9, avgHit / static_cast<double>(kSamples));
            }
            const double meanP2m = sumP2m / static_cast<double>(grid.segments.size());
            grid.confidence = std::clamp((meanP2m - 1.15) / 2.0, 0.0, 1.0);
            return grid;
        }
    }

    if (isVariableBpm && smoothBpm.size() >= 3) {
        std::vector<double> localPeriodHops(n, initBeatLengthMs / hopMs);
        std::size_t wIdx = 0;
        for (std::size_t t = 0; t < n; ++t) {
            const double ft = static_cast<double>(t);
            while (wIdx + 1 < winCenterFrame.size() && winCenterFrame[wIdx + 1] < ft) {
                ++wIdx;
            }
            double bpmAtT = smoothBpm[wIdx];
            if (wIdx + 1 < winCenterFrame.size() && ft > winCenterFrame[wIdx]) {
                const double span = winCenterFrame[wIdx + 1] - winCenterFrame[wIdx];
                const double u = span > 1e-6 ? std::clamp((ft - winCenterFrame[wIdx]) / span, 0.0, 1.0) : 0.0;
                bpmAtT = smoothBpm[wIdx] * (1.0 - u) + smoothBpm[wIdx + 1] * u;
            }
            localPeriodHops[t] = (60000.0 / std::clamp(bpmAtT, kMinBpm, kMaxBpm)) / hopMs;
        }

        const std::vector<double> beatMs =
            trackBeatsDp(localScore, initBeatLengthMs / hopMs, localPeriodHops, /*tightness=*/75.0, hopMs);
        grid.segments = buildPiecewiseSegments(beatMs, phaseEnv, hopMs, initBeatLengthMs);
        if (!grid.segments.empty()) {
            grid.offsetMs = grid.segments.front().timeMs;
            grid.beatLengthMs = grid.segments.front().beatLengthMs;
            double avgHit = 0.0;
            for (double tMs : beatMs) {
                avgHit += sampleLinear(localScore, tMs / hopMs);
            }
            if (!beatMs.empty()) {
                avgHit /= static_cast<double>(beatMs.size());
            }
            grid.confidence = std::clamp((avgHit - 0.50) / 1.5, 0.0, 1.0);
            return grid;
        }
    }

    // 4b. Steady-tempo path: constant-period Ellis DP + IRLS regression + joint global metrical lock!
    const std::vector<double> beatMs =
        trackBeatsDp(localScore, initBeatLengthMs / hopMs, {}, /*tightness=*/100.0, hopMs);

    double finalBeatLengthMs = initBeatLengthMs;
    double finalOffsetMs = 0.0;
    bool usedPiecewise = false;

    std::vector<double> beatScores;
    beatScores.reserve(beatMs.size());
    double totalDpScore = 0.0;
    for (double tMs : beatMs) {
        const double sc = sampleLinear(localScore, tMs / hopMs);
        beatScores.push_back(sc);
        totalDpScore += sc;
    }

    double anchorThreshold = 0.0;
    if (!beatScores.empty()) {
        std::vector<double> sortedScores = beatScores;
        const std::size_t p40 = (sortedScores.size() * 2) / 5;
        std::nth_element(sortedScores.begin(), sortedScores.begin() + p40, sortedScores.end());
        anchorThreshold = sortedScores[p40];
    }

    struct AnchorBeat {
        double tMs = 0.0;
        double score = 0.0;
    };
    std::vector<AnchorBeat> anchors;
    anchors.reserve(beatMs.size());
    for (std::size_t i = 0; i < beatMs.size(); ++i) {
        if (beatScores[i] >= anchorThreshold && beatScores[i] > 0.1) {
            anchors.push_back({beatMs[i], beatScores[i]});
        }
    }

    if (anchors.size() >= 6) {
        std::size_t refIdx = anchors.size() / 2;
        double refBest = -1.0;
        const std::size_t searchLo = anchors.size() / 4;
        const std::size_t searchHi = (anchors.size() * 3) / 4;
        for (std::size_t i = searchLo; i <= searchHi && i < anchors.size(); ++i) {
            if (anchors[i].score > refBest) {
                refBest = anchors[i].score;
                refIdx = i;
            }
        }
        const double refT = anchors[refIdx].tMs;

        double fitT0 = refT;
        double fitB = initBeatLengthMs;
        for (int iter = 0; iter < 4; ++iter) {
            double sw = 0.0;
            double swk = 0.0;
            double swt = 0.0;
            double swkk = 0.0;
            double swkt = 0.0;
            for (const AnchorBeat& a : anchors) {
                const double k = std::round((a.tMs - fitT0) / fitB);
                const double resid = std::abs(a.tMs - (fitT0 + k * fitB));
                constexpr double kHuberDeltaMs = 18.0;
                const double huber = resid <= kHuberDeltaMs ? 1.0 : (kHuberDeltaMs / resid);
                const double w = huber * std::min(3.0, std::max(0.25, a.score));
                sw += w;
                swk += w * k;
                swt += w * a.tMs;
                swkk += w * k * k;
                swkt += w * k * a.tMs;
            }
            const double denom = sw * swkk - swk * swk;
            if (std::abs(denom) < 1e-9) {
                break;
            }
            const double nextB = (sw * swkt - swk * swt) / denom;
            const double nextT0 = (swt - nextB * swk) / sw;
            if (nextB >= 60000.0 / kMaxBpm && nextB <= 60000.0 / kMinBpm) {
                fitB = nextB;
                fitT0 = nextT0;
            }
        }

        std::size_t inliers = 0;
        for (const AnchorBeat& a : anchors) {
            const double k = std::round((a.tMs - fitT0) / fitB);
            if (std::abs(a.tMs - (fitT0 + k * fitB)) <= 26.0) {
                ++inliers;
            }
        }
        const double inlierFrac = static_cast<double>(inliers) / static_cast<double>(anchors.size());

        const double candOffset = wrapOffset(fitT0, fitB);
        double totalGridScore = 0.0;
        const double totalMs = static_cast<double>(n - 1) * hopMs;
        for (double tMs = candOffset; tMs <= totalMs; tMs += fitB) {
            totalGridScore += sampleLinear(localScore, tMs / hopMs);
        }
        const double energyRatio = totalDpScore > 1e-9 ? (totalGridScore / totalDpScore) : 0.0;

        auto metricalCombFor = [&](double phaseMs, double periodMs) -> double {
            const double onBeat = evaluateComb(phaseEnv, phaseMs, periodMs, hopMs);
            const double halfBeat =
                evaluateComb(phaseEnv, wrapOffset(phaseMs + periodMs * 0.5, periodMs), periodMs, hopMs);
            return onBeat + 0.42 * halfBeat;
        };

        auto bestGlobalGrid = [&](double centerB) {
            struct Candidate {
                double period = 500.0;
                double phase = 0.0;
                double peakToMean = 0.0;
            };
            Candidate best{centerB, candOffset, 0.0};
            for (double dB = -0.80; dB <= 0.80; dB += 0.10) {
                const double candB = centerB + dB;
                if (candB < 60000.0 / kMaxBpm || candB > 60000.0 / kMinBpm) {
                    continue;
                }
                double bestM = -1.0;
                double sumM = 0.0;
                double bestP = 0.0;
                const int steps = std::max(1, static_cast<int>(std::ceil(candB / 4.0)));
                for (int s = 0; s < steps; ++s) {
                    const double p = (static_cast<double>(s) * candB) / static_cast<double>(steps);
                    const double m = metricalCombFor(p, candB);
                    sumM += m;
                    if (m > bestM) {
                        bestM = m;
                        bestP = p;
                    }
                }
                const double meanM = sumM / static_cast<double>(steps);
                const double ratio = meanM > 1e-9 ? (bestM / meanM) : 0.0;
                if (ratio > best.peakToMean) {
                    best = {candB, bestP, ratio};
                }
            }
            const double baseB = best.period;
            const double baseP = best.phase;
            double bestFineM = metricalCombFor(baseP, baseB);
            for (double dB = -0.10; dB <= 0.10; dB += 0.02) {
                const double candB = baseB + dB;
                for (double dP = -6.0; dP <= 6.0; dP += 1.0) {
                    const double p = wrapOffset(baseP + dP, candB);
                    const double m = metricalCombFor(p, candB);
                    if (m > bestFineM) {
                        bestFineM = m;
                        best.period = candB;
                        best.phase = p;
                    }
                }
            }
            // Ultra-fine 0.005 ms period polish (~0.002 BPM) so 5-6 minute tracks keep < 5 ms drift
            // all the way through the second half.
            const double ultraBaseB = best.period;
            const double ultraBaseP = best.phase;
            for (double dB = -0.025; dB <= 0.025; dB += 0.005) {
                const double candB = ultraBaseB + dB;
                for (double dP = -2.0; dP <= 2.0; dP += 0.5) {
                    const double p = wrapOffset(ultraBaseP + dP, candB);
                    const double m = metricalCombFor(p, candB);
                    if (m > bestFineM) {
                        bestFineM = m;
                        best.period = candB;
                        best.phase = p;
                    }
                }
            }
            return best;
        };

        auto globalCand = bestGlobalGrid(initBeatLengthMs);
        if (std::abs(fitB - initBeatLengthMs) > 0.60) {
            const auto altCand = bestGlobalGrid(fitB);
            if (altCand.peakToMean > globalCand.peakToMean) {
                globalCand = altCand;
            }
        }

        // Because the sliding-window tempogram already verified `!isVariableBpm`, keep a single
        // rock-solid constant grid unless global periodicity genuinely failed (prevents orchestral
        // intros/breakdowns on constant-BPM songs from shattering into 70-110 jittery segments).
        if (inlierFrac >= 0.35 || energyRatio >= 0.72 || globalCand.peakToMean >= 1.22) {
            finalBeatLengthMs = globalCand.period;
            // Full-period phase re-scan at the locked sub-millisecond `finalBeatLengthMs`: fine
            // period polish can shift phase over a 4-minute song by > 100 ms, so re-scanning [0, P)
            // prevents trapping `bestPhase` on the opposite half-beat (e.g. `DEEP BLUE SONG`).
            double bestPhase = globalCand.phase;
            double bestCoarse = -1.0;
            const int rescanSteps = std::max(32, static_cast<int>(std::ceil(finalBeatLengthMs / 3.0)));
            for (int s = 0; s < rescanSteps; ++s) {
                const double candPhase =
                    (static_cast<double>(s) * finalBeatLengthMs) / static_cast<double>(rescanSteps);
                const double m = metricalCombFor(candPhase, finalBeatLengthMs);
                if (m > bestCoarse) {
                    bestCoarse = m;
                    bestPhase = candPhase;
                }
            }
            const double coarseCenter = bestPhase;
            double bestFine = -1.0;
            for (double delta = -3.0; delta <= 3.0; delta += 0.5) {
                const double candPhase = wrapOffset(coarseCenter + delta, finalBeatLengthMs);
                const double m = metricalCombFor(candPhase, finalBeatLengthMs);
                if (m > bestFine) {
                    bestFine = m;
                    bestPhase = candPhase;
                }
            }

            // Anti-phase majority verification (`bestPhase` vs `bestPhase + P/2`): guards against a
            // brief loud off-beat bass drop boosted by `energyGate` flipping the whole song 180 deg
            // onto the upbeat (e.g. `WATER(Feat.Miku)`). Only flip when un-whitened `fullRaw`,
            // whitened `env`, AND 15 s window majority votes all agree on the opposite half-beat.
            if (totalMs >= 45000.0) {
                const double antiPhase = wrapOffset(bestPhase + finalBeatLengthMs * 0.5, finalBeatLengthMs);
                const double raw0 = evaluateComb(fullRaw, bestPhase, finalBeatLengthMs, hopMs);
                const double raw1 = evaluateComb(fullRaw, antiPhase, finalBeatLengthMs, hopMs);
                const double env0 = evaluateComb(env, bestPhase, finalBeatLengthMs, hopMs);
                const double env1 = evaluateComb(env, antiPhase, finalBeatLengthMs, hopMs);
                if (raw1 > raw0 && env1 > env0) {
                    int wRaw0 = 0;
                    int wRaw1 = 0;
                    int wEnv0 = 0;
                    int wEnv1 = 0;
                    for (double s = 0.0; s + 15000.0 <= totalMs; s += 15000.0) {
                        if (evaluateCombRange(fullRaw, s, s + 15000.0, bestPhase, finalBeatLengthMs, hopMs) >=
                            evaluateCombRange(fullRaw, s, s + 15000.0, antiPhase, finalBeatLengthMs, hopMs)) {
                            ++wRaw0;
                        } else {
                            ++wRaw1;
                        }
                        if (evaluateCombRange(env, s, s + 15000.0, bestPhase, finalBeatLengthMs, hopMs) >=
                            evaluateCombRange(env, s, s + 15000.0, antiPhase, finalBeatLengthMs, hopMs)) {
                            ++wEnv0;
                        } else {
                            ++wEnv1;
                        }
                    }
                    if (wRaw1 > wRaw0 && wEnv1 >= wEnv0) {
                        double refinedAnti = antiPhase;
                        double bestAntiVal = -1.0;
                        for (double delta = -4.0; delta <= 4.0; delta += 0.5) {
                            const double cPh = wrapOffset(antiPhase + delta, finalBeatLengthMs);
                            const double v = evaluateComb(env, cPh, finalBeatLengthMs, hopMs) +
                                             0.5 * evaluateComb(fullRaw, cPh, finalBeatLengthMs, hopMs);
                            if (v > bestAntiVal) {
                                bestAntiVal = v;
                                refinedAnti = cPh;
                            }
                        }
                        bestPhase = refinedAnti;
                    }
                }
            }

            // Post-beat low-end kick energy verification (`bestPhase` vs `bestPhase + P/2`):
            // 1. In EDM / Hard Trance / J-Core tracks (e.g. LiFE Garden, Deconstruction Star,
            //    Voyage1969), off-beat open hi-hats trigger hundreds of high-frequency log-flux bins
            //    and can outscore the true 4-on-the-floor kick (`env1 >= 0.72 * env0`).
            // 2. In fast Rock / Speedcore / half-time folded tracks (e.g. Hatsune Miku no Shoushitsu
            //    240->120 BPM), a massive snare backbeat dominates full-band flux (`env1 ~= 0.54 * env0`)
            //    while the true kick downbeat at `antiPhase` delivers an overwhelming sub-bass attack
            //    explosion (`lowRise1 >= 2.60 * lowRise0`, e.g. 4.04x vs <= 1.93x for trance off-beat bass).
            if (hasLowEnergy && totalMs >= 30000.0 && finalBeatLengthMs >= 200.0) {
                const double antiPhase = wrapOffset(bestPhase + finalBeatLengthMs * 0.5, finalBeatLengthMs);
                const double env0 = evaluateComb(env, bestPhase, finalBeatLengthMs, hopMs);
                const double env1 = evaluateComb(env, antiPhase, finalBeatLengthMs, hopMs);
                if (env1 >= env0 * 0.48) {
                    auto evalLowPostRange = [&](double pMs, double loMs, double hiMs) -> double {
                        double sum = 0.0;
                        int cnt = 0;
                        const double start = pMs + std::ceil(std::max(0.0, loMs - pMs) / finalBeatLengthMs) *
                                                       finalBeatLengthMs;
                        for (double t = start; t + 50.0 < hiMs; t += finalBeatLengthMs) {
                            const double post = (sampleLinear(lowEnergy, (t + 15.0) / hopMs) +
                                                 sampleLinear(lowEnergy, (t + 30.0) / hopMs) +
                                                 sampleLinear(lowEnergy, (t + 45.0) / hopMs)) /
                                                3.0;
                            sum += post;
                            ++cnt;
                        }
                        return cnt > 0 ? (sum / static_cast<double>(cnt)) : 0.0;
                    };
                    auto evalLowRise = [&](double pMs) -> double {
                        double sum = 0.0;
                        int cnt = 0;
                        for (double t = pMs + finalBeatLengthMs; t + 50.0 < totalMs; t += finalBeatLengthMs) {
                            const double pre = 0.5 * (sampleLinear(lowEnergy, (t - 30.0) / hopMs) +
                                                      sampleLinear(lowEnergy, (t - 15.0) / hopMs));
                            const double post = (sampleLinear(lowEnergy, (t + 15.0) / hopMs) +
                                                 sampleLinear(lowEnergy, (t + 30.0) / hopMs) +
                                                 sampleLinear(lowEnergy, (t + 45.0) / hopMs)) /
                                                3.0;
                            sum += std::max(0.0, post - pre);
                            ++cnt;
                        }
                        return cnt > 0 ? (sum / static_cast<double>(cnt)) : 0.0;
                    };
                    const double low0 = evalLowPostRange(bestPhase, 0.0, totalMs);
                    const double low1 = evalLowPostRange(antiPhase, 0.0, totalMs);
                    if (low0 > 1e-7 && low1 >= low0 * 1.25) {
                        int win0 = 0;
                        int win1 = 0;
                        for (double s = 0.0; s + 15000.0 <= totalMs; s += 15000.0) {
                            if (evalLowPostRange(antiPhase, s, s + 15000.0) >
                                evalLowPostRange(bestPhase, s, s + 15000.0)) {
                                ++win1;
                            } else {
                                ++win0;
                            }
                        }
                        const int totalWins = win0 + win1;
                        const double winRatio =
                            totalWins > 0 ? static_cast<double>(win1) / static_cast<double>(totalWins) : 0.0;
                        const bool edmKickShadowFlip =
                            (env1 >= env0 * 0.72) && (low1 >= low0 * 1.28) && (winRatio >= 0.70);
                        bool snareBackbeatFlip = false;
                        if (!edmKickShadowFlip && winRatio >= 0.75) {
                            const double rise0 = evalLowRise(bestPhase);
                            const double rise1 = evalLowRise(antiPhase);
                            snareBackbeatFlip = (rise0 > 1e-7 && rise1 >= rise0 * 2.60);
                        }
                        if (edmKickShadowFlip || snareBackbeatFlip) {
                            double refinedAnti = antiPhase;
                            double bestAntiVal = -1.0;
                            for (double delta = -12.0; delta <= 12.0; delta += 0.5) {
                                const double cPh = wrapOffset(antiPhase + delta, finalBeatLengthMs);
                                const double v = evaluateComb(env, cPh, finalBeatLengthMs, hopMs);
                                if (v > bestAntiVal) {
                                    bestAntiVal = v;
                                    refinedAnti = cPh;
                                }
                            }
                            bestPhase = refinedAnti;
                        }
                    }
                }
            }

            // Micro-polish the locked downbeat within +-10 ms on pure full-band `env` (without
            // slow-blooming kick sub-bass or +0.42*halfBeat swing) so the beat snaps crisply onto
            // the leading percussive transient.
            {
                const double anchor = bestPhase;
                double bestEnvVal = evaluateComb(env, anchor, finalBeatLengthMs, hopMs);
                for (double delta = -10.0; delta <= 10.0; delta += 0.5) {
                    const double cPh = wrapOffset(anchor + delta, finalBeatLengthMs);
                    const double v = evaluateComb(env, cPh, finalBeatLengthMs, hopMs);
                    if (v > bestEnvVal) {
                        bestEnvVal = v;
                        bestPhase = cPh;
                    }
                }
            }

            finalOffsetMs = bestPhase;
            grid.segments.push_back({finalOffsetMs, finalBeatLengthMs, 4});

            // Constant-BPM phase-jump relock pass: some fan remixes & long multi-movement tracks
            // keep an exact constant BPM across the whole song yet shift the beat phrase offset
            // after an ambient/glitch breakdown (e.g. -47 ms after a 5 min breakdown in melting
            // candy syndrome, +163 ms in MoogCity Trance remix, -112 ms in Gengaozo).
            // Emit a clean same-BPM timing point ONLY when >= 3 consecutive 15 s high-clarity
            // windows (45+ s) all lock to the same new phase >= 35 ms away within +-14 ms.
            if (totalMs >= 90000.0 && finalBeatLengthMs >= 180.0) {
                constexpr double kWinMs = 15000.0;
                constexpr int kPhaseBins = 64;
                auto wrapSigned = [](double d, double p) {
                    double r = std::fmod(d, p);
                    if (r > p * 0.5) {
                        r -= p;
                    }
                    if (r < -p * 0.5) {
                        r += p;
                    }
                    return r;
                };
                double curPhase = finalOffsetMs;
                int shiftRun = 0;
                double candPhase = 0.0;
                double shiftStartMs = 0.0;
                std::vector<double> runPhases;
                for (double sMs = 0.0; sMs + kWinMs <= totalMs; sMs += kWinMs) {
                    double bestV = -1.0;
                    double avgV = 0.0;
                    double bestOff = curPhase;
                    for (int k = 0; k < kPhaseBins; ++k) {
                        const double off =
                            (static_cast<double>(k) / static_cast<double>(kPhaseBins)) * finalBeatLengthMs;
                        const double v =
                            evaluateCombRange(phaseEnv, sMs, sMs + kWinMs, off, finalBeatLengthMs, hopMs);
                        avgV += v;
                        if (v > bestV) {
                            bestV = v;
                            bestOff = off;
                        }
                    }
                    const double p2m = bestV / std::max(1e-9, avgV / static_cast<double>(kPhaseBins));
                    const double curV =
                        evaluateCombRange(phaseEnv, sMs, sMs + kWinMs, curPhase, finalBeatLengthMs, hopMs);
                    const double diff = wrapSigned(bestOff - curPhase, finalBeatLengthMs);
                    const bool isPureHalfBeatFlip = std::abs(std::abs(diff) - finalBeatLengthMs * 0.5) < 22.0;
                    const bool fullBandConfirmsFlip =
                        !isPureHalfBeatFlip ||
                        (evaluateCombRange(env, sMs, sMs + kWinMs, bestOff, finalBeatLengthMs, hopMs) >=
                         evaluateCombRange(env, sMs, sMs + kWinMs, curPhase, finalBeatLengthMs, hopMs) *
                             1.25);
                    if (p2m >= 2.20 && std::abs(diff) >= 35.0 && bestV >= curV * 1.35 &&
                        fullBandConfirmsFlip) {
                        if (shiftRun == 0) {
                            shiftRun = 1;
                            candPhase = bestOff;
                            shiftStartMs = sMs;
                            runPhases.clear();
                            runPhases.push_back(bestOff);
                        } else if (std::abs(wrapSigned(bestOff - candPhase, finalBeatLengthMs)) <= 14.0) {
                            ++shiftRun;
                            runPhases.push_back(bestOff);
                        } else {
                            shiftRun = 1;
                            candPhase = bestOff;
                            shiftStartMs = sMs;
                            runPhases.clear();
                            runPhases.push_back(bestOff);
                        }
                        if (shiftRun == 3 && shiftStartMs >= kWinMs) {
                            // Refine the new phase over the confirmed 45 s block and emit one
                            // clean same-BPM timing point snapped to the exact beat boundary!
                            double sumSin = 0.0;
                            double sumCos = 0.0;
                            for (double ph : runPhases) {
                                const double ang = (2.0 * std::numbers::pi * ph) / finalBeatLengthMs;
                                sumSin += std::sin(ang);
                                sumCos += std::cos(ang);
                            }
                            double meanPh =
                                (std::atan2(sumSin, sumCos) / (2.0 * std::numbers::pi)) * finalBeatLengthMs;
                            meanPh = wrapOffset(meanPh, finalBeatLengthMs);
                            double finePh = meanPh;
                            double fineV = -1.0;
                            for (double d = -6.0; d <= 6.0; d += 0.5) {
                                const double cPh = wrapOffset(meanPh + d, finalBeatLengthMs);
                                const double v = evaluateCombRange(
                                    phaseEnv, shiftStartMs, std::min(totalMs, shiftStartMs + 3.0 * kWinMs),
                                    cPh, finalBeatLengthMs, hopMs);
                                if (v > fineV) {
                                    fineV = v;
                                    finePh = cPh;
                                }
                            }
                            const double snappedTimeMs =
                                finePh + std::ceil(std::max(0.0, shiftStartMs - finePh) / finalBeatLengthMs) *
                                             finalBeatLengthMs;
                            if (snappedTimeMs > grid.segments.back().timeMs + finalBeatLengthMs) {
                                grid.segments.push_back({snappedTimeMs, finalBeatLengthMs, 4});
                                curPhase = finePh;
                            }
                            shiftRun = 0;
                            runPhases.clear();
                        }
                    } else if (p2m >= 1.80) {
                        // High-clarity window agrees with current phase -> reset candidate run.
                        shiftRun = 0;
                        runPhases.clear();
                    }
                }
            }
        } else {
            grid.segments = buildPiecewiseSegments(beatMs, phaseEnv, hopMs, initBeatLengthMs);
            if (!grid.segments.empty()) {
                usedPiecewise = true;
                finalOffsetMs = grid.segments.front().timeMs;
                finalBeatLengthMs = grid.segments.front().beatLengthMs;
            }
        }
    }

    if (grid.segments.empty()) {
        const int phaseSteps = std::max(1, static_cast<int>(std::ceil(finalBeatLengthMs)));
        double bestPhaseMs = 0.0;
        double bestComb = -1.0;
        for (int pMs = 0; pMs < phaseSteps; ++pMs) {
            const double comb = evaluateComb(phaseEnv, static_cast<double>(pMs), finalBeatLengthMs, hopMs);
            if (comb > bestComb) {
                bestComb = comb;
                bestPhaseMs = static_cast<double>(pMs);
            }
        }
        finalOffsetMs = bestPhaseMs;
        grid.segments.push_back({finalOffsetMs, finalBeatLengthMs, 4});
    }

    double confidence = 0.0;
    if (!usedPiecewise) {
        const double bestComb = evaluateComb(env, finalOffsetMs, finalBeatLengthMs, hopMs);
        double sumComb = 0.0;
        constexpr int kBaselineSamples = 24;
        for (int s = 0; s < kBaselineSamples; ++s) {
            const double p =
                (static_cast<double>(s) / static_cast<double>(kBaselineSamples)) * finalBeatLengthMs;
            sumComb += evaluateComb(env, p, finalBeatLengthMs, hopMs);
        }
        const double meanComb = sumComb / static_cast<double>(kBaselineSamples);
        const double peakToMean = meanComb > 1e-9 ? (bestComb / meanComb) : 0.0;
        confidence = std::clamp((peakToMean - 1.15) / 2.0, 0.0, 1.0);
    } else if (!beatScores.empty()) {
        const double avgHit = std::accumulate(beatScores.begin(), beatScores.end(), 0.0) /
                              static_cast<double>(beatScores.size());
        confidence = std::clamp((avgHit - 0.55) / 1.5, 0.0, 1.0);
    }

    grid.offsetMs = finalOffsetMs;
    grid.beatLengthMs = std::clamp(finalBeatLengthMs, 60000.0 / kMaxBpm, 60000.0 / kMinBpm);
    grid.confidence = confidence;
    return grid;
}

} // namespace

BeatGrid estimateBeatGridFromEnvelope(std::span<const float> onsetEnvelope, double hopMs, double hintBpm) {
    return estimateBeatGridInternal(onsetEnvelope, {}, {}, hopMs, hintBpm);
}

Result<BeatGrid> estimateBeatGrid(const std::filesystem::path& path, double startSeconds, double endSeconds,
                                  const std::atomic_bool* cancel, std::string_view httpProxy,
                                  double hintBpm) {
    const std::u8string u8 = path.u8string();
    const std::string_view utf8(reinterpret_cast<const char*>(u8.data()), u8.size());
    const bool isHttp = Decoder::isStreamUrl(utf8);
    auto opened = isHttp ? Decoder::openUrl(utf8, httpProxy) : Decoder::open(path);
    if (!opened) {
        return tl::unexpected(opened.error());
    }
    Decoder& decoder = **opened;
    if (isHttp && (decoder.isLiveStream() || decoder.durationFrames() <= 0)) {
        return makeError(ErrorCode::Unsupported, "live streams cannot be pre-analyzed for beat grids");
    }
    const SourceFormat& fmt = decoder.format();
    if (fmt.sampleRate <= 0 || fmt.sampleRate > 768000 || fmt.channels <= 0 || fmt.channels > 32) {
        return makeError(ErrorCode::Corrupt, "invalid audio stream format");
    }

    const std::int64_t startFrame =
        startSeconds > 0.0 ? static_cast<std::int64_t>(std::llround(startSeconds * fmt.sampleRate)) : 0;
    const double analyzeSecCap = isHttp ? std::min(kMaxAnalyzeSec, 120.0) : kMaxAnalyzeSec;
    const std::int64_t maxAnalyzeFrames =
        static_cast<std::int64_t>(std::llround(analyzeSecCap * fmt.sampleRate));
    std::int64_t limitFrames = maxAnalyzeFrames;
    if (endSeconds > startSeconds) {
        const auto cueFrames =
            static_cast<std::int64_t>(std::llround((endSeconds - startSeconds) * fmt.sampleRate));
        limitFrames = std::min(limitFrames, std::max<std::int64_t>(1, cueFrames));
    }

    if (startFrame > 0) {
        if (auto seeked = decoder.seek(startFrame); !seeked) {
            return tl::unexpected(seeked.error());
        }
    }

    const int decim = std::max(1, fmt.sampleRate / 24000);
    const double effRate = static_cast<double>(fmt.sampleRate) / static_cast<double>(decim);
    constexpr std::size_t kFftSize = 512;
    constexpr std::size_t kHalfFft = kFftSize / 2;
    const Radix2Fft fft(kFftSize);

    std::vector<float> hann(kFftSize, 0.0f);
    const float hannNorm = 2.0f / static_cast<float>(kFftSize);
    for (std::size_t i = 0; i < kFftSize; ++i) {
        const double phase =
            (2.0 * std::numbers::pi * static_cast<double>(i)) / static_cast<double>(kFftSize - 1);
        hann[i] = static_cast<float>(0.5 * (1.0 - std::cos(phase))) * hannNorm;
    }

    const double binHz = effRate / static_cast<double>(kFftSize);
    auto hzToBin = [&](double hz) -> std::size_t {
        return std::clamp<std::size_t>(static_cast<std::size_t>(std::llround(hz / binHz)), 1, kHalfFft);
    };
    const std::size_t b0 = hzToBin(35.0);
    const std::size_t b1 = std::max(b0 + 1, hzToBin(160.0));
    const std::size_t b2 = std::max(b1 + 1, hzToBin(500.0));
    const std::size_t b3 = std::max(b2 + 1, hzToBin(2500.0));
    const std::size_t b4 = std::max(b3 + 1, hzToBin(std::min(10000.0, effRate * 0.45)));

    const std::int64_t hopSamples =
        std::max<std::int64_t>(1, static_cast<std::int64_t>(std::llround(effRate * (kHopMs * 0.001))));
    const double actualHopMs = (static_cast<double>(hopSamples) * 1000.0) / effRate;

    constexpr std::size_t kChunkFrames = 4096;
    const auto channels = static_cast<std::size_t>(fmt.channels);
    const double invChannels = 1.0 / static_cast<double>(channels);
    const double invDecim = 1.0 / static_cast<double>(decim);
    std::vector<double> buf(kChunkFrames * channels);

    std::vector<float> ring(kFftSize, 0.0f);
    std::size_t ringPos = 0;
    std::int64_t samplesUntilNextHop = static_cast<std::int64_t>(kHalfFft);

    std::vector<float> fftRe(kFftSize, 0.0f);
    std::vector<float> fftIm(kFftSize, 0.0f);
    std::vector<float> curLogMag(kHalfFft + 1, 0.0f);
    std::vector<float> prevLogMag(kHalfFft + 1, 0.0f);
    bool havePrevFrame = false;

    std::vector<float> fullOnset;
    std::vector<float> kickOnset;
    std::vector<float> lowEnergy;
    fullOnset.reserve(static_cast<std::size_t>(kMaxAnalyzeSec * 100.0) + 16);
    kickOnset.reserve(static_cast<std::size_t>(kMaxAnalyzeSec * 100.0) + 16);
    lowEnergy.reserve(static_cast<std::size_t>(kMaxAnalyzeSec * 100.0) + 16);

    const float* ringPtr = ring.data();
    const float* hannPtr = hann.data();
    float* rePtr = fftRe.data();
    float* imPtr = fftIm.data();

    auto processHop = [&]() {
        for (std::size_t i = 0; i < kFftSize; ++i) {
            rePtr[i] = ringPtr[(ringPos + i) & (kFftSize - 1)] * hannPtr[i];
            imPtr[i] = 0.0f;
        }
        fft.transform(rePtr, imPtr, /*inverse=*/false);

        double lowSqSum = 0.0;
        for (std::size_t b = 0; b <= kHalfFft; ++b) {
            const float magSq = rePtr[b] * rePtr[b] + imPtr[b] * imPtr[b];
            if (b >= b0 && b < b1) {
                lowSqSum += static_cast<double>(magSq);
            }
            curLogMag[b] = std::log1p(100.0f * std::sqrt(magSq));
        }
        lowEnergy.push_back(
            static_cast<float>(std::sqrt(lowSqSum / static_cast<double>(std::max<std::size_t>(1, b1 - b0)))));

        if (!havePrevFrame) {
            havePrevFrame = true;
            prevLogMag = curLogMag;
            fullOnset.push_back(0.0f);
            kickOnset.push_back(0.0f);
            return;
        }

        auto bandFlux = [&](std::size_t lo, std::size_t hi) -> double {
            if (hi <= lo) {
                return 0.0;
            }
            double sum = 0.0;
            for (std::size_t b = lo; b < hi && b <= kHalfFft; ++b) {
                const float refL = b > 0 ? prevLogMag[b - 1] : prevLogMag[b];
                const float refR = b < kHalfFft ? prevLogMag[b + 1] : prevLogMag[b];
                const float ref = std::max(prevLogMag[b], std::max(refL, refR));
                const float diff = curLogMag[b] - ref;
                if (diff > 0.0f) {
                    sum += static_cast<double>(diff);
                }
            }
            return sum / static_cast<double>(hi - lo);
        };

        const double fKick = bandFlux(b0, b1);
        const double fLowMid = bandFlux(b1, b2);
        const double fSnareMid = bandFlux(b2, b3);
        const double fHigh = bandFlux(b3, b4);

        fullOnset.push_back(
            static_cast<float>(1.40 * fKick + 1.00 * fLowMid + 1.25 * fSnareMid + 0.65 * fHigh));
        kickOnset.push_back(static_cast<float>(1.00 * fKick + 0.25 * fLowMid));
        std::swap(prevLogMag, curLogMag);
    };

    std::int64_t framesProcessed = 0;
    int decimAccCount = 0;
    double decimAcc = 0.0;

    while (framesProcessed < limitFrames) {
        if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) {
            return makeError(ErrorCode::Cancelled, "beat grid estimation cancelled");
        }
        auto n = decoder.read(buf);
        if (!n) {
            return tl::unexpected(n.error());
        }
        if (*n == 0) {
            break;
        }
        const std::size_t takeFrames = static_cast<std::size_t>(
            std::min<std::int64_t>(static_cast<std::int64_t>(*n), limitFrames - framesProcessed));
        const double* bufPtr = buf.data();
        for (std::size_t f = 0; f < takeFrames; ++f) {
            double mono = 0.0;
            const std::size_t base = f * channels;
            for (std::size_t c = 0; c < channels; ++c) {
                const double s = bufPtr[base + c];
                if (std::isfinite(s)) {
                    mono += std::clamp(s, -4.0, 4.0);
                }
            }
            decimAcc += mono * invChannels;
            ++decimAccCount;
            if (decimAccCount >= decim) {
                ring[ringPos] = static_cast<float>(decimAcc * invDecim);
                ringPos = (ringPos + 1) & (kFftSize - 1);
                decimAcc = 0.0;
                decimAccCount = 0;
                --samplesUntilNextHop;
                if (samplesUntilNextHop <= 0) {
                    processHop();
                    samplesUntilNextHop += hopSamples;
                }
            }
        }
        framesProcessed += static_cast<std::int64_t>(takeFrames);
    }

    BeatGrid grid = estimateBeatGridInternal(fullOnset, kickOnset, lowEnergy, actualHopMs, hintBpm);
    // Compensate slightly (~2.5 ms) for finite acoustic drum rise time inside the centered Hann
    // FFT window (since `samplesUntilNextHop` starts at `kHalfFft`, the Hann window itself is
    // already zero-phase centered on `h * actualHopMs`; subtracting 0.8 hops over-shifted -8 ms).
    const double onsetDelayMs = 0.25 * actualHopMs;
    if (grid.beatLengthMs > 0.0) {
        if (grid.segments.size() <= 1) {
            grid.offsetMs = wrapOffset(grid.offsetMs - onsetDelayMs, grid.beatLengthMs);
            if (!grid.segments.empty()) {
                grid.segments.front().timeMs = grid.offsetMs;
            }
        } else {
            for (BeatSegment& seg : grid.segments) {
                seg.timeMs = std::max(0.0, seg.timeMs - onsetDelayMs);
            }
            grid.offsetMs = grid.segments.front().timeMs;
        }
    }
    return grid;
}

AudioAlignment alignAudioOffsetMs(const std::filesystem::path& localPath,
                                  const std::filesystem::path& referencePath, const std::atomic_bool* cancel,
                                  double localStartSeconds) {
    AudioAlignment out;
    if (localPath.empty() || referencePath.empty()) {
        return out;
    }

    auto readOnset5ms = [&](const std::filesystem::path& p, double startSec) -> std::vector<float> {
        const std::u8string u8 = p.u8string();
        if (Decoder::isStreamUrl(std::string_view(reinterpret_cast<const char*>(u8.data()), u8.size()))) {
            return {};
        }
        auto opened = Decoder::open(p);
        if (!opened) {
            return {};
        }
        Decoder& dec = **opened;
        const SourceFormat& fmt = dec.format();
        if (fmt.sampleRate <= 0 || fmt.sampleRate > 768000 || fmt.channels <= 0 || fmt.channels > 32) {
            return {};
        }
        if (startSec > 0.01) {
            const auto startFrame = static_cast<std::int64_t>(std::llround(startSec * fmt.sampleRate));
            if (startFrame > 0 && !dec.seek(startFrame)) {
                return {};
            }
        }
        constexpr double kAlignHopMs = 5.0;
        constexpr double kAlignMaxSec = 75.0;
        const double exactHopFrames = static_cast<double>(fmt.sampleRate) * kAlignHopMs * 0.001;
        const std::size_t maxHops =
            static_cast<std::size_t>(std::llround(kAlignMaxSec * 1000.0 / kAlignHopMs));
        const auto channels = static_cast<std::size_t>(fmt.channels);
        const double invChannels = 1.0 / static_cast<double>(channels);

        constexpr std::size_t kChunkFrames = 4096;
        std::vector<double> buf(kChunkFrames * channels);
        std::vector<float> rawLog;
        rawLog.reserve(maxHops);

        // Use exact fractional sample boundaries so 44.1 kHz (220.5 frames/5ms) and 48/96/192 kHz
        // (240/480/960 frames/5ms) never accumulate the +0.227% (170 ms / 75 s) rounding drift!
        std::int64_t frameCursor = 0;
        double nextHopBoundary = exactHopFrames;
        double sumSq = 0.0;
        std::size_t hopCount = 0;
        while (rawLog.size() < maxHops) {
            if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) {
                return {};
            }
            auto n = dec.read(buf);
            if (!n || *n == 0) {
                break;
            }
            const double* ptr = buf.data();
            for (std::size_t f = 0; f < *n && rawLog.size() < maxHops; ++f) {
                double m = 0.0;
                const std::size_t base = f * channels;
                for (std::size_t c = 0; c < channels; ++c) {
                    const double s = ptr[base + c];
                    if (std::isfinite(s)) {
                        m += std::clamp(s, -4.0, 4.0);
                    }
                }
                m *= invChannels;
                sumSq += m * m;
                ++hopCount;
                ++frameCursor;
                if (static_cast<double>(frameCursor) >= nextHopBoundary) {
                    const double rms = hopCount > 0 ? std::sqrt(sumSq / static_cast<double>(hopCount)) : 0.0;
                    rawLog.push_back(static_cast<float>(std::log1p(20.0 * rms)));
                    sumSq = 0.0;
                    hopCount = 0;
                    nextHopBoundary = static_cast<double>(rawLog.size() + 1) * exactHopFrames;
                }
            }
        }
        if (rawLog.size() < 400) {
            return {};
        }
        std::vector<float> onset(rawLog.size(), 0.0f);
        for (std::size_t i = 1; i < rawLog.size(); ++i) {
            onset[i] = std::max(0.0f, rawLog[i] - rawLog[i - 1]);
        }
        return onset;
    };

    const std::vector<float> a = readOnset5ms(localPath, localStartSeconds);
    const std::vector<float> b = readOnset5ms(referencePath, 0.0);
    if (a.size() < 400 || b.size() < 400) {
        return out;
    }

    const std::size_t n = std::min(a.size(), b.size());
    double meanA = 0.0;
    double meanB = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        meanA += static_cast<double>(a[i]);
        meanB += static_cast<double>(b[i]);
    }
    meanA /= static_cast<double>(n);
    meanB /= static_cast<double>(n);

    double energyA = 0.0;
    double energyB = 0.0;
    std::size_t fftN = 1;
    while (fftN < n * 2) {
        fftN <<= 1;
    }
    std::vector<float> reA(fftN, 0.0f), imA(fftN, 0.0f);
    std::vector<float> reB(fftN, 0.0f), imB(fftN, 0.0f);
    for (std::size_t i = 0; i < n; ++i) {
        const double za = static_cast<double>(a[i]) - meanA;
        const double zb = static_cast<double>(b[i]) - meanB;
        reA[i] = static_cast<float>(za);
        reB[i] = static_cast<float>(zb);
        energyA += za * za;
        energyB += zb * zb;
    }
    const double normDenom = std::sqrt(energyA * energyB);
    if (normDenom < 1e-9) {
        return out;
    }

    const Radix2Fft fft(fftN);
    fft.transform(reA.data(), imA.data(), false);
    fft.transform(reB.data(), imB.data(), false);
    // Cross-correlation: IFFT(FFT(A) * conj(FFT(B))) => lag k gives sum_i A[i] * B[i - k]
    for (std::size_t k = 0; k < fftN; ++k) {
        const float ar = reA[k];
        const float ai = imA[k];
        const float br = reB[k];
        const float bi = imB[k];
        reA[k] = ar * br + ai * bi;
        imA[k] = ai * br - ar * bi;
    }
    fft.transform(reA.data(), imA.data(), true);

    constexpr int kMaxLagHops = 2400; // +-12.0 seconds at 5 ms hop (matches companion duration guard)
    const int maxLag = std::min<int>(kMaxLagHops, static_cast<int>(n / 3));
    auto corrAt = [&](int lag) -> double {
        const std::size_t idx = (lag >= 0) ? static_cast<std::size_t>(lag)
                                           : static_cast<std::size_t>(static_cast<int>(fftN) + lag);
        return static_cast<double>(reA[idx]) / normDenom;
    };

    int bestLag = 0;
    double bestR = -1.0;
    for (int lag = -maxLag; lag <= maxLag; ++lag) {
        const double r = corrAt(lag);
        if (r > bestR) {
            bestR = r;
            bestLag = lag;
        }
    }

    // Measure strongest off-peak correlation (>= 150 ms away) to confirm an unmistakable match.
    double secondR = 0.0;
    for (int lag = -maxLag; lag <= maxLag; ++lag) {
        if (std::abs(lag - bestLag) < 30) {
            continue;
        }
        secondR = std::max(secondR, corrAt(lag));
    }

    double refinedLag = static_cast<double>(bestLag);
    if (bestLag > -maxLag && bestLag < maxLag) {
        const double y0 = corrAt(bestLag - 1);
        const double y1 = bestR;
        const double y2 = corrAt(bestLag + 1);
        const double denom = y0 - 2.0 * y1 + y2;
        if (denom < -1e-12) {
            refinedLag += std::clamp(0.5 * (y0 - y2) / denom, -0.5, 0.5);
        }
    }

    out.offsetMs = refinedLag * 5.0;
    out.correlation = bestR;
    out.reliable = (bestR >= 0.30) && (bestR >= secondR * 1.60);
    return out;
}

} // namespace opus::audio
