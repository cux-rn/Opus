// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/Crossfeed.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace opus::audio {

bool SpatialSettings::isActive() const noexcept {
    return crossfeed != CrossfeedPreset::Off || std::abs(balance) > 1e-4 || mono || swapChannels ||
           std::abs(stereoWidth - 1.0) > 1e-3 || vocalRemover || vocalReduction > 1e-4 ||
           nightDynamics != NightDynamicsMode::Off ||
           tubeWarmth > 1e-4 || monitorMode != MonitorMode::Stereo || monoBassHz > 0 ||
           std::abs(channelDelayMs) > 1e-4 || (loudnessCompensation && volumeAttenuationDb > 0.1) ||
           subsonicFilter || std::abs(tiltDb) >= 0.05 || std::abs(channelTrimDb) >= 0.05 || cdDeEmphasis;
}

Crossfeed::Crossfeed(int sampleRate, int channels)
    : m_sampleRate(std::max(8000, sampleRate))
    , m_channels(std::max(1, channels))
    , m_compressor(m_sampleRate, m_channels)
    , m_tubeWarmth(m_sampleRate, m_channels) {
    // Preallocate power-of-2 fractional delay ring buffer covering up to 2.5 ms + interpolation guard.
    const std::size_t minCap = static_cast<std::size_t>(std::ceil(m_sampleRate * 0.0025)) + 16;
    std::size_t cap = 64;
    while (cap < minCap) {
        cap <<= 1;
    }
    m_delayBufL.assign(cap, 0.0);
    m_delayBufR.assign(cap, 0.0);
    m_delayMask = cap - 1;
    m_delayWrite = 0;
    updateCoefficients();
}

void Crossfeed::setSettings(const SpatialSettings& settings) {
    SpatialSettings clamped = settings;
    clamped.balance = std::clamp(clamped.balance, -1.0, 1.0);
    clamped.stereoWidth = std::clamp(clamped.stereoWidth, 0.0, 2.0);
    clamped.vocalReduction = std::clamp(clamped.vocalReduction, 0.0, 1.0);
    if (clamped.vocalReduction < 0.01) {
        clamped.vocalReduction = clamped.vocalRemover ? 1.0 : 0.0;
    }
    clamped.vocalRemover = clamped.vocalReduction > 1e-4;
    clamped.tubeWarmth = std::clamp(clamped.tubeWarmth, 0.0, 1.0);
    clamped.monoBassHz = clamped.monoBassHz > 0 ? std::clamp(clamped.monoBassHz, 20, 300) : 0;
    clamped.channelDelayMs = std::clamp(clamped.channelDelayMs, -2.0, 2.0);
    if (std::abs(clamped.channelDelayMs) < 1e-4) {
        clamped.channelDelayMs = 0.0;
    }
    clamped.volumeAttenuationDb = std::clamp(clamped.volumeAttenuationDb, 0.0, 50.0);
    clamped.tiltDb = std::clamp(clamped.tiltDb, -6.0, 6.0);
    if (std::abs(clamped.tiltDb) < 0.05) {
        clamped.tiltDb = 0.0;
    }
    clamped.channelTrimDb = std::clamp(clamped.channelTrimDb, -3.0, 3.0);
    if (std::abs(clamped.channelTrimDb) < 0.05) {
        clamped.channelTrimDb = 0.0;
    }
    const bool coeffsChanged =
        clamped.crossfeed != m_settings.crossfeed || clamped.monoBassHz != m_settings.monoBassHz ||
        clamped.loudnessCompensation != m_settings.loudnessCompensation ||
        std::abs(clamped.volumeAttenuationDb - m_settings.volumeAttenuationDb) > 0.05 ||
        std::abs(clamped.tiltDb - m_settings.tiltDb) > 0.01;
    m_settings = clamped;
    m_compressor.setMode(clamped.nightDynamics);
    m_tubeWarmth.setWarmth(clamped.tubeWarmth);
    if (coeffsChanged) {
        updateCoefficients();
    }
}

void Crossfeed::reset() {
    m_loL = 0.0;
    m_loR = 0.0;
    m_hiL = 0.0;
    m_hiR = 0.0;
    m_prevInL = 0.0;
    m_prevInR = 0.0;
    m_lpZ1 = 0.0;
    m_lpZ2 = 0.0;
    m_hpZ1 = 0.0;
    m_hpZ2 = 0.0;
    std::fill(m_delayBufL.begin(), m_delayBufL.end(), 0.0);
    std::fill(m_delayBufR.begin(), m_delayBufR.end(), 0.0);
    m_delayWrite = 0;
    m_lcLowZ1L = m_lcLowZ2L = m_lcLowZ1R = m_lcLowZ2R = 0.0;
    m_lcHighZ1L = m_lcHighZ2L = m_lcHighZ1R = m_lcHighZ2R = 0.0;
    m_subZ1L = m_subZ2L = m_subZ1R = m_subZ2R = 0.0;
    m_tiltLowZ1L = m_tiltLowZ2L = m_tiltLowZ1R = m_tiltLowZ2R = 0.0;
    m_tiltHighZ1L = m_tiltHighZ2L = m_tiltHighZ1R = m_tiltHighZ2R = 0.0;
    m_deEmphX1L = m_deEmphY1L = m_deEmphX1R = m_deEmphY1R = 0.0;
    m_compressor.reset();
    m_tubeWarmth.reset();
}

void Crossfeed::updateCoefficients() {
    // 2nd-order Butterworth 140 Hz low-pass for bass-protected Mid Vocal Remover.
    const double fs = static_cast<double>(m_sampleRate);
    {
        const double k = std::tan(std::numbers::pi * 140.0 / fs);
        const double norm = 1.0 / (1.0 + std::numbers::sqrt2 * k + k * k);
        m_lpB0 = k * k * norm;
        m_lpB1 = 2.0 * m_lpB0;
        m_lpB2 = m_lpB0;
        m_lpA1 = 2.0 * (k * k - 1.0) * norm;
        m_lpA2 = (1.0 - std::numbers::sqrt2 * k + k * k) * norm;
    }

    // 2nd-order Butterworth 20 Hz high-pass for Subsonic Rumble & DC Offset elimination.
    {
        const double k = std::tan(std::numbers::pi * 20.0 / fs);
        const double norm = 1.0 / (1.0 + std::numbers::sqrt2 * k + k * k);
        m_subB0 = norm;
        m_subB1 = -2.0 * norm;
        m_subB2 = norm;
        m_subA1 = 2.0 * (k * k - 1.0) * norm;
        m_subA2 = (1.0 - std::numbers::sqrt2 * k + k * k) * norm;
    }

    // 1st-order matched-Z IEC 60908 Red Book CD 50/15 us De-Emphasis shelving filter:
    // H(s) = (1 + s*15e-6) / (1 + s*50e-6) -> H(z) = G * (1 - z*z^-1) / (1 - p*z^-1), G = (1-p)/(1-z).
    {
        const double p = std::exp(-1.0 / (50.0e-6 * fs));
        const double z = std::exp(-1.0 / (15.0e-6 * fs));
        const double g = (1.0 - p) / (1.0 - z);
        m_deEmphB0 = g;
        m_deEmphB1 = -g * z;
        m_deEmphA1 = p;
    }

    // 2nd-order Butterworth high-pass on Side channel for Sub-Bass Mono Maker.
    if (m_settings.monoBassHz > 0) {
        const double fc = std::clamp(static_cast<double>(m_settings.monoBassHz), 20.0, fs * 0.25);
        const double k = std::tan(std::numbers::pi * fc / fs);
        const double norm = 1.0 / (1.0 + std::numbers::sqrt2 * k + k * k);
        m_hpB0 = norm;
        m_hpB1 = -2.0 * norm;
        m_hpB2 = norm;
        m_hpA1 = 2.0 * (k * k - 1.0) * norm;
        m_hpA2 = (1.0 - std::numbers::sqrt2 * k + k * k) * norm;
    } else {
        m_hpB0 = 1.0;
        m_hpB1 = 0.0;
        m_hpB2 = 0.0;
        m_hpA1 = 0.0;
        m_hpA2 = 0.0;
    }

    auto designShelf = [fs](bool highShelf, double fc, double gainDb, double q, double& b0, double& b1,
                            double& b2, double& a1, double& a2) {
        const double fClamped = std::clamp(fc, 20.0, fs * 0.45);
        const double A = std::pow(10.0, gainDb / 40.0);
        const double w0 = 2.0 * std::numbers::pi * fClamped / fs;
        const double cosw = std::cos(w0);
        const double sinw = std::sin(w0);
        const double alpha = sinw / (2.0 * q);
        const double twoSqrtAAlpha = 2.0 * std::sqrt(A) * alpha;
        double rb0 = 1.0, rb1 = 0.0, rb2 = 0.0, ra0 = 1.0, ra1 = 0.0, ra2 = 0.0;
        if (!highShelf) {
            rb0 = A * ((A + 1.0) - (A - 1.0) * cosw + twoSqrtAAlpha);
            rb1 = 2.0 * A * ((A - 1.0) - (A + 1.0) * cosw);
            rb2 = A * ((A + 1.0) - (A - 1.0) * cosw - twoSqrtAAlpha);
            ra0 = (A + 1.0) + (A - 1.0) * cosw + twoSqrtAAlpha;
            ra1 = -2.0 * ((A - 1.0) + (A + 1.0) * cosw);
            ra2 = (A + 1.0) + (A - 1.0) * cosw - twoSqrtAAlpha;
        } else {
            rb0 = A * ((A + 1.0) + (A - 1.0) * cosw + twoSqrtAAlpha);
            rb1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cosw);
            rb2 = A * ((A + 1.0) + (A - 1.0) * cosw - twoSqrtAAlpha);
            ra0 = (A + 1.0) - (A - 1.0) * cosw + twoSqrtAAlpha;
            ra1 = 2.0 * ((A - 1.0) - (A + 1.0) * cosw);
            ra2 = (A + 1.0) - (A - 1.0) * cosw - twoSqrtAAlpha;
        }
        b0 = rb0 / ra0;
        b1 = rb1 / ra0;
        b2 = rb2 / ra0;
        a1 = ra1 / ra0;
        a2 = ra2 / ra0;
    };

    // ISO 226 Fletcher-Munson volume-linked low-shelf (85 Hz) + high-shelf (10 kHz) + headroom trim.
    if (m_settings.loudnessCompensation && m_settings.volumeAttenuationDb > 0.1) {
        const double frac = std::clamp(m_settings.volumeAttenuationDb / 30.0, 0.0, 1.0);
        const double bassDb = 6.0 * frac;
        const double trebleDb = 2.5 * frac;
        // Trim midrange gently by 0.5*bassDb so the contour never pumps the downstream limiter.
        m_lcTrimGain = std::pow(10.0, (-0.5 * bassDb) / 20.0);
        designShelf(false, 85.0, bassDb, 0.65, m_lcLowB0, m_lcLowB1, m_lcLowB2, m_lcLowA1, m_lcLowA2);
        designShelf(true, 10000.0, trebleDb, 0.65, m_lcHighB0, m_lcHighB1, m_lcHighB2, m_lcHighA1,
                    m_lcHighA2);
    } else {
        m_lcLowB0 = 1.0;
        m_lcLowB1 = m_lcLowB2 = m_lcLowA1 = m_lcLowA2 = 0.0;
        m_lcHighB0 = 1.0;
        m_lcHighB1 = m_lcHighB2 = m_lcHighA1 = m_lcHighA2 = 0.0;
        m_lcTrimGain = 1.0;
    }

    // Quad-style complementary Tilt EQ pivoted at ~1 kHz (650 Hz low-shelf -tilt/2 + 1600 Hz high-shelf
    // +tilt/2).
    if (std::abs(m_settings.tiltDb) >= 0.05) {
        const double half = m_settings.tiltDb * 0.5;
        designShelf(false, 650.0, -half, 0.50, m_tiltLowB0, m_tiltLowB1, m_tiltLowB2, m_tiltLowA1,
                    m_tiltLowA2);
        designShelf(true, 1600.0, half, 0.50, m_tiltHighB0, m_tiltHighB1, m_tiltHighB2, m_tiltHighA1,
                    m_tiltHighA2);
    } else {
        m_tiltLowB0 = 1.0;
        m_tiltLowB1 = m_tiltLowB2 = m_tiltLowA1 = m_tiltLowA2 = 0.0;
        m_tiltHighB0 = 1.0;
        m_tiltHighB1 = m_tiltHighB2 = m_tiltHighA1 = m_tiltHighA2 = 0.0;
    }

    // Classic bs2b filter math (Boris Mikhaylov, bs2b.sourceforge.net):
    //   fc_lo = cutoff Hz, feed = dB attenuation of opposite-channel low frequencies.
    double fcut = 700.0;
    double feedDb = 4.5;
    switch (m_settings.crossfeed) {
    case CrossfeedPreset::Off:
        m_a0Lo = 0.0;
        m_b1Lo = 0.0;
        m_a0Hi = 1.0;
        m_a1Hi = 0.0;
        m_b1Hi = 0.0;
        m_gain = 1.0;
        return;
    case CrossfeedPreset::Default:
        fcut = 700.0;
        feedDb = 4.5;
        break;
    case CrossfeedPreset::ChuMoy:
        fcut = 700.0;
        feedDb = 6.0;
        break;
    case CrossfeedPreset::JanMeier:
        fcut = 650.0;
        feedDb = 9.5;
        break;
    }

    // High-shelf boost on direct path vs low-pass crossfeed path, normalized to avoid gain rise.
    const double gbLo = feedDb * 0.5;
    const double gbHi = -feedDb * 0.5;
    const double gLo = std::pow(10.0, gbLo / 20.0);
    const double gHi = 1.0 - std::pow(10.0, gbHi / 20.0);
    const double fcHi = fcut / std::pow(2.0, (gbHi - 20.0 * std::log10(gHi)) / 12.0);

    const double xLo = std::exp(-2.0 * std::numbers::pi * fcut / fs);
    m_b1Lo = xLo;
    m_a0Lo = gLo * (1.0 - xLo);

    const double xHi = std::exp(-2.0 * std::numbers::pi * fcHi / fs);
    m_b1Hi = xHi;
    m_a0Hi = 1.0 - gHi * (1.0 - xHi);
    m_a1Hi = -xHi;

    // Normalize overall DC gain to unity so switching crossfeed never causes loudness jumps.
    m_gain = 1.0 / (1.0 - gHi + gLo);
}

void Crossfeed::process(std::span<double> interleaved) {
    if (!m_settings.isActive() || m_channels != 2) {
        return;
    }
    const bool doSwap = m_settings.swapChannels;
    const bool doDeEmph = m_settings.cdDeEmphasis;
    const bool doSubsonic = m_settings.subsonicFilter;
    const bool doMono = m_settings.mono;
    const double vocalAmt = m_settings.effectiveVocalReduction();
    const bool doVocalRemover = !doMono && vocalAmt > 1e-4;
    const double vocalMidHighGain = doVocalRemover ? std::pow(0.06, vocalAmt) : 1.0;
    const bool doMonoBass = !doMono && m_settings.monoBassHz > 0;
    const bool doWidth = !doMono && std::abs(m_settings.stereoWidth - 1.0) > 1e-3;
    const double widthScale = m_settings.stereoWidth;
    const bool doCrossfeed = !doMono && m_settings.crossfeed != CrossfeedPreset::Off;
    const bool doLoudness = m_settings.loudnessCompensation && m_settings.volumeAttenuationDb > 0.1;
    const bool doTilt = std::abs(m_settings.tiltDb) >= 0.05;
    const bool doDelay = std::abs(m_settings.channelDelayMs) > 1e-4 && m_delayMask > 0;
    const double delaySamples =
        std::abs(m_settings.channelDelayMs) * 0.001 * static_cast<double>(m_sampleRate);
    const std::size_t delayInt = static_cast<std::size_t>(std::floor(delaySamples));
    const double delayFrac = delaySamples - static_cast<double>(delayInt);
    const bool delayRight = m_settings.channelDelayMs > 0.0;
    double leftGain = m_settings.balance > 0.0 ? (1.0 - m_settings.balance) : 1.0;
    double rightGain = m_settings.balance < 0.0 ? (1.0 + m_settings.balance) : 1.0;
    if (m_settings.channelTrimDb >= 0.05) {
        leftGain *= std::pow(10.0, -m_settings.channelTrimDb / 20.0);
    } else if (m_settings.channelTrimDb <= -0.05) {
        rightGain *= std::pow(10.0, m_settings.channelTrimDb / 20.0);
    }
    const std::size_t frames = interleaved.size() / 2;

    auto readDelayed = [mask = m_delayMask, delayInt, delayFrac](const std::vector<double>& buf,
                                                                 std::size_t w) noexcept -> double {
        const double y0 = buf[(w - delayInt) & mask];
        const double y1 = buf[(w - delayInt - 1) & mask];
        if (delayInt < 1) {
            return (1.0 - delayFrac) * y0 + delayFrac * y1;
        }
        const double ym1 = buf[(w - delayInt + 1) & mask];
        const double y2 = buf[(w - delayInt - 2) & mask];
        const double c0 = y0;
        const double c1 = 0.5 * (y1 - ym1);
        const double c2 = ym1 - 2.5 * y0 + 2.0 * y1 - 0.5 * y2;
        const double c3 = 0.5 * (y2 - ym1) + 1.5 * (y0 - y1);
        return ((c3 * delayFrac + c2) * delayFrac + c1) * delayFrac + c0;
    };

    for (std::size_t i = 0; i < frames; ++i) {
        double l = interleaved[i * 2];
        double r = interleaved[i * 2 + 1];

        if (doSwap) {
            std::swap(l, r);
        }
        if (doDeEmph) {
            const double yL = m_deEmphB0 * l + m_deEmphB1 * m_deEmphX1L + m_deEmphA1 * m_deEmphY1L;
            const double yR = m_deEmphB0 * r + m_deEmphB1 * m_deEmphX1R + m_deEmphA1 * m_deEmphY1R;
            m_deEmphX1L = l;
            m_deEmphY1L = yL;
            m_deEmphX1R = r;
            m_deEmphY1R = yR;
            l = yL;
            r = yR;
        }
        if (doSubsonic) {
            const double yL = m_subB0 * l + m_subZ1L;
            m_subZ1L = m_subB1 * l - m_subA1 * yL + m_subZ2L;
            m_subZ2L = m_subB2 * l - m_subA2 * yL;
            const double yR = m_subB0 * r + m_subZ1R;
            m_subZ1R = m_subB1 * r - m_subA1 * yR + m_subZ2R;
            m_subZ2R = m_subB2 * r - m_subA2 * yR;
            l = yL;
            r = yR;
        }
        if (doVocalRemover) {
            const double mid = 0.5 * (l + r);
            const double side = 0.5 * (l - r);
            const double midLow = m_lpB0 * mid + m_lpZ1;
            m_lpZ1 = m_lpB1 * mid - m_lpA1 * midLow + m_lpZ2;
            m_lpZ2 = m_lpB2 * mid - m_lpA2 * midLow;
            const double midHigh = mid - midLow;
            const double midOut = midLow + vocalMidHighGain * midHigh;
            l = midOut + side;
            r = midOut - side;
        }
        if (doMonoBass) {
            const double mid = 0.5 * (l + r);
            const double side = 0.5 * (l - r);
            const double sideHigh = m_hpB0 * side + m_hpZ1;
            m_hpZ1 = m_hpB1 * side - m_hpA1 * sideHigh + m_hpZ2;
            m_hpZ2 = m_hpB2 * side - m_hpA2 * sideHigh;
            l = mid + sideHigh;
            r = mid - sideHigh;
        }
        if (doWidth) {
            const double mid = 0.5 * (l + r);
            const double side = 0.5 * (l - r) * widthScale;
            l = mid + side;
            r = mid - side;
        }
        if (doMono) {
            const double m = 0.5 * (l + r);
            l = m;
            r = m;
        }
        if (doCrossfeed) {
            const double hiL = m_a0Hi * l + m_a1Hi * m_prevInL + m_b1Hi * m_hiL;
            const double hiR = m_a0Hi * r + m_a1Hi * m_prevInR + m_b1Hi * m_hiR;
            const double loL = m_a0Lo * l + m_b1Lo * m_loL;
            const double loR = m_a0Lo * r + m_b1Lo * m_loR;
            m_prevInL = l;
            m_prevInR = r;
            m_hiL = hiL;
            m_hiR = hiR;
            m_loL = loL;
            m_loR = loR;
            l = (hiL + loR) * m_gain;
            r = (hiR + loL) * m_gain;
        }

        if (doLoudness) {
            const double xL = l * m_lcTrimGain;
            const double xR = r * m_lcTrimGain;
            const double yLowL = m_lcLowB0 * xL + m_lcLowZ1L;
            m_lcLowZ1L = m_lcLowB1 * xL - m_lcLowA1 * yLowL + m_lcLowZ2L;
            m_lcLowZ2L = m_lcLowB2 * xL - m_lcLowA2 * yLowL;
            const double yLowR = m_lcLowB0 * xR + m_lcLowZ1R;
            m_lcLowZ1R = m_lcLowB1 * xR - m_lcLowA1 * yLowR + m_lcLowZ2R;
            m_lcLowZ2R = m_lcLowB2 * xR - m_lcLowA2 * yLowR;

            const double yHiL = m_lcHighB0 * yLowL + m_lcHighZ1L;
            m_lcHighZ1L = m_lcHighB1 * yLowL - m_lcHighA1 * yHiL + m_lcHighZ2L;
            m_lcHighZ2L = m_lcHighB2 * yLowL - m_lcHighA2 * yHiL;
            const double yHiR = m_lcHighB0 * yLowR + m_lcHighZ1R;
            m_lcHighZ1R = m_lcHighB1 * yLowR - m_lcHighA1 * yHiR + m_lcHighZ2R;
            m_lcHighZ2R = m_lcHighB2 * yLowR - m_lcHighA2 * yHiR;
            l = yHiL;
            r = yHiR;
        }
        if (doTilt) {
            const double yLowL = m_tiltLowB0 * l + m_tiltLowZ1L;
            m_tiltLowZ1L = m_tiltLowB1 * l - m_tiltLowA1 * yLowL + m_tiltLowZ2L;
            m_tiltLowZ2L = m_tiltLowB2 * l - m_tiltLowA2 * yLowL;
            const double yLowR = m_tiltLowB0 * r + m_tiltLowZ1R;
            m_tiltLowZ1R = m_tiltLowB1 * r - m_tiltLowA1 * yLowR + m_tiltLowZ2R;
            m_tiltLowZ2R = m_tiltLowB2 * r - m_tiltLowA2 * yLowR;

            const double yHiL = m_tiltHighB0 * yLowL + m_tiltHighZ1L;
            m_tiltHighZ1L = m_tiltHighB1 * yLowL - m_tiltHighA1 * yHiL + m_tiltHighZ2L;
            m_tiltHighZ2L = m_tiltHighB2 * yLowL - m_tiltHighA2 * yHiL;
            const double yHiR = m_tiltHighB0 * yLowR + m_tiltHighZ1R;
            m_tiltHighZ1R = m_tiltHighB1 * yLowR - m_tiltHighA1 * yHiR + m_tiltHighZ2R;
            m_tiltHighZ2R = m_tiltHighB2 * yLowR - m_tiltHighA2 * yHiR;
            l = yHiL;
            r = yHiR;
        }
        if (doDelay) {
            const std::size_t w = m_delayWrite;
            m_delayBufL[w] = l;
            m_delayBufR[w] = r;
            if (delayRight) {
                r = readDelayed(m_delayBufR, w);
            } else {
                l = readDelayed(m_delayBufL, w);
            }
            m_delayWrite = (w + 1) & m_delayMask;
        }

        interleaved[i * 2] = l * leftGain;
        interleaved[i * 2 + 1] = r * rightGain;
    }

    if (m_tubeWarmth.isActive()) {
        m_tubeWarmth.process(interleaved);
    }
    if (m_compressor.isActive()) {
        m_compressor.process(interleaved);
    }
    if (m_settings.monitorMode != MonitorMode::Stereo) {
        const MonitorMode mm = m_settings.monitorMode;
        for (std::size_t i = 0; i < frames; ++i) {
            const double l = interleaved[i * 2];
            const double r = interleaved[i * 2 + 1];
            switch (mm) {
            case MonitorMode::Invert:
                interleaved[i * 2] = -l;
                interleaved[i * 2 + 1] = -r;
                break;
            case MonitorMode::MidSolo: {
                const double m = 0.5 * (l + r);
                interleaved[i * 2] = m;
                interleaved[i * 2 + 1] = m;
                break;
            }
            case MonitorMode::SideSolo: {
                const double s = 0.5 * (l - r);
                interleaved[i * 2] = s;
                interleaved[i * 2 + 1] = s;
                break;
            }
            case MonitorMode::LeftSolo:
                interleaved[i * 2] = l;
                interleaved[i * 2 + 1] = l;
                break;
            case MonitorMode::RightSolo:
                interleaved[i * 2] = r;
                interleaved[i * 2 + 1] = r;
                break;
            case MonitorMode::Stereo:
                break;
            }
        }
    }
}

} // namespace opus::audio
