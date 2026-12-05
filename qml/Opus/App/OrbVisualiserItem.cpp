// SPDX-License-Identifier: GPL-3.0-or-later
#include "OrbVisualiserItem.h"

#include <QtQuick/QQuickWindow>
#include <QtQuick/QSGGeometry>
#include <QtQuick/QSGGeometryNode>
#include <QtQuick/QSGVertexColorMaterial>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace opus::ui {

namespace {

constexpr int kAuraSegments = 64;
constexpr int kAuraRings = 4;
constexpr int kRippleSegments = 96;
constexpr int kInnerArcCount = 3;
constexpr int kInnerArcSegs = 24;
constexpr int kOuterArcCount = 2;
constexpr int kOuterArcSegs = 28;
constexpr int kWaveArcSegs = 22;

/// Premultiplied hardware-additive vertex color: with Qt's standard `ONE, ONE_MINUS_SRC_ALPHA`
/// blending, `a = 0` evaluates `dst + src` (pure glowing additive light).
inline void setAdditive(QSGGeometry::ColoredPoint2D& v, float x, float y, float r, float g, float b,
                        float intensity) {
    const float k = std::clamp(intensity, 0.0f, 1.0f);
    v.set(x, y, static_cast<std::uint8_t>(std::lround(std::clamp(r * k, 0.0f, 1.0f) * 255.0f)),
          static_cast<std::uint8_t>(std::lround(std::clamp(g * k, 0.0f, 1.0f) * 255.0f)),
          static_cast<std::uint8_t>(std::lround(std::clamp(b * k, 0.0f, 1.0f) * 255.0f)), 0u);
}

void harmonicAccent(const QColor& base, float hueShiftDeg, float liftWhite, float satScale, float& outR,
                    float& outG, float& outB) {
    float h = 0.0f;
    float s = 0.0f;
    float l = 0.0f;
    base.getHslF(&h, &s, &l);
    if (h < 0.0f) {
        h = 0.92f;
        s = 0.72f;
    }
    h = std::fmod(h + hueShiftDeg / 360.0f + 1.0f, 1.0f);
    s = std::clamp(std::max(s, 0.65f) * satScale, 0.12f, 1.0f);
    l = std::clamp(std::max(l, 0.56f), 0.50f, 0.78f);
    const QColor c = QColor::fromHslF(h, s, l);
    outR = static_cast<float>(c.redF()) * (1.0f - liftWhite) + liftWhite;
    outG = static_cast<float>(c.greenF()) * (1.0f - liftWhite) + liftWhite;
    outB = static_cast<float>(c.blueF()) * (1.0f - liftWhite) + liftWhite;
}

/// Emits a sleek tapered luminous arc segment with a bright comet head and fading tail.
void emitCometArc(QSGGeometry::ColoredPoint2D* verts, int& vIdx, float cx, float cy, float radius,
                  float halfWidth, float startAngle, float sweepAngle, int segs, float tailR, float tailG,
                  float tailB, float headR, float headG, float headB, float peakIntensity, bool reverseHead) {
    for (int s = 0; s < segs; ++s) {
        const float t0 = static_cast<float>(s) / static_cast<float>(segs);
        const float t1 = static_cast<float>(s + 1) / static_cast<float>(segs);
        const float u0 = reverseHead ? (1.0f - t0) : t0;
        const float u1 = reverseHead ? (1.0f - t1) : t1;

        // Taper thickness and luminance gracefully from razor-thin tail to blazing comet head.
        const float w0 = halfWidth * (0.20f + 0.80f * std::pow(u0, 0.65f));
        const float w1 = halfWidth * (0.20f + 0.80f * std::pow(u1, 0.65f));
        const float i0 = peakIntensity * std::pow(u0, 1.85f) * (1.0f - 0.15f * std::pow(u0, 8.0f));
        const float i1 = peakIntensity * std::pow(u1, 1.85f) * (1.0f - 0.15f * std::pow(u1, 8.0f));

        const float r0 = tailR + (headR - tailR) * u0;
        const float g0 = tailG + (headG - tailG) * u0;
        const float b0 = tailB + (headB - tailB) * u0;
        const float r1 = tailR + (headR - tailR) * u1;
        const float g1 = tailG + (headG - tailG) * u1;
        const float b1 = tailB + (headB - tailB) * u1;

        const float a0 = startAngle + sweepAngle * t0;
        const float a1 = startAngle + sweepAngle * t1;
        const float c0 = std::cos(a0);
        const float s0 = std::sin(a0);
        const float c1 = std::cos(a1);
        const float s1 = std::sin(a1);

        const float r0In = radius - w0;
        const float r0Out = radius + w0;
        const float r1In = radius - w1;
        const float r1Out = radius + w1;

        setAdditive(verts[vIdx++], cx + c0 * r0In, cy + s0 * r0In, r0, g0, b0, i0 * 0.55f);
        setAdditive(verts[vIdx++], cx + c1 * r1In, cy + s1 * r1In, r1, g1, b1, i1 * 0.55f);
        setAdditive(verts[vIdx++], cx + c0 * r0Out, cy + s0 * r0Out, r0, g0, b0, i0);

        setAdditive(verts[vIdx++], cx + c1 * r1In, cy + s1 * r1In, r1, g1, b1, i1 * 0.55f);
        setAdditive(verts[vIdx++], cx + c1 * r1Out, cy + s1 * r1Out, r1, g1, b1, i1);
        setAdditive(verts[vIdx++], cx + c0 * r0Out, cy + s0 * r0Out, r0, g0, b0, i0);
    }
}

/// Emits a feathered, vibrating acoustic wavefront arc (`segs * 12` vertices) whose intensity tapers
/// smoothly to zero at both tips and radially on both sides of the bright luminous crest.
void emitAcousticWaveArc(QSGGeometry::ColoredPoint2D* verts, int& vIdx, float cx, float cy, float baseRadius,
                         float innerHalfW, float outerHalfW, float centerAngle, float sweepAngle,
                         float rippleCycles, float rippleAmp, float ripplePhase, int segs, float haloR,
                         float haloG, float haloB, float crestR, float crestG, float crestB,
                         float peakIntensity) {
    constexpr float kPi = static_cast<float>(std::numbers::pi);
    const float startAngle = centerAngle - sweepAngle * 0.5f;
    for (int s = 0; s < segs; ++s) {
        const float t0 = static_cast<float>(s) / static_cast<float>(segs);
        const float t1 = static_cast<float>(s + 1) / static_cast<float>(segs);

        const float env0 = std::sin(t0 * kPi);
        const float env1 = std::sin(t1 * kPi);
        const float alpha0 = peakIntensity * std::pow(std::max(0.0f, env0), 1.35f);
        const float alpha1 = peakIntensity * std::pow(std::max(0.0f, env1), 1.35f);

        const float vib0 = std::sin(t0 * kPi * rippleCycles + ripplePhase) * rippleAmp * env0;
        const float vib1 = std::sin(t1 * kPi * rippleCycles + ripplePhase) * rippleAmp * env1;

        const float rC0 = baseRadius + vib0;
        const float rC1 = baseRadius + vib1;
        const float wScale0 = 0.35f + 0.65f * env0;
        const float wScale1 = 0.35f + 0.65f * env1;

        const float rI0 = std::max(4.0f, rC0 - innerHalfW * wScale0);
        const float rO0 = rC0 + outerHalfW * wScale0;
        const float rI1 = std::max(4.0f, rC1 - innerHalfW * wScale1);
        const float rO1 = rC1 + outerHalfW * wScale1;

        const float a0 = startAngle + sweepAngle * t0;
        const float a1 = startAngle + sweepAngle * t1;
        const float c0 = std::cos(a0);
        const float s0 = std::sin(a0);
        const float c1 = std::cos(a1);
        const float s1 = std::sin(a1);

        // Inner soft trail -> bright crest
        setAdditive(verts[vIdx++], cx + c0 * rI0, cy + s0 * rI0, haloR, haloG, haloB, 0.0f);
        setAdditive(verts[vIdx++], cx + c1 * rI1, cy + s1 * rI1, haloR, haloG, haloB, 0.0f);
        setAdditive(verts[vIdx++], cx + c0 * rC0, cy + s0 * rC0, crestR, crestG, crestB, alpha0);

        setAdditive(verts[vIdx++], cx + c1 * rI1, cy + s1 * rI1, haloR, haloG, haloB, 0.0f);
        setAdditive(verts[vIdx++], cx + c1 * rC1, cy + s1 * rC1, crestR, crestG, crestB, alpha1);
        setAdditive(verts[vIdx++], cx + c0 * rC0, cy + s0 * rC0, crestR, crestG, crestB, alpha0);

        // Bright crest -> crisp outer edge fade
        setAdditive(verts[vIdx++], cx + c0 * rC0, cy + s0 * rC0, crestR, crestG, crestB, alpha0);
        setAdditive(verts[vIdx++], cx + c1 * rC1, cy + s1 * rC1, crestR, crestG, crestB, alpha1);
        setAdditive(verts[vIdx++], cx + c0 * rO0, cy + s0 * rO0, haloR, haloG, haloB, 0.0f);

        setAdditive(verts[vIdx++], cx + c1 * rC1, cy + s1 * rC1, crestR, crestG, crestB, alpha1);
        setAdditive(verts[vIdx++], cx + c1 * rO1, cy + s1 * rO1, haloR, haloG, haloB, 0.0f);
        setAdditive(verts[vIdx++], cx + c0 * rO0, cy + s0 * rO0, haloR, haloG, haloB, 0.0f);
    }
}

} // namespace

OrbVisualiserItem::OrbVisualiserItem(QQuickItem* parent)
    : QQuickItem(parent) {
    setFlag(ItemHasContents, true);
    initStreaks();
}

void OrbVisualiserItem::initStreaks() {
    constexpr float kGoldenAngle = 2.39996323f;
    for (int i = 0; i < kStreakCount; ++i) {
        const float fi = static_cast<float>(i);
        Streak& s = m_streaks[static_cast<std::size_t>(i)];
        s.angle = std::fmod(fi * kGoldenAngle, static_cast<float>(2.0 * std::numbers::pi));
        s.radiusNorm = std::fmod(fi * 0.2719f + 0.05f, 1.0f);
        s.speed = 0.20f + 0.24f * std::fmod(fi * 0.618f, 1.0f);
        s.length = 10.0f + 18.0f * std::fmod(fi * 0.414f, 1.0f);
        s.thickness = 1.0f + 0.9f * std::fmod(fi * 0.732f, 1.0f);
        s.alpha = 0.42f + 0.48f * std::fmod(fi * 0.517f, 1.0f);
    }
}

void OrbVisualiserItem::setBands(const QVariantList& bands) {
    m_bands = bands;
    const int n = std::min(static_cast<int>(bands.size()), static_cast<int>(m_fft.size()));
    m_fftCount = n;
    for (int i = 0; i < n; ++i) {
        const double v = bands[i].toDouble();
        m_fft[static_cast<std::size_t>(i)] =
            std::isfinite(v) ? static_cast<float>(std::clamp(v, 0.0, 1.0)) : 0.0f;
    }
    emit bandsChanged();
}

void OrbVisualiserItem::setRmsLevel(double rms) {
    const double clamped = std::isfinite(rms) ? std::clamp(rms, 0.0, 1.0) : 0.0;
    if (qFuzzyCompare(1.0 + m_rmsLevel, 1.0 + clamped)) {
        return;
    }
    m_rmsLevel = clamped;
    emit rmsLevelChanged();
}

void OrbVisualiserItem::setColor(const QColor& color) {
    if (m_color == color) {
        return;
    }
    m_color = color;
    emit colorChanged();
    update();
}

void OrbVisualiserItem::setInnerRadius(double radius) {
    const double clamped = std::max(10.0, radius);
    if (qFuzzyCompare(m_innerRadius, clamped)) {
        return;
    }
    m_innerRadius = clamped;
    emit visualChanged();
    update();
}

void OrbVisualiserItem::setMaxBarLength(double length) {
    const double clamped = std::max(8.0, length);
    if (qFuzzyCompare(m_maxBarLength, clamped)) {
        return;
    }
    m_maxBarLength = clamped;
    emit visualChanged();
    update();
}

void OrbVisualiserItem::setIntensityAlpha(double alpha) {
    const double clamped = std::clamp(alpha, 0.0, 1.0);
    if (qFuzzyCompare(1.0 + m_intensityAlpha, 1.0 + clamped)) {
        return;
    }
    m_intensityAlpha = clamped;
    emit visualChanged();
    update();
}

void OrbVisualiserItem::setBeatGlow(double glow) {
    const double clamped = std::clamp(glow, 0.0, 1.0);
    if (qFuzzyCompare(1.0 + m_beatGlow, 1.0 + clamped)) {
        return;
    }
    m_beatGlow = clamped;
    emit visualChanged();
    update();
}

void OrbVisualiserItem::setRippleProgress(double progress) {
    if (qFuzzyCompare(2.0 + m_rippleProgress, 2.0 + progress)) {
        return;
    }
    m_rippleProgress = progress;
    emit visualChanged();
    update();
}

void OrbVisualiserItem::setRippleIntensity(double intensity) {
    const double clamped = std::clamp(intensity, 0.0, 1.0);
    if (qFuzzyCompare(1.0 + m_rippleIntensity, 1.0 + clamped)) {
        return;
    }
    m_rippleIntensity = clamped;
    emit visualChanged();
    update();
}

void OrbVisualiserItem::setParticlesEnabled(bool enabled) {
    if (m_particlesEnabled == enabled) {
        return;
    }
    m_particlesEnabled = enabled;
    emit visualChanged();
    update();
}

void OrbVisualiserItem::setArcsEnabled(bool enabled) {
    if (m_arcsEnabled == enabled) {
        return;
    }
    m_arcsEnabled = enabled;
    emit visualChanged();
    update();
}

void OrbVisualiserItem::setPeaksEnabled(bool enabled) {
    if (m_peaksEnabled == enabled) {
        return;
    }
    m_peaksEnabled = enabled;
    emit visualChanged();
    update();
}

void OrbVisualiserItem::setWavesEnabled(bool enabled) {
    if (m_wavesEnabled == enabled) {
        return;
    }
    m_wavesEnabled = enabled;
    if (!m_wavesEnabled) {
        for (SoundWave& w : m_waves) {
            w.active = false;
        }
    }
    emit visualChanged();
    update();
}

void OrbVisualiserItem::setRotationSpeed(double speed) {
    const double clamped = std::clamp(std::isfinite(speed) ? speed : 1.0, 0.0, 2.50);
    if (qFuzzyCompare(1.0 + m_rotationSpeed, 1.0 + clamped)) {
        return;
    }
    m_rotationSpeed = clamped;
    emit visualChanged();
}

void OrbVisualiserItem::setOuterRotationSpeed(double speed) {
    const double clamped = std::clamp(std::isfinite(speed) ? speed : 1.0, 0.0, 2.50);
    if (qFuzzyCompare(1.0 + m_outerRotationSpeed, 1.0 + clamped)) {
        return;
    }
    m_outerRotationSpeed = clamped;
    emit visualChanged();
}

void OrbVisualiserItem::setOuterRotationDirection(int direction) {
    const int norm = direction >= 0 ? 1 : -1;
    if (m_outerRotationDirection == norm) {
        return;
    }
    m_outerRotationDirection = norm;
    emit visualChanged();
    update();
}

void OrbVisualiserItem::setInnerRotationSpeed(double speed) {
    const double clamped = std::clamp(std::isfinite(speed) ? speed : 1.0, 0.0, 2.50);
    if (qFuzzyCompare(1.0 + m_innerRotationSpeed, 1.0 + clamped)) {
        return;
    }
    m_innerRotationSpeed = clamped;
    emit visualChanged();
}

void OrbVisualiserItem::setInnerRotationDirection(int direction) {
    const int norm = direction < 0 ? -1 : 1;
    if (m_innerRotationDirection == norm) {
        return;
    }
    m_innerRotationDirection = norm;
    emit visualChanged();
    update();
}

void OrbVisualiserItem::setColorSaturation(double saturation) {
    const double clamped = std::clamp(std::isfinite(saturation) ? saturation : 1.0, 0.30, 1.80);
    if (qFuzzyCompare(1.0 + m_colorSaturation, 1.0 + clamped)) {
        return;
    }
    m_colorSaturation = clamped;
    emit visualChanged();
    update();
}

void OrbVisualiserItem::setBarCount(int count) {
    const int norm = (count == 32 || count == 48 || count == 64 || count == 96) ? count : 64;
    if (m_barCount == norm) {
        return;
    }
    m_barCount = norm;
    m_barLevels.fill(0.0f);
    m_peakLevels.fill(0.0f);
    m_peakHoldSec.fill(0.0f);
    m_peakVelocity.fill(0.0f);
    emit visualChanged();
    update();
}

void OrbVisualiserItem::setStageMode(bool stage) {
    if (m_stageMode == stage) {
        return;
    }
    m_stageMode = stage;
    emit visualChanged();
    update();
}

void OrbVisualiserItem::setPlaying(bool playing) {
    if (m_playing == playing) {
        return;
    }
    m_playing = playing;
    emit playingChanged();
}

void OrbVisualiserItem::setKiai(bool kiai) {
    if (m_kiai == kiai) {
        return;
    }
    m_kiai = kiai;
    emit kiaiChanged();
}

void OrbVisualiserItem::pulseParticles(double strength) {
    const float s = static_cast<float>(std::clamp(strength, 0.0, 1.4));
    m_beatBurst = std::min(1.25f, std::max(m_beatBurst * 0.45f, s * (m_kiai ? 1.18f : 0.96f)));
    const float impulse = s * (m_kiai ? 3.2f : 2.0f);
    m_streakBoost = std::min(4.8f, m_streakBoost + impulse);
}

void OrbVisualiserItem::reset() {
    m_barLevels.fill(0.0f);
    m_peakLevels.fill(0.0f);
    m_peakHoldSec.fill(0.0f);
    m_peakVelocity.fill(0.0f);
    m_beatBurst = 0.0f;
    m_transientFlux = 0.0f;
    m_streakBoost = 0.0f;
    m_ringRotation = 0.0f;
    m_innerArcAngle = 0.0f;
    m_outerArcAngle = 1.1f;
    m_prevFft.fill(0.0f);
    m_bandCooldown.fill(0.0f);
    m_waveCooldown = 0.0f;
    for (SoundWave& w : m_waves) {
        w.active = false;
    }
    update();
}

void OrbVisualiserItem::spawnSoundWave(int bin, float pitchNorm, float strength, bool mirrorSide) {
    constexpr float kPi = static_cast<float>(std::numbers::pi);
    constexpr float kTwoPi = static_cast<float>(2.0 * std::numbers::pi);
    const float p = std::clamp(pitchNorm, 0.0f, 1.0f);
    const float s = std::clamp(strength, 0.32f, 1.0f);

    // Pool recycling policy:
    // 1. Prefer any inactive slot (normal path — waves recycle automatically once past exitRadius).
    // 2. Under hyper-dense transients when all kMaxSoundWaves slots are active, recycle the wave
    //    closest to exiting the screen so fresh attacks never drop and visual clutter stays bounded.
    int slot = -1;
    for (int i = 0; i < kMaxSoundWaves; ++i) {
        const int idx = (m_waveCursor + i) % kMaxSoundWaves;
        if (!m_waves[static_cast<std::size_t>(idx)].active) {
            slot = idx;
            break;
        }
    }
    if (slot < 0) {
        float maxProgress = -1.0f;
        for (int i = 0; i < kMaxSoundWaves; ++i) {
            const SoundWave& cand = m_waves[static_cast<std::size_t>(i)];
            const float prog = cand.radiusPx / std::max(1.0f, cand.exitRadius);
            if (prog > maxProgress) {
                maxProgress = prog;
                slot = i;
            }
        }
    }
    if (slot < 0) {
        slot = m_waveCursor;
    }
    m_waveCursor = (slot + 1) % kMaxSoundWaves;
    ++m_waveSeq;

    // Launch directly from the orb rim at the quadrant/angle corresponding to the spiking spectrum bar.
    const float innerR = static_cast<float>(std::max(24.0, m_innerRadius));
    const float startR = innerR + (m_stageMode ? 15.0f : 11.0f);

    // Compute off-screen exit radius past the farthest corner of the host window so every wave
    // travels cleanly beyond the visible screen edge before recycling.
    float exitR = std::max(1150.0f, static_cast<float>(std::hypot(width(), height())) + 420.0f);
    if (QQuickWindow* win = window(); win != nullptr) {
        const QPointF centerScene = mapToScene(QPointF(width() * 0.5, height() * 0.5));
        const double maxDx = std::max(centerScene.x(), static_cast<double>(win->width()) - centerScene.x());
        const double maxDy = std::max(centerScene.y(), static_cast<double>(win->height()) - centerScene.y());
        const float cornerDist = static_cast<float>(std::hypot(maxDx, maxDy));
        exitR = std::max(startR + 360.0f, cornerDist + 110.0f);
    }

    // Align emission angle with the 2-fold mirrored spectrum layout (low bins near poles, highs on flanks).
    const float halfOffset = mirrorSide ? kPi : 0.0f;
    const bool flipInHalf = ((m_waveSeq + bin) & 1) != 0;
    const float localAngle = flipInHalf ? (kPi - p * (kPi * 0.5f)) : (p * (kPi * 0.5f));
    const float jitter = (static_cast<float>((m_waveSeq * 7 + bin * 13) % 11) - 5.0f) * 0.011f;
    float angle = std::fmod(m_ringRotation + halfOffset + localAngle + jitter, kTwoPi);
    if (angle < 0.0f) {
        angle += kTwoPi;
    }

    SoundWave& w = m_waves[static_cast<std::size_t>(slot)];
    w.active = true;
    w.radiusPx = startR;
    w.startRadius = startR;
    w.exitRadius = exitR;
    // Steady Synthesia-style outward travel speed (px/s): bass slightly heavier, highs crisp & brisk.
    const float baseSpeed = m_stageMode ? 430.0f : 350.0f;
    w.speedPx = baseSpeed * (0.86f + 0.30f * p + 0.22f * s) * (m_kiai ? 1.12f : 1.0f);
    w.ageSec = 0.0f;
    w.angle = angle;
    // Low kicks emit wide bold arcs (~46 deg), mids crisp (~30 deg), highs sleek (~19 deg).
    w.baseSweep = (0.76f - 0.44f * p) * (0.88f + 0.22f * s);
    w.strength = s;
    // Pitch-mapped harmonic palette: warm bass -> pure album accent mids -> luminous crystalline highs.
    w.hueShiftDeg = -34.0f + 92.0f * p;
    w.ripples = 2.0f + 3.0f * p;
    w.thickness = (m_stageMode ? 3.2f : 2.5f) * (1.24f - 0.46f * p) * (0.82f + 0.34f * s);
}

void OrbVisualiserItem::step(double dtMs) {
    const double clampedDt = std::clamp(dtMs, 0.0, 60.0);
    const float dtSec = static_cast<float>(clampedDt * 0.001);
    constexpr float kTwoPi = static_cast<float>(2.0 * std::numbers::pi);

    // 1. Adaptive spectral floor & real-time drum transient detector.
    //    Mastered modern tracks often pin raw FFT bins at 0.55..0.85; subtracting a gently tracking
    //    lower-percentile floor restores dramatic valley-to-peak contrast so every beat leaps out!
    if (m_playing && m_fftCount >= 8) {
        std::array<float, 32> sorted{};
        const int activeBins = std::min(m_fftCount, 26);
        for (int i = 0; i < activeBins; ++i) {
            sorted[static_cast<std::size_t>(i)] = m_fft[static_cast<std::size_t>(i)];
        }
        const int p30 = (activeBins * 30) / 100;
        std::nth_element(sorted.begin(), sorted.begin() + p30, sorted.begin() + activeBins);
        const float targetFloor = std::clamp(sorted[static_cast<std::size_t>(p30)] * 0.82f, 0.04f, 0.62f);
        m_spectralFloor += (targetFloor - m_spectralFloor) * (1.0f - std::exp(-dtSec * 4.5f));

        // Instantaneous kick + snare energy derivative (catches double-kicks & off-beat drum fills).
        const float kickE = (m_fft[0] + m_fft[1] + m_fft[2]) / 3.0f;
        const float snareE = (m_fft[6] + m_fft[7] + m_fft[8] + m_fft[9]) / 4.0f;
        const float drumE = 0.62f * kickE + 0.38f * snareE;
        const float delta = std::max(0.0f, drumE - m_prevDrumEnergy);
        m_prevDrumEnergy += (drumE - m_prevDrumEnergy) * (1.0f - std::exp(-dtSec * 14.0f));
        const float fluxKick = std::clamp(delta * 4.8f, 0.0f, 1.0f);
        if (fluxKick > m_transientFlux) {
            m_transientFlux = fluxKick;
        }
    } else {
        m_spectralFloor += (0.12f - m_spectralFloor) * (1.0f - std::exp(-dtSec * 3.0f));
        m_prevDrumEnergy *= std::exp(-dtSec * 8.0f);
    }

    // Crisp exponential decay for beat burst and transient flux.
    m_beatBurst *= std::exp(-dtSec * (m_kiai ? 6.2f : 7.4f));
    if (m_beatBurst < 0.004f) {
        m_beatBurst = 0.0f;
    }
    m_transientFlux *= std::exp(-dtSec * 9.5f);
    if (m_transientFlux < 0.004f) {
        m_transientFlux = 0.0f;
    }

    // 2. High-contrast radial spectrum (32/48/64/96 bars, 2-fold mirrored symmetry so opposite poles
    //    punch in unison on bass kicks while mids & highs ripple vividly across the flanks).
    const int barCount = m_barCount;
    const int halfBars = barCount / 2;
    const int quarterBars = barCount / 4;
    const float barAttack = 1.0f - std::exp(-dtSec * 46.0f);
    const float barDecay = 1.0f - std::exp(-dtSec * 12.5f);

    // Beat-hit contrast envelope: deep sleek valleys between beats, explosive outward surge on hits!
    const float beatDrive = 0.44f + 0.62f * m_beatBurst + 0.36f * m_transientFlux;
    const float kiaiGain = m_kiai ? 1.18f : 1.0f;
    const float floorSub = m_spectralFloor * 0.90f;
    const float invSpan = 1.0f / std::max(0.22f, 1.0f - floorSub);

    std::array<float, kMaxBarCount> rawTargets{};
    for (int i = 0; i < barCount; ++i) {
        float target = 0.0f;
        if (m_playing) {
            const int inHalf = i % halfBars;
            const int mirrored = (inHalf < quarterBars) ? inHalf : (halfBars - 1 - inHalf);
            const float frac =
                static_cast<float>(mirrored) / static_cast<float>(std::max(1, quarterBars - 1));
            if (m_fftCount >= 8) {
                const float pos = frac * static_cast<float>(m_fftCount - 1) * 0.78f;
                const int b0 = std::clamp(static_cast<int>(pos), 0, m_fftCount - 1);
                const int b1 = std::min(b0 + 1, m_fftCount - 1);
                const float f = pos - static_cast<float>(b0);
                const float v = m_fft[static_cast<std::size_t>(b0)] * (1.0f - f) +
                                m_fft[static_cast<std::size_t>(b1)] * f;

                // Subtle high-band lift + deep floor subtraction + 2.05 power expansion = dramatic peaks &
                // valleys!
                const float tilted = std::clamp(v * (0.94f + 0.30f * frac), 0.0f, 1.0f);
                const float rel = std::clamp((tilted - floorSub) * invSpan, 0.0f, 1.0f);
                const float contrast = std::pow(rel, 2.05f);

                // Extra harmonic bass-pole punch on beats so the orb silhouette clearly "hits" the beat.
                const float bassWeight = std::exp(-frac * 3.2f);
                const float beatKick = bassWeight * (0.28f * m_beatBurst + 0.16f * m_transientFlux);
                target = std::clamp((contrast * beatDrive + beatKick) * kiaiGain, 0.0f, 1.0f);
            } else {
                const float wave =
                    0.35f + 0.65f * std::pow(0.5f + 0.5f * std::sin(static_cast<float>(i) * 0.52f +
                                                                    m_ringRotation * 3.0f),
                                             2.0f);
                target = std::clamp(static_cast<float>(m_rmsLevel) * beatDrive * 1.15f * wave, 0.0f, 1.0f);
            }
        }
        rawTargets[static_cast<std::size_t>(i)] = target;
    }

    // Minimal 3-tap shaping (0.12 / 0.76 / 0.12) preserves razor-sharp individual peaks & deep valleys!
    for (int i = 0; i < barCount; ++i) {
        const auto ui = static_cast<std::size_t>(i);
        const int prev = (i + barCount - 1) % barCount;
        const int next = (i + 1) % barCount;
        const float target = 0.12f * rawTargets[static_cast<std::size_t>(prev)] + 0.76f * rawTargets[ui] +
                             0.12f * rawTargets[static_cast<std::size_t>(next)];

        float& cur = m_barLevels[ui];
        cur += (target - cur) * (target > cur ? barAttack : barDecay);
        if (cur < 0.002f) {
            cur = 0.0f;
        }

        // Detached floating peak-hold light cap physics: instant launch -> 95 ms hang -> smooth gravity!
        float& pk = m_peakLevels[ui];
        float& hold = m_peakHoldSec[ui];
        float& vel = m_peakVelocity[ui];
        if (cur >= pk) {
            pk = cur;
            hold = 0.095f;
            vel = 0.0f;
        } else if (hold > 0.0f) {
            hold = std::max(0.0f, hold - dtSec);
        } else {
            vel += 2.35f * dtSec;
            pk = std::max(cur, pk - vel * dtSec);
        }
        if (pk < 0.003f) {
            pk = 0.0f;
            vel = 0.0f;
        }
    }

    // 3. Independent outer-ring (spectrum + outer arcs) & inner-ring orbital arcs rotation + CW/CCW
    // direction.
    const float masterRot = static_cast<float>(m_rotationSpeed);
    const float outerRot = static_cast<float>(m_outerRotationSpeed) * masterRot;
    const float innerRot = static_cast<float>(m_innerRotationSpeed) * masterRot;
    const float outerDir = m_outerRotationDirection >= 0 ? 1.0f : -1.0f;
    const float innerDir = m_innerRotationDirection < 0 ? -1.0f : 1.0f;
    const float beatSpinBoost = m_beatBurst * (m_kiai ? 1.55f : 0.95f);

    const float specSpeed =
        (m_playing ? ((m_kiai ? 0.30f : 0.14f) + beatSpinBoost * 0.16f) : 0.025f) * outerRot * outerDir;
    m_ringRotation = std::fmod(m_ringRotation + dtSec * specSpeed, kTwoPi);
    if (m_ringRotation < 0.0f) {
        m_ringRotation += kTwoPi;
    }

    const float innerArcSpeed =
        (m_playing ? ((m_kiai ? 1.05f : 0.58f) + beatSpinBoost * 0.95f) : 0.10f) * innerRot * innerDir;
    m_innerArcAngle = std::fmod(m_innerArcAngle + dtSec * innerArcSpeed, kTwoPi);
    if (m_innerArcAngle < 0.0f) {
        m_innerArcAngle += kTwoPi;
    }

    const float outerArcSpeed =
        (m_playing ? ((m_kiai ? 0.72f : 0.38f) + beatSpinBoost * 0.65f) : 0.07f) * outerRot * outerDir;
    m_outerArcAngle = std::fmod(m_outerArcAngle + dtSec * outerArcSpeed, kTwoPi);
    if (m_outerArcAngle < 0.0f) {
        m_outerArcAngle += kTwoPi;
    }

    // 4. Radial kinetic light shards shooting outward with beat momentum.
    if (m_particlesEnabled) {
        const float baseMult = m_playing ? (m_kiai ? 1.80f : 1.05f) : 0.12f;
        const float velMult = baseMult + m_streakBoost;
        for (Streak& s : m_streaks) {
            s.radiusNorm += s.speed * velMult * dtSec;
            if (s.radiusNorm >= 1.0f) {
                s.radiusNorm -= 1.0f;
                s.angle = std::fmod(s.angle + 0.91f, kTwoPi);
            }
        }
        m_streakBoost *= std::exp(-dtSec * 4.8f);
        if (m_streakBoost < 0.005f) {
            m_streakBoost = 0.0f;
        }
    }

    // 5. Full-spectrum transient onset detector -> radial Synthesia-style sound waves flying off-screen.
    if (m_wavesEnabled) {
        m_waveCooldown = std::max(0.0f, m_waveCooldown - dtSec);
        for (float& cd : m_bandCooldown) {
            cd = std::max(0.0f, cd - dtSec);
        }
        if (m_playing && m_fftCount >= 12) {
            const float emaAlpha = 1.0f - std::exp(-dtSec * 10.5f);
            const float baseThresh = 0.052f + 0.048f * m_spectralFloor;
            const int hiBin = std::min(m_fftCount - 1, 29);

            std::array<float, 32> flux{};
            for (int b = 0; b <= hiBin; ++b) {
                const auto ub = static_cast<std::size_t>(b);
                const float cur = m_fft[ub];
                flux[ub] = std::max(0.0f, cur - m_prevFft[ub]);
                m_prevFft[ub] += (cur - m_prevFft[ub]) * emaAlpha;
            }

            // Collect up to 3 distinct simultaneous transient peaks across the spectrum (e.g. kick +
            // piano chord + hi-hat hitting on the same beat all launch simultaneously!).
            struct PeakCand {
                int bin = -1;
                float score = 0.0f;
                float excess = 0.0f;
            };
            std::array<PeakCand, 3> topPeaks{};
            for (int b = 0; b <= hiBin; ++b) {
                const auto ub = static_cast<std::size_t>(b);
                if (m_bandCooldown[ub] > 0.0f) {
                    continue;
                }
                const float cur = m_fft[ub];
                const float f = flux[ub];
                // Lower threshold slightly in highs where FFT energy is naturally lighter.
                const float binThresh = baseThresh * (b >= 18 ? 0.78f : 1.0f);
                const float minMag = (b >= 18) ? 0.09f : 0.13f;
                if (cur <= minMag || f <= binThresh) {
                    continue;
                }
                const bool localFluxMax =
                    (b == 0 || f >= flux[ub - 1] * 0.98f) && (b == hiBin || f >= flux[ub + 1] * 0.98f);
                if (!localFluxMax) {
                    continue;
                }
                const float score = (f - binThresh) * 1.4f + cur * 0.15f;
                // Keep peaks separated by at least 2 bins so one drum hit doesn't spam adjacent bins.
                bool merged = false;
                for (PeakCand& tp : topPeaks) {
                    if (tp.bin >= 0 && std::abs(tp.bin - b) <= 2) {
                        if (score > tp.score) {
                            tp = {b, score, f - binThresh};
                        }
                        merged = true;
                        break;
                    }
                }
                if (!merged) {
                    int minSlot = 0;
                    for (int k = 1; k < 3; ++k) {
                        if (topPeaks[static_cast<std::size_t>(k)].score <
                            topPeaks[static_cast<std::size_t>(minSlot)].score) {
                            minSlot = k;
                        }
                    }
                    if (score > topPeaks[static_cast<std::size_t>(minSlot)].score) {
                        topPeaks[static_cast<std::size_t>(minSlot)] = {b, score, f - binThresh};
                    }
                }
            }

            if (m_waveCooldown <= 0.0f) {
                int launched = 0;
                for (const PeakCand& tp : topPeaks) {
                    if (tp.bin < 0) {
                        continue;
                    }
                    const auto ub = static_cast<std::size_t>(tp.bin);
                    const float pitchNorm =
                        static_cast<float>(tp.bin) / static_cast<float>(std::max(1, hiBin));
                    const float strength = std::clamp(tp.excess * 4.2f + m_fft[ub] * 0.45f, 0.34f, 1.0f);
                    const bool mirrorSide = ((m_waveSeq + tp.bin) & 2) != 0;
                    spawnSoundWave(tp.bin, pitchNorm, strength, mirrorSide);
                    // Strong bass/kick transients also launch the opposite symmetric pole for punch.
                    if (tp.bin <= 3 && strength > 0.68f) {
                        spawnSoundWave(tp.bin, pitchNorm, strength * 0.85f, !mirrorSide);
                    }
                    m_bandCooldown[ub] = (tp.bin <= 4) ? 0.13f : 0.095f;
                    ++launched;
                }
                if (launched > 0) {
                    m_waveCooldown = m_kiai ? 0.032f : 0.042f;
                }
            }
        } else {
            const float decay = std::exp(-dtSec * 6.0f);
            for (float& v : m_prevFft) {
                v *= decay;
            }
        }

        for (SoundWave& w : m_waves) {
            if (!w.active) {
                continue;
            }
            w.ageSec += dtSec;
            // Subtle initial launch punch off the rim, then steady Synthesia-style outward cruise.
            const float launchBoost = 1.0f + 0.38f * std::exp(-w.ageSec * 7.5f);
            w.radiusPx += w.speedPx * launchBoost * dtSec;
            if (w.radiusPx > w.exitRadius) {
                w.active = false; // Completely off-screen -> recycle slot cleanly
            }
        }
    }

    update();
}

QSGNode* OrbVisualiserItem::updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData* /*data*/) {
    auto* node = static_cast<QSGGeometryNode*>(oldNode);
    if (node == nullptr) {
        node = new QSGGeometryNode();
        auto* geom = new QSGGeometry(QSGGeometry::defaultAttributes_ColoredPoint2D(), 0);
        geom->setDrawingMode(QSGGeometry::DrawTriangles);
        node->setGeometry(geom);
        node->setFlag(QSGNode::OwnsGeometry);

        auto* mat = new QSGVertexColorMaterial();
        mat->setFlag(QSGMaterial::Blending, true);
        node->setMaterial(mat);
        node->setFlag(QSGNode::OwnsMaterial);
    }

    const bool drawRipple = m_rippleProgress >= 0.0 && m_rippleProgress < 1.0 && m_rippleIntensity > 0.005;
    const int streakCount = m_particlesEnabled ? (m_stageMode ? kStreakCount : 16) : 0;
    int waveArcDraws = 0;
    if (m_wavesEnabled) {
        for (const SoundWave& w : m_waves) {
            if (w.active) {
                ++waveArcDraws;
            }
        }
    }

    // Single-draw-call geometry budget ("Nova Core" 6 layers):
    // - Layer 1: Tight Gaussian neon beat aura (kAuraSegments * kAuraRings * 6)
    // - Layer 2: Dual counter-rotating precision orbital arcs (inner 3x24 + outer 2x28 quads)
    // - Layer 3: 64 high-contrast sculpted bars (wide soft glow 6 + crisp dual-tone capsule 9 = 15 verts/bar)
    // - Layer 4: 64 floating detached peak-hold diamond caps (6 verts/bar)
    // - Layer 5: On-beat shockwave ring (kRippleSegments * 12) + kinetic radial shards (streakCount * 6)
    // - Layer 6: Melodic note-triggered radiating acoustic sound waves (waveArcDraws * kWaveArcSegs * 12)
    const int barCount = m_barCount;
    const int auraVerts = kAuraSegments * kAuraRings * 6;
    const int arcVerts =
        m_arcsEnabled ? ((kInnerArcCount * kInnerArcSegs + kOuterArcCount * kOuterArcSegs) * 6) : 0;
    const int barVerts = barCount * (6 + 9);
    const int peakVerts = m_peaksEnabled ? (barCount * 6) : 0;
    const int rippleVerts = drawRipple ? (kRippleSegments * 2 * 6) : 0;
    const int streakVerts = streakCount * 6;
    const int waveVerts = waveArcDraws * kWaveArcSegs * 2 * 6;
    const int totalVerts =
        auraVerts + arcVerts + barVerts + peakVerts + rippleVerts + streakVerts + waveVerts;

    QSGGeometry* geom = node->geometry();
    if (geom->vertexCount() != totalVerts) {
        geom->allocate(totalVerts);
    }

    auto* verts = geom->vertexDataAsColoredPoint2D();
    const float cx = static_cast<float>(width() * 0.5);
    const float cy = static_cast<float>(height() * 0.5);
    const float innerR = static_cast<float>(m_innerRadius);
    const float maxLen = static_cast<float>(m_maxBarLength);
    constexpr float kTwoPi = static_cast<float>(2.0 * std::numbers::pi);
    const float satScale = static_cast<float>(m_colorSaturation);

    // Rich harmonic 3-stop neon palette derived automatically from the album cover accent!
    float primaryR = 1.0f;
    float primaryG = 0.40f;
    float primaryB = 0.72f;
    harmonicAccent(m_color, 0.0f, 0.08f, satScale, primaryR, primaryG, primaryB);

    float prismR = 0.45f;
    float prismG = 0.85f;
    float prismB = 1.0f;
    harmonicAccent(m_color, +42.0f, 0.22f, satScale, prismR, prismG, prismB);

    float tipR = 1.0f;
    float tipG = 0.94f;
    float tipB = 0.98f;
    harmonicAccent(m_color, +18.0f, 0.72f, satScale, tipR, tipG, tipB);

    float counterR = 0.60f;
    float counterG = 0.72f;
    float counterB = 1.0f;
    harmonicAccent(m_color, -40.0f, 0.24f, satScale, counterR, counterG, counterB);

    const float glow = static_cast<float>(m_beatGlow);
    const float rms = static_cast<float>(m_rmsLevel);
    const float visAlpha = static_cast<float>(std::clamp(m_intensityAlpha, 0.40, 1.0));
    const float burst = std::clamp(m_beatBurst, 0.0f, 1.25f);
    int vIdx = 0;

    // -------------------------------------------------------------------------
    // Layer 1: Tight, Energetic Neon Beat Aura (breathes sharply with beat burst)
    // -------------------------------------------------------------------------
    {
        const float auraPeak = (m_stageMode ? 0.34f : 0.27f) *
                               (0.42f + burst * 0.72f + glow * 0.45f + rms * 0.25f + (m_kiai ? 0.30f : 0.0f));
        const float auraSpread = innerR * (m_stageMode ? 0.65f : 0.44f) * (1.0f + burst * 0.18f);
        const float rStart = innerR * 0.96f;

        std::array<float, kAuraRings + 1> ringR{};
        std::array<float, kAuraRings + 1> ringI{};
        for (int r = 0; r <= kAuraRings; ++r) {
            const float t = static_cast<float>(r) / static_cast<float>(kAuraRings);
            ringR[static_cast<std::size_t>(r)] = rStart + auraSpread * t;
            ringI[static_cast<std::size_t>(r)] =
                (r == kAuraRings) ? 0.0f : (auraPeak * std::exp(-4.2f * t * t));
        }

        const float stepA = kTwoPi / static_cast<float>(kAuraSegments);
        for (int s = 0; s < kAuraSegments; ++s) {
            const float a0 = static_cast<float>(s) * stepA;
            const float a1 = static_cast<float>(s + 1) * stepA;
            const float c0 = std::cos(a0);
            const float s0 = std::sin(a0);
            const float c1 = std::cos(a1);
            const float s1 = std::sin(a1);
            for (int r = 0; r < kAuraRings; ++r) {
                const float ri = ringR[static_cast<std::size_t>(r)];
                const float ro = ringR[static_cast<std::size_t>(r + 1)];
                const float ii = ringI[static_cast<std::size_t>(r)];
                const float io = ringI[static_cast<std::size_t>(r + 1)];

                setAdditive(verts[vIdx++], cx + c0 * ri, cy + s0 * ri, primaryR, primaryG, primaryB, ii);
                setAdditive(verts[vIdx++], cx + c1 * ri, cy + s1 * ri, primaryR, primaryG, primaryB, ii);
                setAdditive(verts[vIdx++], cx + c0 * ro, cy + s0 * ro, primaryR, primaryG, primaryB, io);

                setAdditive(verts[vIdx++], cx + c1 * ri, cy + s1 * ri, primaryR, primaryG, primaryB, ii);
                setAdditive(verts[vIdx++], cx + c1 * ro, cy + s1 * ro, primaryR, primaryG, primaryB, io);
                setAdditive(verts[vIdx++], cx + c0 * ro, cy + s0 * ro, primaryR, primaryG, primaryB, io);
            }
        }
    }

    // -------------------------------------------------------------------------
    // Layer 2: Dual Counter-Rotating Precision Orbital Comet Arcs (Arcaea / osu! HUD elegance)
    // -------------------------------------------------------------------------
    if (m_arcsEnabled) {
        // Inner orbital ring: 3 sleek clockwise comet arcs with a crisp negative-space channel outside the
        // rim.
        const float innerArcR = innerR + (m_stageMode ? 7.5f : 5.5f) + burst * (m_stageMode ? 3.5f : 2.2f);
        const float innerArcHW = m_stageMode ? 2.1f : 1.55f;
        const float innerArcSweep = 1.18f + burst * 0.22f; // ~68..80 deg
        const float innerPeakI =
            (m_playing ? (0.64f + burst * 0.34f + (m_kiai ? 0.18f : 0.0f)) : 0.28f) * visAlpha;
        const bool innerReverse = m_innerRotationDirection < 0;
        for (int a = 0; a < kInnerArcCount; ++a) {
            const float startA =
                m_innerArcAngle + static_cast<float>(a) * (kTwoPi / static_cast<float>(kInnerArcCount));
            emitCometArc(verts, vIdx, cx, cy, innerArcR, innerArcHW, startA, innerArcSweep, kInnerArcSegs,
                         primaryR, primaryG, primaryB, tipR, tipG, tipB, innerPeakI, innerReverse);
        }

        // Outer orbital ring: 2 wider iridescent harmonic arcs floating outside bars.
        const float outerArcR =
            innerR + maxLen * (m_stageMode ? 0.74f : 0.68f) + burst * (m_stageMode ? 12.0f : 7.5f);
        const float outerArcHW = m_stageMode ? 1.95f : 1.40f;
        const float outerArcSweep = 1.42f + burst * 0.25f; // ~81..95 deg
        const float outerPeakI =
            (m_playing ? (0.46f + burst * 0.34f + (m_kiai ? 0.20f : 0.0f)) : 0.16f) * visAlpha;
        const bool outerReverse = m_outerRotationDirection < 0;
        for (int a = 0; a < kOuterArcCount; ++a) {
            const float startA =
                m_outerArcAngle + static_cast<float>(a) * (kTwoPi / static_cast<float>(kOuterArcCount));
            emitCometArc(verts, vIdx, cx, cy, outerArcR, outerArcHW, startA, outerArcSweep, kOuterArcSegs,
                         counterR, counterG, counterB, prismR, prismG, prismB, outerPeakI, outerReverse);
        }
    }

    // -------------------------------------------------------------------------
    // Layer 3: High-Contrast Dual-Tone Sculpted Spectrum Blades + Soft Neon Under-Glow
    // -------------------------------------------------------------------------
    const float stepA = kTwoPi / static_cast<float>(barCount);
    const float barGapR = innerR + (m_stageMode ? 13.0f : 9.2f);
    const float chord = innerR * std::sqrt(2.0f * (1.0f - std::cos(stepA)));
    const float barHalfW = std::clamp(chord * 0.26f, 1.15f, m_stageMode ? 5.2f : 3.6f);
    const float glowHalfW = barHalfW * 2.15f;

    for (int i = 0; i < barCount; ++i) {
        const float amp = m_barLevels[static_cast<std::size_t>(i)];
        const float angle = static_cast<float>(i) * stepA + m_ringRotation;
        const float ca = std::cos(angle);
        const float sa = std::sin(angle);

        // Subtle iridescent hue blend around the ring so opposing quadrants shimmer with depth.
        const float quadWave = 0.5f + 0.5f * std::sin(static_cast<float>(i) * stepA * 2.0f);
        const float rootR = primaryR * (1.0f - 0.35f * quadWave) + prismR * (0.35f * quadWave);
        const float rootG = primaryG * (1.0f - 0.35f * quadWave) + prismG * (0.35f * quadWave);
        const float rootB = primaryB * (1.0f - 0.35f * quadWave) + prismB * (0.35f * quadWave);

        const float minRestLen = m_playing ? (m_stageMode ? 3.6f : 2.5f) : (m_stageMode ? 2.4f : 1.7f);
        const float bodyLen = minRestLen + maxLen * amp;
        const float capLen = barHalfW * 0.72f;

        const float bx = cx + ca * barGapR;
        const float by = cy + sa * barGapR;
        const float tx = bx + ca * bodyLen;
        const float ty = by + sa * bodyLen;
        const float apexX = tx + ca * capLen;
        const float apexY = ty + sa * capLen;

        // 3a. Soft wide neon bloom behind tall energetic bars (zero bloom on quiet valleys = crisp contrast!)
        const float gx = -sa * glowHalfW;
        const float gy = ca * glowHalfW;
        const float gLen = bodyLen * 1.14f;
        const float gtx = bx + ca * gLen;
        const float gty = by + sa * gLen;
        const float bloomI = (amp * amp) * (0.28f + 0.18f * burst) * visAlpha;

        setAdditive(verts[vIdx++], bx - gx, by - gy, rootR, rootG, rootB, bloomI);
        setAdditive(verts[vIdx++], bx + gx, by + gy, rootR, rootG, rootB, bloomI);
        setAdditive(verts[vIdx++], gtx - gx * 0.7f, gty - gy * 0.7f, prismR, prismG, prismB, 0.0f);

        setAdditive(verts[vIdx++], bx + gx, by + gy, rootR, rootG, rootB, bloomI);
        setAdditive(verts[vIdx++], gtx + gx * 0.7f, gty + gy * 0.7f, prismR, prismG, prismB, 0.0f);
        setAdditive(verts[vIdx++], gtx - gx * 0.7f, gty - gy * 0.7f, prismR, prismG, prismB, 0.0f);

        // 3b. Crisp sculpted luminous bar blade (quadratic brightness jump on peaks!)
        const float px = -sa * barHalfW;
        const float py = ca * barHalfW;
        const float baseI = (0.18f + 0.56f * amp) * visAlpha;
        const float tipI = (0.24f + 0.74f * std::pow(amp, 0.78f)) * visAlpha;

        setAdditive(verts[vIdx++], bx - px, by - py, rootR, rootG, rootB, baseI);
        setAdditive(verts[vIdx++], bx + px, by + py, rootR, rootG, rootB, baseI);
        setAdditive(verts[vIdx++], tx - px * 0.86f, ty - py * 0.86f, tipR, tipG, tipB, tipI);

        setAdditive(verts[vIdx++], bx + px, by + py, rootR, rootG, rootB, baseI);
        setAdditive(verts[vIdx++], tx + px * 0.86f, ty + py * 0.86f, tipR, tipG, tipB, tipI);
        setAdditive(verts[vIdx++], tx - px * 0.86f, ty - py * 0.86f, tipR, tipG, tipB, tipI);

        // Luminous tapered blade apex
        setAdditive(verts[vIdx++], tx - px * 0.86f, ty - py * 0.86f, tipR, tipG, tipB, tipI);
        setAdditive(verts[vIdx++], tx + px * 0.86f, ty + py * 0.86f, tipR, tipG, tipB, tipI);
        setAdditive(verts[vIdx++], apexX, apexY, tipR, tipG, tipB, tipI * 0.60f);
    }

    // -------------------------------------------------------------------------
    // Layer 4: Floating Detached Peak-Hold Luminous Caps (gravity constellation!)
    // -------------------------------------------------------------------------
    if (m_peaksEnabled) {
        const float dotHalfW = barHalfW * 1.05f;
        const float dotRadial = m_stageMode ? 3.5f : 2.6f;
        const float dotGap = m_stageMode ? 8.0f : 5.6f;
        for (int i = 0; i < barCount; ++i) {
            const float pk = m_peakLevels[static_cast<std::size_t>(i)];
            const float angle = static_cast<float>(i) * stepA + m_ringRotation;
            const float ca = std::cos(angle);
            const float sa = std::sin(angle);
            const float px = -sa * dotHalfW;
            const float py = ca * dotHalfW;

            const float rCenter = barGapR + dotGap + maxLen * pk;
            const float rIn = rCenter - dotRadial * 0.5f;
            const float rOut = rCenter + dotRadial * 0.5f;

            // Only shine visibly when lifted above quiet rest; glows white-hot at high peaks!
            const float dotI = pk > 0.06f ? std::clamp((0.26f + 0.72f * pk) * visAlpha, 0.0f, 0.96f) : 0.0f;

            const float ix = cx + ca * rIn;
            const float iy = cy + sa * rIn;
            const float ox = cx + ca * rOut;
            const float oy = cy + sa * rOut;

            setAdditive(verts[vIdx++], ix - px, iy - py, tipR, tipG, tipB, dotI);
            setAdditive(verts[vIdx++], ix + px, iy + py, tipR, tipG, tipB, dotI);
            setAdditive(verts[vIdx++], ox - px, oy - py, 1.0f, 1.0f, 1.0f, dotI);

            setAdditive(verts[vIdx++], ix + px, iy + py, tipR, tipG, tipB, dotI);
            setAdditive(verts[vIdx++], ox + px, oy + py, 1.0f, 1.0f, 1.0f, dotI);
            setAdditive(verts[vIdx++], ox - px, oy - py, 1.0f, 1.0f, 1.0f, dotI);
        }
    }

    // -------------------------------------------------------------------------
    // Layer 5a: Crisp On-Beat Shockwave Ring (fires dead-on the heard beat!)
    // -------------------------------------------------------------------------
    if (drawRipple) {
        const float u = static_cast<float>(m_rippleProgress);
        const float eq = 1.0f - std::pow(1.0f - u, 3.8f);
        const float maxTravel = innerR * (m_stageMode ? 0.68f : 0.44f);
        const float rCrest = innerR + eq * maxTravel;
        const float bandHalfW = (m_stageMode ? 4.0f : 2.8f) * (0.90f + 0.35f * eq);
        const float rIn = std::max(innerR * 0.98f, rCrest - bandHalfW * 1.45f);
        const float rOut = rCrest + bandHalfW * 0.75f;
        const float crestI =
            static_cast<float>(m_rippleIntensity) * std::pow(1.0f - eq, 1.20f) * (m_kiai ? 0.62f : 0.42f);

        const float rStep = kTwoPi / static_cast<float>(kRippleSegments);
        for (int s = 0; s < kRippleSegments; ++s) {
            const float a0 = static_cast<float>(s) * rStep;
            const float a1 = static_cast<float>(s + 1) * rStep;
            const float c0 = std::cos(a0);
            const float s0 = std::sin(a0);
            const float c1 = std::cos(a1);
            const float s1 = std::sin(a1);

            setAdditive(verts[vIdx++], cx + c0 * rIn, cy + s0 * rIn, primaryR, primaryG, primaryB, 0.0f);
            setAdditive(verts[vIdx++], cx + c1 * rIn, cy + s1 * rIn, primaryR, primaryG, primaryB, 0.0f);
            setAdditive(verts[vIdx++], cx + c0 * rCrest, cy + s0 * rCrest, tipR, tipG, tipB, crestI);

            setAdditive(verts[vIdx++], cx + c1 * rIn, cy + s1 * rIn, primaryR, primaryG, primaryB, 0.0f);
            setAdditive(verts[vIdx++], cx + c1 * rCrest, cy + s1 * rCrest, tipR, tipG, tipB, crestI);
            setAdditive(verts[vIdx++], cx + c0 * rCrest, cy + s0 * rCrest, tipR, tipG, tipB, crestI);

            setAdditive(verts[vIdx++], cx + c0 * rCrest, cy + s0 * rCrest, tipR, tipG, tipB, crestI);
            setAdditive(verts[vIdx++], cx + c1 * rCrest, cy + s1 * rCrest, tipR, tipG, tipB, crestI);
            setAdditive(verts[vIdx++], cx + c0 * rOut, cy + s0 * rOut, tipR, tipG, tipB, 0.0f);

            setAdditive(verts[vIdx++], cx + c1 * rCrest, cy + s1 * rCrest, tipR, tipG, tipB, crestI);
            setAdditive(verts[vIdx++], cx + c1 * rOut, cy + s1 * rOut, tipR, tipG, tipB, 0.0f);
            setAdditive(verts[vIdx++], cx + c0 * rOut, cy + s0 * rOut, tipR, tipG, tipB, 0.0f);
        }
    }

    // -------------------------------------------------------------------------
    // Layer 5b: Kinetic Radial Star-Shards (bursting outward on every beat!)
    // -------------------------------------------------------------------------
    if (streakCount > 0) {
        const float maxOrbit = innerR * (m_stageMode ? 0.96f : 0.54f);
        const float baseI = (m_playing ? 0.66f : 0.14f) * (m_kiai ? 1.32f : 1.0f);
        for (int i = 0; i < streakCount; ++i) {
            const Streak& s = m_streaks[static_cast<std::size_t>(i)];
            const float lifeFade = std::sin(s.radiusNorm * static_cast<float>(std::numbers::pi));
            const float rTail = innerR * 1.14f + s.radiusNorm * maxOrbit;
            const float stretch = s.length * (m_stageMode ? 1.20f : 0.72f) * (0.75f + 0.42f * m_streakBoost);
            const float rHead = rTail + stretch;
            const float ca = std::cos(s.angle);
            const float sa = std::sin(s.angle);
            const float hw = s.thickness * (m_stageMode ? 0.90f : 0.68f);
            const float px = -sa * hw;
            const float py = ca * hw;

            const float headI = std::clamp(baseI * s.alpha * lifeFade, 0.0f, 0.90f);
            const float tx = cx + ca * rTail;
            const float ty = cy + sa * rTail;
            const float hx = cx + ca * rHead;
            const float hy = cy + sa * rHead;

            setAdditive(verts[vIdx++], tx - px, ty - py, prismR, prismG, prismB, 0.0f);
            setAdditive(verts[vIdx++], tx + px, ty + py, prismR, prismG, prismB, 0.0f);
            setAdditive(verts[vIdx++], hx - px * 0.35f, hy - py * 0.35f, tipR, tipG, tipB, headI);

            setAdditive(verts[vIdx++], tx + px, ty + py, prismR, prismG, prismB, 0.0f);
            setAdditive(verts[vIdx++], hx + px * 0.35f, hy + py * 0.35f, tipR, tipG, tipB, headI);
            setAdditive(verts[vIdx++], hx - px * 0.35f, hy - py * 0.35f, tipR, tipG, tipB, headI);
        }
    }

    // -------------------------------------------------------------------------
    // Layer 6: Full-Spectrum Radial Synthesia-Style Outward Sound Waves
    //          (every transient launches off the orb rim and flies past the screen edge!)
    // -------------------------------------------------------------------------
    if (waveArcDraws > 0) {
        for (const SoundWave& w : m_waves) {
            if (!w.active) {
                continue;
            }
            const float travelSpan = std::max(1.0f, w.exitRadius - w.startRadius);
            const float distFromRim = std::max(0.0f, w.radiusPx - w.startRadius);
            const float travelFrac = std::clamp(distFromRim / travelSpan, 0.0f, 1.0f);

            // Instant crisp emergence off the rim, sustained readability all the way across the screen,
            // then a smooth fade-out only past the off-screen margin right before automatic recycling.
            const float attack = std::clamp(distFromRim / 28.0f, 0.0f, 1.0f);
            const float sustain = 1.0f - 0.34f * travelFrac;
            const float edgeOut =
                (travelFrac > 0.90f) ? std::clamp((1.0f - travelFrac) / 0.10f, 0.0f, 1.0f) : 1.0f;
            const float alphaEnv = attack * sustain * edgeOut;

            // Gentle angular taper with distance so physical arc length widens gracefully like a real
            // propagating sound wave without swallowing the entire viewport at large radii.
            const float radiusRatio = w.startRadius / std::max(w.startRadius, w.radiusPx);
            const float sweep = w.baseSweep * std::pow(radiusRatio, 0.38f);

            float waveHaloR = primaryR;
            float waveHaloG = primaryG;
            float waveHaloB = primaryB;
            harmonicAccent(m_color, w.hueShiftDeg, 0.06f, satScale, waveHaloR, waveHaloG, waveHaloB);

            float waveCrestR = tipR;
            float waveCrestG = tipG;
            float waveCrestB = tipB;
            harmonicAccent(m_color, w.hueShiftDeg * 0.55f, 0.42f, satScale, waveCrestR, waveCrestG,
                           waveCrestB);

            const float innerHW = w.thickness * 3.10f * (1.0f + 0.22f * travelFrac);
            const float outerHW = w.thickness * 0.96f * (1.0f + 0.14f * travelFrac);
            const float rippleAmp = (0.55f + 0.75f * w.strength) * (1.0f - 0.35f * travelFrac);
            const float peakI = std::clamp(
                (0.50f + 0.42f * w.strength) * alphaEnv * visAlpha * (m_kiai ? 1.15f : 1.0f), 0.0f, 0.94f);

            emitAcousticWaveArc(verts, vIdx, cx, cy, w.radiusPx, innerHW, outerHW, w.angle, sweep, w.ripples,
                                rippleAmp, w.ageSec * 7.2f, kWaveArcSegs, waveHaloR, waveHaloG, waveHaloB,
                                waveCrestR, waveCrestG, waveCrestB, peakI);
        }
    }

    node->markDirty(QSGNode::DirtyGeometry);
    return node;
}

} // namespace opus::ui
