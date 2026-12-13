// SPDX-License-Identifier: GPL-3.0-or-later
#include "KiaiLightsItem.h"

#include <QtQuick/QSGGeometry>
#include <QtQuick/QSGGeometryNode>
#include <QtQuick/QSGVertexColorMaterial>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace opus::ui {

namespace {

constexpr int kDomeAngles = 36;
constexpr int kDomeRings = 7;
constexpr int kCornerAngles = 20;
constexpr int kCornerRings = 4;
constexpr int kHorizonAngles = 28;
constexpr int kHorizonRings = 5;
constexpr int kRimSegments = 16;
constexpr int kBeamsPerSide = 3;
constexpr int kBeamSlices = 6;
constexpr int kBeamLongSteps = 4;
constexpr int kAuroraRibbons = 3;
constexpr int kAuroraCols = 44;
constexpr int kAuroraBands = 5;
constexpr int kFlareCols = 28;
constexpr int kFlareRows = 4;
constexpr int kRingSegs = 64;
constexpr int kHaloSegs = 12;
constexpr int kVertsPerStar = kHaloSegs * 3 + 30 + 60;

/// Hardware-additive premultiplied vertex (`ONE, ONE_MINUS_SRC_ALPHA` with `a = 0` -> `dst + src`).
inline void setAdditive(QSGGeometry::ColoredPoint2D& v, float x, float y, float r, float g, float b,
                        float intensity) {
    const float k = std::clamp(intensity, 0.0f, 1.0f);
    v.set(x, y, static_cast<std::uint8_t>(std::lround(std::clamp(r * k, 0.0f, 1.0f) * 255.0f)),
          static_cast<std::uint8_t>(std::lround(std::clamp(g * k, 0.0f, 1.0f) * 255.0f)),
          static_cast<std::uint8_t>(std::lround(std::clamp(b * k, 0.0f, 1.0f) * 255.0f)), 0u);
}

/// Derives a rich, cover-faithful harmonic tint matching Opus's OrbVisualiserItem palette.
void harmonicAccent(const QColor& base, float hueShiftDeg, float liftWhite, float& outR, float& outG,
                    float& outB) {
    float h = 0.0f;
    float s = 0.0f;
    float l = 0.0f;
    base.getHslF(&h, &s, &l);
    if (h < 0.0f) {
        h = 0.60f;
        s = 0.24f;
        l = 0.76f;
    }
    const bool mutedBase = (s < 0.26f);
    h = std::fmod(h + hueShiftDeg / 360.0f + 1.0f, 1.0f);
    if (mutedBase) {
        s = std::clamp(s * 1.15f, 0.12f, 0.44f);
        l = std::clamp(std::max(l, 0.66f), 0.58f, 0.84f);
    } else {
        s = std::clamp(std::max(s, 0.58f), 0.34f, 0.94f);
        l = std::clamp(std::max(l, 0.56f), 0.50f, 0.78f);
    }
    const QColor c = QColor::fromHslF(h, s, l);
    outR = static_cast<float>(c.redF()) * (1.0f - liftWhite) + liftWhite;
    outG = static_cast<float>(c.greenF()) * (1.0f - liftWhite) + liftWhite;
    outB = static_cast<float>(c.blueF()) * (1.0f - liftWhite) + liftWhite;
}

/// Emits one smooth half-elliptical 2D Gaussian bloom dome anchored along the left or right edge.
void emitSideGaussianDome(QSGGeometry::ColoredPoint2D* verts, int& vIdx, float cx, float cy, float rx,
                          float ry, bool isRight, float coreR, float coreG, float coreB, float edgeR,
                          float edgeG, float edgeB, float peakIntensity) {
    if (peakIntensity <= 0.001f || rx <= 1.0f || ry <= 1.0f) {
        return;
    }
    constexpr float kHalfPi = static_cast<float>(0.5 * std::numbers::pi);
    constexpr float kPi = static_cast<float>(std::numbers::pi);
    const float startA = isRight ? kHalfPi : -kHalfPi;
    const float stepA = kPi / static_cast<float>(kDomeAngles);

    std::array<float, kDomeRings + 1> ringT{};
    std::array<float, kDomeRings + 1> ringI{};
    for (int r = 0; r <= kDomeRings; ++r) {
        const float t = static_cast<float>(r) / static_cast<float>(kDomeRings);
        ringT[static_cast<std::size_t>(r)] = t;
        const float g = std::exp(-3.05f * t * t);
        const float edgeFade = (r == kDomeRings) ? 0.0f : (1.0f - t * t * t);
        ringI[static_cast<std::size_t>(r)] = peakIntensity * g * edgeFade;
    }

    for (int s = 0; s < kDomeAngles; ++s) {
        const float a0 = startA + static_cast<float>(s) * stepA;
        const float a1 = startA + static_cast<float>(s + 1) * stepA;
        const float c0 = std::cos(a0);
        const float s0 = std::sin(a0);
        const float c1 = std::cos(a1);
        const float s1 = std::sin(a1);

        const float topAtt0 = (s0 < 0.0f) ? (1.0f - 0.24f * (-s0) * (-s0)) : 1.0f;
        const float topAtt1 = (s1 < 0.0f) ? (1.0f - 0.24f * (-s1) * (-s1)) : 1.0f;

        for (int r = 0; r < kDomeRings; ++r) {
            const float t0 = ringT[static_cast<std::size_t>(r)];
            const float t1 = ringT[static_cast<std::size_t>(r + 1)];
            const float i0 = ringI[static_cast<std::size_t>(r)];
            const float i1 = ringI[static_cast<std::size_t>(r + 1)];

            const float cr0 = coreR + (edgeR - coreR) * t0;
            const float cg0 = coreG + (edgeG - coreG) * t0;
            const float cb0 = coreB + (edgeB - coreB) * t0;
            const float cr1 = coreR + (edgeR - coreR) * t1;
            const float cg1 = coreG + (edgeG - coreG) * t1;
            const float cb1 = coreB + (edgeB - coreB) * t1;

            const float x00 = cx + c0 * (rx * t0);
            const float y00 = cy + s0 * (ry * t0);
            const float x10 = cx + c1 * (rx * t0);
            const float y10 = cy + s1 * (ry * t0);
            const float x01 = cx + c0 * (rx * t1);
            const float y01 = cy + s0 * (ry * t1);
            const float x11 = cx + c1 * (rx * t1);
            const float y11 = cy + s1 * (ry * t1);

            setAdditive(verts[vIdx++], x00, y00, cr0, cg0, cb0, i0 * topAtt0);
            setAdditive(verts[vIdx++], x10, y10, cr0, cg0, cb0, i0 * topAtt1);
            setAdditive(verts[vIdx++], x01, y01, cr1, cg1, cb1, i1 * topAtt0);

            setAdditive(verts[vIdx++], x10, y10, cr0, cg0, cb0, i0 * topAtt1);
            setAdditive(verts[vIdx++], x11, y11, cr1, cg1, cb1, i1 * topAtt1);
            setAdditive(verts[vIdx++], x01, y01, cr1, cg1, cb1, i1 * topAtt0);
        }
    }
}

/// Emits a soft quarter-circle radial bloom anchored at the bottom-left or bottom-right corner.
void emitCornerBloom(QSGGeometry::ColoredPoint2D* verts, int& vIdx, float cx, float cy, float radius,
                     bool isRight, float coreR, float coreG, float coreB, float outerR, float outerG,
                     float outerB, float peakIntensity) {
    if (peakIntensity <= 0.001f || radius <= 1.0f) {
        return;
    }
    constexpr float kHalfPi = static_cast<float>(0.5 * std::numbers::pi);
    constexpr float kPi = static_cast<float>(std::numbers::pi);
    const float startA = isRight ? kPi : -kHalfPi;
    const float stepA = kHalfPi / static_cast<float>(kCornerAngles);

    std::array<float, kCornerRings + 1> ringT{};
    std::array<float, kCornerRings + 1> ringI{};
    for (int r = 0; r <= kCornerRings; ++r) {
        const float t = static_cast<float>(r) / static_cast<float>(kCornerRings);
        ringT[static_cast<std::size_t>(r)] = t;
        const float g = std::exp(-3.5f * t * t);
        ringI[static_cast<std::size_t>(r)] = (r == kCornerRings) ? 0.0f : (peakIntensity * g * (1.0f - t * t));
    }

    for (int s = 0; s < kCornerAngles; ++s) {
        const float a0 = startA + static_cast<float>(s) * stepA;
        const float a1 = startA + static_cast<float>(s + 1) * stepA;
        const float c0 = std::cos(a0);
        const float s0 = std::sin(a0);
        const float c1 = std::cos(a1);
        const float s1 = std::sin(a1);

        for (int r = 0; r < kCornerRings; ++r) {
            const float t0 = ringT[static_cast<std::size_t>(r)];
            const float t1 = ringT[static_cast<std::size_t>(r + 1)];
            const float i0 = ringI[static_cast<std::size_t>(r)];
            const float i1 = ringI[static_cast<std::size_t>(r + 1)];

            const float cr0 = coreR + (outerR - coreR) * t0;
            const float cg0 = coreG + (outerG - coreG) * t0;
            const float cb0 = coreB + (outerB - coreB) * t0;
            const float cr1 = coreR + (outerR - coreR) * t1;
            const float cg1 = coreG + (outerG - coreG) * t1;
            const float cb1 = coreB + (outerB - coreB) * t1;

            const float x00 = cx + c0 * (radius * t0);
            const float y00 = cy + s0 * (radius * t0);
            const float x10 = cx + c1 * (radius * t0);
            const float y10 = cy + s1 * (radius * t0);
            const float x01 = cx + c0 * (radius * t1);
            const float y01 = cy + s0 * (radius * t1);
            const float x11 = cx + c1 * (radius * t1);
            const float y11 = cy + s1 * (radius * t1);

            setAdditive(verts[vIdx++], x00, y00, cr0, cg0, cb0, i0);
            setAdditive(verts[vIdx++], x10, y10, cr0, cg0, cb0, i0);
            setAdditive(verts[vIdx++], x01, y01, cr1, cg1, cb1, i1);

            setAdditive(verts[vIdx++], x10, y10, cr0, cg0, cb0, i0);
            setAdditive(verts[vIdx++], x11, y11, cr1, cg1, cb1, i1);
            setAdditive(verts[vIdx++], x01, y01, cr1, cg1, cb1, i1);
        }
    }
}

/// Emits a curved upward Gaussian horizon dome along the bottom edge on Kiai ignition.
void emitBottomHorizonDome(QSGGeometry::ColoredPoint2D* verts, int& vIdx, float cx, float cy, float rx,
                           float ry, float coreR, float coreG, float coreB, float edgeR, float edgeG,
                           float edgeB, float peakIntensity) {
    if (peakIntensity <= 0.001f || rx <= 1.0f || ry <= 1.0f) {
        return;
    }
    constexpr float kPi = static_cast<float>(std::numbers::pi);
    const float startA = -kPi;
    const float stepA = kPi / static_cast<float>(kHorizonAngles);

    std::array<float, kHorizonRings + 1> ringT{};
    std::array<float, kHorizonRings + 1> ringI{};
    for (int r = 0; r <= kHorizonRings; ++r) {
        const float t = static_cast<float>(r) / static_cast<float>(kHorizonRings);
        ringT[static_cast<std::size_t>(r)] = t;
        const float g = std::exp(-3.4f * t * t);
        const float fade = (r == kHorizonRings) ? 0.0f : (1.0f - t * t * t);
        ringI[static_cast<std::size_t>(r)] = peakIntensity * g * fade;
    }

    for (int s = 0; s < kHorizonAngles; ++s) {
        const float a0 = startA + static_cast<float>(s) * stepA;
        const float a1 = startA + static_cast<float>(s + 1) * stepA;
        const float c0 = std::cos(a0);
        const float s0 = std::sin(a0);
        const float c1 = std::cos(a1);
        const float s1 = std::sin(a1);

        for (int r = 0; r < kHorizonRings; ++r) {
            const float t0 = ringT[static_cast<std::size_t>(r)];
            const float t1 = ringT[static_cast<std::size_t>(r + 1)];
            const float i0 = ringI[static_cast<std::size_t>(r)];
            const float i1 = ringI[static_cast<std::size_t>(r + 1)];

            const float cr0 = coreR + (edgeR - coreR) * t0;
            const float cg0 = coreG + (edgeG - coreG) * t0;
            const float cb0 = coreB + (edgeB - coreB) * t0;
            const float cr1 = coreR + (edgeR - coreR) * t1;
            const float cg1 = coreG + (edgeG - coreG) * t1;
            const float cb1 = coreB + (edgeB - coreB) * t1;

            const float x00 = cx + c0 * (rx * t0);
            const float y00 = cy + s0 * (ry * t0);
            const float x10 = cx + c1 * (rx * t0);
            const float y10 = cy + s1 * (ry * t0);
            const float x01 = cx + c0 * (rx * t1);
            const float y01 = cy + s0 * (ry * t1);
            const float x11 = cx + c1 * (rx * t1);
            const float y11 = cy + s1 * (ry * t1);

            setAdditive(verts[vIdx++], x00, y00, cr0, cg0, cb0, i0);
            setAdditive(verts[vIdx++], x10, y10, cr0, cg0, cb0, i0);
            setAdditive(verts[vIdx++], x01, y01, cr1, cg1, cb1, i1);

            setAdditive(verts[vIdx++], x10, y10, cr0, cg0, cb0, i0);
            setAdditive(verts[vIdx++], x11, y11, cr1, cg1, cb1, i1);
            setAdditive(verts[vIdx++], x01, y01, cr1, cg1, cb1, i1);
        }
    }
}

/// Emits a crisp luminous feathered rim band flush against the left or right viewport edge.
void emitEdgeFilament(QSGGeometry::ColoredPoint2D* verts, int& vIdx, float w, float h, bool isRight,
                      float thickness, float r, float g, float b, float peakIntensity) {
    if (peakIntensity <= 0.002f) {
        return;
    }
    const float xEdge = isRight ? w : 0.0f;
    const float xIn = isRight ? (w - thickness) : thickness;
    const float yStart = h * 0.04f;
    const float yEnd = h * 0.96f;
    const float span = yEnd - yStart;
    constexpr float kPi = static_cast<float>(std::numbers::pi);

    for (int s = 0; s < kRimSegments; ++s) {
        const float u0 = static_cast<float>(s) / static_cast<float>(kRimSegments);
        const float u1 = static_cast<float>(s + 1) / static_cast<float>(kRimSegments);
        const float y0 = yStart + span * u0;
        const float y1 = yStart + span * u1;
        const float w0 = std::pow(std::sin(u0 * kPi), 1.15f);
        const float w1 = std::pow(std::sin(u1 * kPi), 1.15f);
        const float i0 = peakIntensity * w0;
        const float i1 = peakIntensity * w1;

        setAdditive(verts[vIdx++], xEdge, y0, r, g, b, i0);
        setAdditive(verts[vIdx++], xIn, y0, r, g, b, 0.0f);
        setAdditive(verts[vIdx++], xEdge, y1, r, g, b, i1);

        setAdditive(verts[vIdx++], xIn, y0, r, g, b, 0.0f);
        setAdditive(verts[vIdx++], xIn, y1, r, g, b, 0.0f);
        setAdditive(verts[vIdx++], xEdge, y1, r, g, b, i1);
    }
}

/// Emits one redesigned cinematic volumetric Gaussian light beam.
void emitVolumetricBeam(QSGGeometry::ColoredPoint2D* verts, int& vIdx, float ox, float oy, float centerAngle,
                        float halfSpreadRad, float length, float coreR, float coreG, float coreB,
                        float edgeR, float edgeG, float edgeB, float peakIntensity) {
    if (peakIntensity <= 0.001f || length <= 4.0f) {
        return;
    }
    std::array<float, kBeamSlices + 1> angOffset{};
    std::array<float, kBeamSlices + 1> latWeight{};
    for (int s = 0; s <= kBeamSlices; ++s) {
        const float u = -1.0f + 2.0f * (static_cast<float>(s) / static_cast<float>(kBeamSlices));
        angOffset[static_cast<std::size_t>(s)] = u * halfSpreadRad;
        const float g = std::exp(-3.6f * u * u);
        latWeight[static_cast<std::size_t>(s)] = (s == 0 || s == kBeamSlices) ? 0.0f : (g * (1.0f - u * u));
    }

    constexpr std::array<float, kBeamLongSteps + 1> distFracs{0.0f, 0.14f, 0.42f, 0.72f, 1.0f};
    constexpr std::array<float, kBeamLongSteps + 1> distWeights{0.72f, 1.00f, 0.62f, 0.22f, 0.0f};

    for (int d = 0; d < kBeamLongSteps; ++d) {
        const float r0 = length * distFracs[static_cast<std::size_t>(d)];
        const float r1 = length * distFracs[static_cast<std::size_t>(d + 1)];
        const float dw0 = distWeights[static_cast<std::size_t>(d)];
        const float dw1 = distWeights[static_cast<std::size_t>(d + 1)];
        const float mix0 = distFracs[static_cast<std::size_t>(d)];
        const float mix1 = distFracs[static_cast<std::size_t>(d + 1)];

        const float cr0 = coreR + (edgeR - coreR) * mix0;
        const float cg0 = coreG + (edgeG - coreG) * mix0;
        const float cb0 = coreB + (edgeB - coreB) * mix0;
        const float cr1 = coreR + (edgeR - coreR) * mix1;
        const float cg1 = coreG + (edgeG - coreG) * mix1;
        const float cb1 = coreB + (edgeB - coreB) * mix1;

        for (int s = 0; s < kBeamSlices; ++s) {
            const float a0 = centerAngle + angOffset[static_cast<std::size_t>(s)];
            const float a1 = centerAngle + angOffset[static_cast<std::size_t>(s + 1)];
            const float lw0 = latWeight[static_cast<std::size_t>(s)];
            const float lw1 = latWeight[static_cast<std::size_t>(s + 1)];

            const float c0 = std::cos(a0);
            const float s0 = std::sin(a0);
            const float c1 = std::cos(a1);
            const float s1 = std::sin(a1);

            const float i00 = peakIntensity * dw0 * lw0;
            const float i10 = peakIntensity * dw0 * lw1;
            const float i01 = peakIntensity * dw1 * lw0;
            const float i11 = peakIntensity * dw1 * lw1;

            setAdditive(verts[vIdx++], ox + c0 * r0, oy + s0 * r0, cr0, cg0, cb0, i00);
            setAdditive(verts[vIdx++], ox + c1 * r0, oy + s1 * r0, cr0, cg0, cb0, i10);
            setAdditive(verts[vIdx++], ox + c0 * r1, oy + s0 * r1, cr1, cg1, cb1, i01);

            setAdditive(verts[vIdx++], ox + c1 * r0, oy + s1 * r0, cr0, cg0, cb0, i10);
            setAdditive(verts[vIdx++], ox + c1 * r1, oy + s1 * r1, cr1, cg1, cb1, i11);
            setAdditive(verts[vIdx++], ox + c0 * r1, oy + s0 * r1, cr1, cg1, cb1, i01);
        }
    }
}

/// Emits one flowing OLED-style Northern Lights silk-aurora ribbon (`kAuroraCols * kAuroraBands * 6` verts):
/// Asymmetric real-aurora vertical curtain (crisp glowing silk crest streaming softly upward into thin air)
/// with smooth harmonic wave motion and beat-driven outward energy ripple!
void emitAuroraRibbon(QSGGeometry::ColoredPoint2D* verts, int& vIdx, float w, float h, float baseYFrac,
                      float bandHFrac, float waveAmpFrac, float freq, float speed, float phase,
                      float timeSec, float waveDist, float leftFlash, float rightFlash, float rA, float gA,
                      float bA, float rB, float gB, float bB, float crestR, float crestG, float crestB,
                      float peakIntensity) {
    if (peakIntensity <= 0.001f) {
        return;
    }
    constexpr float kTwoPi = static_cast<float>(2.0 * std::numbers::pi);
    // Vertical asymmetric aurora profile: [top veil -> upper -> mid -> luminous silk crest -> lower feather]
    constexpr std::array<float, kAuroraBands + 1> vOff{-0.82f, -0.46f, -0.16f, 0.0f, 0.14f, 0.30f};
    constexpr std::array<float, kAuroraBands + 1> vW{0.0f, 0.16f, 0.56f, 1.00f, 0.42f, 0.0f};
    constexpr std::array<float, kAuroraBands + 1> vCrestMix{0.0f, 0.10f, 0.45f, 0.92f, 0.35f, 0.0f};

    const float baseY = h * baseYFrac;
    const float bandH = h * bandHFrac;
    const float waveAmp = h * waveAmpFrac;

    auto evalCol = [&](int ci, float& outX, float& outSpineY, float& outColGain, float& outHueMix,
                       float& outScaleH) {
        const float u = static_cast<float>(ci) / static_cast<float>(kAuroraCols);
        outX = u * w;
        const float w1 = std::sin(u * kTwoPi * freq - timeSec * speed + phase);
        const float w2 = std::sin(u * kTwoPi * (freq * 1.85f) + timeSec * (speed * 0.65f) + phase * 1.7f);
        outSpineY = baseY + (0.68f * w1 + 0.32f * w2) * waveAmp;

        // Lateral beat wave rippling outward from center (x = 0.5) along the aurora curtain
        const float distFromCenter = std::abs(u - 0.5f) * 2.0f;
        const float waveRipple =
            (waveDist < 1.35f) ? std::exp(-std::pow((distFromCenter - waveDist) / 0.24f, 2.0f)) : 0.0f;
        const float sideLift = (1.0f - u) * leftFlash + u * rightFlash;
        // Soft natural fold brightening where the curtain curves toward the viewer
        const float foldShimmer = 0.68f + 0.32f * (0.5f + 0.5f * std::cos(u * kTwoPi * (freq * 1.4f) -
                                                                          timeSec * (speed * 1.15f) + phase));
        outColGain = peakIntensity * foldShimmer * (0.68f + 0.46f * sideLift + 0.52f * waveRipple);
        outHueMix = 0.5f + 0.5f * std::sin(u * static_cast<float>(std::numbers::pi) + timeSec * 0.32f + phase);
        outScaleH = bandH * (0.85f + 0.26f * (0.5f + 0.5f * w1) + 0.18f * waveRipple);
    };

    float x0 = 0.0f, sy0 = 0.0f, g0 = 0.0f, hm0 = 0.0f, bh0 = 0.0f;
    evalCol(0, x0, sy0, g0, hm0, bh0);

    for (int ci = 0; ci < kAuroraCols; ++ci) {
        float x1 = 0.0f, sy1 = 0.0f, g1 = 0.0f, hm1 = 0.0f, bh1 = 0.0f;
        evalCol(ci + 1, x1, sy1, g1, hm1, bh1);

        const float br0 = rA + (rB - rA) * hm0;
        const float bg0 = gA + (gB - gA) * hm0;
        const float bb0 = bA + (bB - bA) * hm0;
        const float br1 = rA + (rB - rA) * hm1;
        const float bg1 = gA + (gB - gA) * hm1;
        const float bb1 = bA + (bB - bA) * hm1;

        for (int b = 0; b < kAuroraBands; ++b) {
            const auto ub0 = static_cast<std::size_t>(b);
            const auto ub1 = static_cast<std::size_t>(b + 1);
            const float y00 = sy0 + vOff[ub0] * bh0;
            const float y01 = sy0 + vOff[ub1] * bh0;
            const float y10 = sy1 + vOff[ub0] * bh1;
            const float y11 = sy1 + vOff[ub1] * bh1;

            const float cm0 = vCrestMix[ub0];
            const float cm1 = vCrestMix[ub1];
            const float c00r = br0 + (crestR - br0) * cm0;
            const float c00g = bg0 + (crestG - bg0) * cm0;
            const float c00b = bb0 + (crestB - bb0) * cm0;
            const float c01r = br0 + (crestR - br0) * cm1;
            const float c01g = bg0 + (crestG - bg0) * cm1;
            const float c01b = bb0 + (crestB - bb0) * cm1;
            const float c10r = br1 + (crestR - br1) * cm0;
            const float c10g = bg1 + (crestG - bg1) * cm0;
            const float c10b = bb1 + (crestB - bb1) * cm0;
            const float c11r = br1 + (crestR - br1) * cm1;
            const float c11g = bg1 + (crestG - bg1) * cm1;
            const float c11b = bb1 + (crestB - bb1) * cm1;

            const float i00 = g0 * vW[ub0];
            const float i01 = g0 * vW[ub1];
            const float i10 = g1 * vW[ub0];
            const float i11 = g1 * vW[ub1];

            setAdditive(verts[vIdx++], x0, y00, c00r, c00g, c00b, i00);
            setAdditive(verts[vIdx++], x1, y10, c10r, c10g, c10b, i10);
            setAdditive(verts[vIdx++], x0, y01, c01r, c01g, c01b, i01);

            setAdditive(verts[vIdx++], x1, y10, c10r, c10g, c10b, i10);
            setAdditive(verts[vIdx++], x1, y11, c11r, c11g, c11b, i11);
            setAdditive(verts[vIdx++], x0, y01, c01r, c01g, c01b, i01);
        }

        x0 = x1;
        sy0 = sy1;
        g0 = g1;
        hm0 = hm1;
        bh0 = bh1;
    }
}

/// Emits a cinema-grade Anamorphic Horizontal Lens Flare across the stage optical horizon
/// (`kFlareCols * kFlareRows * 6` verts): razor-clean silk spine + subtle cool/warm dispersion wings.
void emitAnamorphicFlare(QSGGeometry::ColoredPoint2D* verts, int& vIdx, float cx, float cy, float halfW,
                         float halfH, float leftR, float leftG, float leftB, float rightR, float rightG,
                         float rightB, float peakIntensity) {
    if (peakIntensity <= 0.001f || halfW <= 4.0f || halfH <= 0.5f) {
        return;
    }
    constexpr std::array<float, kFlareRows + 1> yFracs{-1.0f, -0.22f, 0.0f, 0.22f, 1.0f};
    constexpr std::array<float, kFlareRows + 1> yW{0.0f, 0.42f, 1.00f, 0.42f, 0.0f};
    constexpr std::array<float, kFlareRows + 1> yCoreMix{0.0f, 0.38f, 0.85f, 0.38f, 0.0f};

    for (int c = 0; c < kFlareCols; ++c) {
        const float u0 = -1.0f + 2.0f * (static_cast<float>(c) / static_cast<float>(kFlareCols));
        const float u1 = -1.0f + 2.0f * (static_cast<float>(c + 1) / static_cast<float>(kFlareCols));
        const float x0 = cx + u0 * halfW;
        const float x1 = cx + u1 * halfW;

        // Smooth horizontal lens falloff peaking cleanly across the central optical zone -> 0 at ends
        const float hW0 = (c == 0) ? 0.0f : (std::exp(-2.8f * u0 * u0) * (1.0f - u0 * u0));
        const float hW1 = (c + 1 == kFlareCols) ? 0.0f : (std::exp(-2.8f * u1 * u1) * (1.0f - u1 * u1));
        const float t0 = 0.5f + 0.5f * u0;
        const float t1 = 0.5f + 0.5f * u1;

        const float wr0 = leftR + (rightR - leftR) * t0;
        const float wg0 = leftG + (rightG - leftG) * t0;
        const float wb0 = leftB + (rightB - leftB) * t0;
        const float wr1 = leftR + (rightR - leftR) * t1;
        const float wg1 = leftG + (rightG - leftG) * t1;
        const float wb1 = leftB + (rightB - leftB) * t1;

        // Vertical waist pinches sleekly toward the outer ends just like an anamorphic cinema lens
        const float lh0 = halfH * (0.28f + 0.72f * std::exp(-2.2f * u0 * u0));
        const float lh1 = halfH * (0.28f + 0.72f * std::exp(-2.2f * u1 * u1));

        for (int r = 0; r < kFlareRows; ++r) {
            const auto ur0 = static_cast<std::size_t>(r);
            const auto ur1 = static_cast<std::size_t>(r + 1);
            const float y00 = cy + yFracs[ur0] * lh0;
            const float y01 = cy + yFracs[ur1] * lh0;
            const float y10 = cy + yFracs[ur0] * lh1;
            const float y11 = cy + yFracs[ur1] * lh1;

            const float m0 = yCoreMix[ur0];
            const float m1 = yCoreMix[ur1];
            const float c00r = wr0 + (1.0f - wr0) * m0;
            const float c00g = wg0 + (1.0f - wg0) * m0;
            const float c00b = wb0 + (1.0f - wb0) * m0;
            const float c01r = wr0 + (1.0f - wr0) * m1;
            const float c01g = wg0 + (1.0f - wg0) * m1;
            const float c01b = wb0 + (1.0f - wb0) * m1;
            const float c10r = wr1 + (1.0f - wr1) * m0;
            const float c10g = wg1 + (1.0f - wg1) * m0;
            const float c10b = wb1 + (1.0f - wb1) * m0;
            const float c11r = wr1 + (1.0f - wr1) * m1;
            const float c11g = wg1 + (1.0f - wg1) * m1;
            const float c11b = wb1 + (1.0f - wb1) * m1;

            const float i00 = peakIntensity * hW0 * yW[ur0];
            const float i01 = peakIntensity * hW0 * yW[ur1];
            const float i10 = peakIntensity * hW1 * yW[ur0];
            const float i11 = peakIntensity * hW1 * yW[ur1];

            setAdditive(verts[vIdx++], x0, y00, c00r, c00g, c00b, i00);
            setAdditive(verts[vIdx++], x1, y10, c10r, c10g, c10b, i10);
            setAdditive(verts[vIdx++], x0, y01, c01r, c01g, c01b, i01);

            setAdditive(verts[vIdx++], x1, y10, c10r, c10g, c10b, i10);
            setAdditive(verts[vIdx++], x1, y11, c11r, c11g, c11b, i11);
            setAdditive(verts[vIdx++], x0, y01, c01r, c01g, c01b, i01);
        }
    }
}

/// Emits a sleek chromatic-dispersed expanding optical resonance ring (`kRingSegs * 12` verts).
void emitOpticalRing(QSGGeometry::ColoredPoint2D* verts, int& vIdx, float cx, float cy, float radius,
                     float halfThickness, float innerR, float innerG, float innerB, float outerR,
                     float outerG, float outerB, float crestIntensity) {
    if (crestIntensity <= 0.002f || radius <= 2.0f) {
        return;
    }
    constexpr float kTwoPi = static_cast<float>(2.0 * std::numbers::pi);
    const float stepA = kTwoPi / static_cast<float>(kRingSegs);
    const float rIn = std::max(0.0f, radius - halfThickness * 1.45f);
    const float rOut = radius + halfThickness * 0.95f;
    const float cr = 0.5f * (innerR + outerR) * 0.65f + 0.35f;
    const float cg = 0.5f * (innerG + outerG) * 0.65f + 0.35f;
    const float cb = 0.5f * (innerB + outerB) * 0.65f + 0.35f;

    for (int s = 0; s < kRingSegs; ++s) {
        const float a0 = static_cast<float>(s) * stepA;
        const float a1 = static_cast<float>(s + 1) * stepA;
        const float c0 = std::cos(a0);
        const float s0 = std::sin(a0);
        const float c1 = std::cos(a1);
        const float s1 = std::sin(a1);

        // Inner trailing chromatic skirt (0 -> bright crest)
        setAdditive(verts[vIdx++], cx + c0 * rIn, cy + s0 * rIn, innerR, innerG, innerB, 0.0f);
        setAdditive(verts[vIdx++], cx + c1 * rIn, cy + s1 * rIn, innerR, innerG, innerB, 0.0f);
        setAdditive(verts[vIdx++], cx + c0 * radius, cy + s0 * radius, cr, cg, cb, crestIntensity);

        setAdditive(verts[vIdx++], cx + c1 * rIn, cy + s1 * rIn, innerR, innerG, innerB, 0.0f);
        setAdditive(verts[vIdx++], cx + c1 * radius, cy + s1 * radius, cr, cg, cb, crestIntensity);
        setAdditive(verts[vIdx++], cx + c0 * radius, cy + s0 * radius, cr, cg, cb, crestIntensity);

        // Crisp leading outer chromatic dispersion edge (bright crest -> 0)
        setAdditive(verts[vIdx++], cx + c0 * radius, cy + s0 * radius, cr, cg, cb, crestIntensity);
        setAdditive(verts[vIdx++], cx + c1 * radius, cy + s1 * radius, cr, cg, cb, crestIntensity);
        setAdditive(verts[vIdx++], cx + c0 * rOut, cy + s0 * rOut, outerR, outerG, outerB, 0.0f);

        setAdditive(verts[vIdx++], cx + c1 * radius, cy + s1 * radius, cr, cg, cb, crestIntensity);
        setAdditive(verts[vIdx++], cx + c1 * rOut, cy + s1 * rOut, outerR, outerG, outerB, 0.0f);
        setAdditive(verts[vIdx++], cx + c0 * rOut, cy + s0 * rOut, outerR, outerG, outerB, 0.0f);
    }
}

/// Emits an authentic osu! `star2`-inspired soft-bloomed plump 5-pointed star (`kVertsPerStar` verts).
void emitSoftFivePointStar(QSGGeometry::ColoredPoint2D* verts, int& vIdx, float cx, float cy, float radius,
                           float angle, float haloR, float haloG, float haloB, float intensity) {
    constexpr float kTwoPi = static_cast<float>(2.0 * std::numbers::pi);

    const float glowR = radius * 1.65f;
    const float glowI = intensity * 0.34f;
    const float hStep = kTwoPi / static_cast<float>(kHaloSegs);
    for (int s = 0; s < kHaloSegs; ++s) {
        const float a0 = static_cast<float>(s) * hStep;
        const float a1 = static_cast<float>(s + 1) * hStep;
        setAdditive(verts[vIdx++], cx, cy, haloR, haloG, haloB, glowI);
        setAdditive(verts[vIdx++], cx + std::cos(a0) * glowR, cy + std::sin(a0) * glowR, haloR, haloG, haloB,
                    0.0f);
        setAdditive(verts[vIdx++], cx + std::cos(a1) * glowR, cy + std::sin(a1) * glowR, haloR, haloG, haloB,
                    0.0f);
    }

    constexpr float kStep5 = kTwoPi / 5.0f;
    constexpr float kHalfStep5 = kStep5 * 0.5f;
    const float rTip = radius * 0.92f;
    const float rNotch = radius * 0.46f;
    const float rTipOut = radius * 1.24f;
    const float rNotchOut = radius * 0.68f;

    std::array<float, 5> tipX{}, tipY{}, notchX{}, notchY{};
    std::array<float, 5> tipOX{}, tipOY{}, notchOX{}, notchOY{};
    for (int k = 0; k < 5; ++k) {
        const auto uk = static_cast<std::size_t>(k);
        const float aTip = angle + static_cast<float>(k) * kStep5;
        const float aNotch = aTip + kHalfStep5;
        const float ct = std::cos(aTip);
        const float st = std::sin(aTip);
        const float cn = std::cos(aNotch);
        const float sn = std::sin(aNotch);
        tipX[uk] = cx + ct * rTip;
        tipY[uk] = cy + st * rTip;
        notchX[uk] = cx + cn * rNotch;
        notchY[uk] = cy + sn * rNotch;
        tipOX[uk] = cx + ct * rTipOut;
        tipOY[uk] = cy + st * rTipOut;
        notchOX[uk] = cx + cn * rNotchOut;
        notchOY[uk] = cy + sn * rNotchOut;
    }

    const float coreI = std::min(1.0f, intensity * 0.96f);
    const float edgeTipI = intensity * 0.46f;
    const float edgeNotchI = intensity * 0.68f;

    for (int k = 0; k < 5; ++k) {
        const auto uk = static_cast<std::size_t>(k);
        const auto uPrev = static_cast<std::size_t>((k + 4) % 5);

        setAdditive(verts[vIdx++], cx, cy, 1.0f, 1.0f, 1.0f, coreI);
        setAdditive(verts[vIdx++], notchX[uPrev], notchY[uPrev], 1.0f, 0.99f, 0.96f, edgeNotchI);
        setAdditive(verts[vIdx++], tipX[uk], tipY[uk], haloR, haloG, haloB, edgeTipI);

        setAdditive(verts[vIdx++], cx, cy, 1.0f, 1.0f, 1.0f, coreI);
        setAdditive(verts[vIdx++], tipX[uk], tipY[uk], haloR, haloG, haloB, edgeTipI);
        setAdditive(verts[vIdx++], notchX[uk], notchY[uk], 1.0f, 0.99f, 0.96f, edgeNotchI);

        setAdditive(verts[vIdx++], notchX[uPrev], notchY[uPrev], haloR, haloG, haloB, edgeNotchI * 0.72f);
        setAdditive(verts[vIdx++], notchOX[uPrev], notchOY[uPrev], haloR, haloG, haloB, 0.0f);
        setAdditive(verts[vIdx++], tipX[uk], tipY[uk], haloR, haloG, haloB, edgeTipI * 0.72f);

        setAdditive(verts[vIdx++], notchOX[uPrev], notchOY[uPrev], haloR, haloG, haloB, 0.0f);
        setAdditive(verts[vIdx++], tipOX[uk], tipOY[uk], haloR, haloG, haloB, 0.0f);
        setAdditive(verts[vIdx++], tipX[uk], tipY[uk], haloR, haloG, haloB, edgeTipI * 0.72f);

        setAdditive(verts[vIdx++], tipX[uk], tipY[uk], haloR, haloG, haloB, edgeTipI * 0.72f);
        setAdditive(verts[vIdx++], tipOX[uk], tipOY[uk], haloR, haloG, haloB, 0.0f);
        setAdditive(verts[vIdx++], notchX[uk], notchY[uk], haloR, haloG, haloB, edgeNotchI * 0.72f);

        setAdditive(verts[vIdx++], tipOX[uk], tipOY[uk], haloR, haloG, haloB, 0.0f);
        setAdditive(verts[vIdx++], notchOX[uk], notchOY[uk], haloR, haloG, haloB, 0.0f);
        setAdditive(verts[vIdx++], notchX[uk], notchY[uk], haloR, haloG, haloB, edgeNotchI * 0.72f);
    }
}

/// Emits a dreamy soft bokeh firefly orb (outer halo + luminous white-silk pinpoint core, 2 * kHaloSegs * 3 verts).
void emitSoftFireflyOrb(QSGGeometry::ColoredPoint2D* verts, int& vIdx, float cx, float cy, float radius,
                        float haloR, float haloG, float haloB, float intensity) {
    constexpr float kTwoPi = static_cast<float>(2.0 * std::numbers::pi);
    const float step = kTwoPi / static_cast<float>(kHaloSegs);
    const float outerR = radius * 1.9f;
    const float innerR = radius * 0.65f;
    const float haloI = intensity * 0.44f;
    const float coreI = std::min(1.0f, intensity * 0.95f);

    for (int s = 0; s < kHaloSegs; ++s) {
        const float a0 = static_cast<float>(s) * step;
        const float a1 = static_cast<float>(s + 1) * step;
        const float c0 = std::cos(a0);
        const float s0 = std::sin(a0);
        const float c1 = std::cos(a1);
        const float s1 = std::sin(a1);

        setAdditive(verts[vIdx++], cx, cy, haloR, haloG, haloB, haloI);
        setAdditive(verts[vIdx++], cx + c0 * outerR, cy + s0 * outerR, haloR, haloG, haloB, 0.0f);
        setAdditive(verts[vIdx++], cx + c1 * outerR, cy + s1 * outerR, haloR, haloG, haloB, 0.0f);

        setAdditive(verts[vIdx++], cx, cy, 1.0f, 1.0f, 1.0f, coreI);
        setAdditive(verts[vIdx++], cx + c0 * innerR, cy + s0 * innerR, haloR, haloG, haloB, 0.0f);
        setAdditive(verts[vIdx++], cx + c1 * innerR, cy + s1 * innerR, haloR, haloG, haloB, 0.0f);
    }
}

/// Emits a crisp radial micro-spark needle for the Nova optical shock-ring burst (12 verts).
void emitNovaSpark(QSGGeometry::ColoredPoint2D* verts, int& vIdx, float cx, float cy, float dirX, float dirY,
                   float length, float halfW, float r, float g, float b, float intensity) {
    const float px = -dirY * halfW;
    const float py = dirX * halfW;
    const float hx = cx + dirX * (length * 0.25f);
    const float hy = cy + dirY * (length * 0.25f);
    const float tx = cx - dirX * (length * 0.75f);
    const float ty = cy - dirY * (length * 0.75f);
    const float coreI = std::min(1.0f, intensity);
    const float sideI = intensity * 0.40f;

    setAdditive(verts[vIdx++], cx, cy, 1.0f, 1.0f, 1.0f, coreI);
    setAdditive(verts[vIdx++], cx - px, cy - py, r, g, b, sideI);
    setAdditive(verts[vIdx++], hx, hy, 1.0f, 1.0f, 1.0f, 0.0f);

    setAdditive(verts[vIdx++], cx, cy, 1.0f, 1.0f, 1.0f, coreI);
    setAdditive(verts[vIdx++], hx, hy, 1.0f, 1.0f, 1.0f, 0.0f);
    setAdditive(verts[vIdx++], cx + px, cy + py, r, g, b, sideI);

    setAdditive(verts[vIdx++], cx, cy, 1.0f, 1.0f, 1.0f, coreI);
    setAdditive(verts[vIdx++], cx + px, cy + py, r, g, b, sideI);
    setAdditive(verts[vIdx++], tx, ty, r, g, b, 0.0f);

    setAdditive(verts[vIdx++], cx, cy, 1.0f, 1.0f, 1.0f, coreI);
    setAdditive(verts[vIdx++], tx, ty, r, g, b, 0.0f);
    setAdditive(verts[vIdx++], cx - px, cy - py, r, g, b, sideI);
}

} // namespace

KiaiLightsItem::KiaiLightsItem(QQuickItem* parent)
    : QQuickItem(parent) {
    setFlag(ItemHasContents, true);
}

float KiaiLightsItem::nextRand() {
    std::uint32_t x = m_rngState;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    m_rngState = x;
    return static_cast<float>(x & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
}

void KiaiLightsItem::syncAnimating() {
    const bool want = m_active && (m_kiai || m_kiaiMix > 0.002f || m_leftFlash > 0.002f ||
                                   m_rightFlash > 0.002f || m_beatBreath > 0.002f ||
                                   m_entryBreath > 0.002f || m_fountainTimeLeft > 0.0f ||
                                   m_activeStarCount > 0 || m_activeRingCount > 0);
    if (m_animating == want) {
        return;
    }
    m_animating = want;
    emit animatingChanged();
    if (!want) {
        update();
    }
}

void KiaiLightsItem::setActive(bool active) {
    if (m_active == active) {
        return;
    }
    m_active = active;
    if (!m_active) {
        reset();
    } else {
        syncAnimating();
    }
    emit activeChanged();
    update();
}

void KiaiLightsItem::setKiai(bool kiai) {
    if (m_kiai == kiai) {
        return;
    }
    const bool entering = kiai && !m_kiai;
    m_kiai = kiai;
    if (entering && m_active) {
        m_entryBreath = 1.0f;
        m_beatBreath = 1.0f;
        m_leftFlash = 1.0f;
        m_rightFlash = 1.0f;
        m_auroraWaveAge = 0.0f;
        m_nextIsRight = false;

        if (m_burstStyle == QLatin1String("stars")) {
            m_fountainTimeLeft = 0.62f;
            m_fountainSpawnAcc = 0.0f;
            for (int i = 0; i < 3; ++i) {
                spawnFountainStar(false);
                spawnFountainStar(true);
            }
        } else if (m_burstStyle == QLatin1String("nova")) {
            spawnNovaBurst();
        } else if (m_burstStyle == QLatin1String("motes")) {
            spawnAuroraFireflies(m_stageMode ? 68 : 48);
        }

        if (m_lightStyle == QLatin1String("prism")) {
            spawnResonanceRing(0.0f, 1.05f, 34.0f, 0.34f, 0.0f);
        }
    }
    syncAnimating();
    emit kiaiChanged();
    update();
}

void KiaiLightsItem::setPlaying(bool playing) {
    if (m_playing == playing) {
        return;
    }
    m_playing = playing;
    if (!m_playing) {
        m_lastBeatIndex = -999999;
    }
    emit playingChanged();
}

void KiaiLightsItem::setStageMode(bool stageMode) {
    if (m_stageMode == stageMode) {
        return;
    }
    m_stageMode = stageMode;
    emit visualChanged();
    update();
}

void KiaiLightsItem::setLightStyle(const QString& style) {
    const QString norm = style.trimmed().toLower();
    const QString valid = (norm == QLatin1String("side") || norm == QLatin1String("aurora") ||
                           norm == QLatin1String("prism") || norm == QLatin1String("beams") ||
                           norm == QLatin1String("both") || norm == QLatin1String("off"))
                              ? norm
                              : QStringLiteral("side");
    if (m_lightStyle == valid) {
        return;
    }
    m_lightStyle = valid;
    if (m_lightStyle == QLatin1String("prism") && m_kiai && m_playing) {
        // Give immediate crisp visual confirmation when switching live to Anamorphic Prism
        spawnResonanceRing(0.0f, 0.95f, 26.0f, 0.28f, 0.0f);
    }
    syncAnimating();
    emit visualChanged();
    update();
}

void KiaiLightsItem::setLightIntensity(double intensity) {
    const double clean = std::isfinite(intensity) ? std::clamp(intensity, 0.30, 1.60) : 1.0;
    if (qFuzzyCompare(1.0 + m_lightIntensity, 1.0 + clean)) {
        return;
    }
    m_lightIntensity = clean;
    emit visualChanged();
    update();
}

void KiaiLightsItem::setBurstStyle(const QString& style) {
    const QString norm = style.trimmed().toLower();
    const QString valid = (norm == QLatin1String("stars") || norm == QLatin1String("nova") ||
                           norm == QLatin1String("motes") || norm == QLatin1String("off"))
                              ? norm
                              : QStringLiteral("stars");
    if (m_burstStyle == valid) {
        return;
    }
    m_burstStyle = valid;
    if (m_burstStyle == QLatin1String("off")) {
        m_fountainTimeLeft = 0.0f;
        m_fountainSpawnAcc = 0.0f;
        for (Star& s : m_stars) {
            s.alive = false;
        }
        m_activeStarCount = 0;
    } else if (m_kiai && m_playing && m_active) {
        // Preview the newly selected burst style immediately when switched live during Kiai!
        m_fountainTimeLeft = 0.0f;
        if (m_burstStyle == QLatin1String("stars")) {
            m_fountainTimeLeft = 0.55f;
            for (int i = 0; i < 3; ++i) {
                spawnFountainStar(false);
                spawnFountainStar(true);
            }
        } else if (m_burstStyle == QLatin1String("nova")) {
            spawnNovaBurst();
        } else if (m_burstStyle == QLatin1String("motes")) {
            spawnAuroraFireflies(m_stageMode ? 56 : 40);
        }
    }
    syncAnimating();
    emit visualChanged();
    update();
}

void KiaiLightsItem::setAccentColor(const QColor& color) {
    if (m_accentColor == color) {
        return;
    }
    m_accentColor = color;
    emit visualChanged();
    update();
}

void KiaiLightsItem::setTrackPositionMs(double ms) {
    const double clean = std::isfinite(ms) ? ms : 0.0;
    if (qFuzzyCompare(1.0 + m_trackPositionMs, 1.0 + clean)) {
        return;
    }
    m_trackPositionMs = clean;
    emit timingChanged();
}

void KiaiLightsItem::setTimingPoints(const QVariantList& points) {
    m_timingPoints = points;
    m_parsedTiming.clear();
    m_parsedTiming.reserve(static_cast<std::size_t>(points.size()));
    for (const QVariant& v : points) {
        const QVariantMap map = v.toMap();
        double beatLen = map.value(QStringLiteral("beatLengthMs"), 500.0).toDouble();
        while (beatLen > 0.0 && beatLen < 50.0) {
            beatLen *= 2.0;
        }
        if (beatLen <= 0.0 || !std::isfinite(beatLen)) {
            beatLen = 500.0;
        }
        TimingSegment seg;
        seg.timeMs = map.value(QStringLiteral("timeMs"), 0.0).toDouble();
        seg.beatLengthMs = beatLen;
        seg.meter = std::max(1, map.value(QStringLiteral("meter"), 4).toInt());
        m_parsedTiming.push_back(seg);
    }
    m_lastBeatIndex = -999999;
    m_lastTpTimeMs = -1e12;
    emit timingChanged();
}

void KiaiLightsItem::setPlaybackRate(double rate) {
    const double clean = std::isfinite(rate) ? std::clamp(rate, 0.25, 4.0) : 1.0;
    if (qFuzzyCompare(1.0 + m_playbackRate, 1.0 + clean)) {
        return;
    }
    m_playbackRate = clean;
    emit timingChanged();
}

void KiaiLightsItem::setBeatOffsetMs(double offsetMs) {
    const double clean = std::isfinite(offsetMs) ? offsetMs : 0.0;
    if (qFuzzyCompare(1.0 + m_beatOffsetMs, 1.0 + clean)) {
        return;
    }
    m_beatOffsetMs = clean;
    emit timingChanged();
}

void KiaiLightsItem::setBeatIntensity(double intensity) {
    const double clean = std::isfinite(intensity) ? std::clamp(intensity, 0.0, 2.0) : 1.0;
    if (qFuzzyCompare(1.0 + m_beatIntensity, 1.0 + clean)) {
        return;
    }
    m_beatIntensity = clean;
    emit visualChanged();
    update();
}

void KiaiLightsItem::setEnergy(double energy) {
    const double clean = std::isfinite(energy) ? std::clamp(energy, 0.0, 1.0) : 0.0;
    if (qFuzzyCompare(1.0 + m_energy, 1.0 + clean)) {
        return;
    }
    m_energy = clean;
    emit energyChanged();
}

void KiaiLightsItem::reset() {
    m_kiaiMix = 0.0f;
    m_leftFlash = 0.0f;
    m_rightFlash = 0.0f;
    m_beatBreath = 0.0f;
    m_entryBreath = 0.0f;
    m_smoothEnergy = 0.0f;
    m_auroraWaveAge = 10.0f;
    m_fountainTimeLeft = 0.0f;
    m_fountainSpawnAcc = 0.0f;
    m_lastBeatIndex = -999999;
    m_lastTpTimeMs = -1e12;
    m_nextIsRight = false;
    for (Star& s : m_stars) {
        s.alive = false;
    }
    m_activeStarCount = 0;
    for (OpticalRing& r : m_rings) {
        r.alive = false;
    }
    m_activeRingCount = 0;
    syncAnimating();
    update();
}

void KiaiLightsItem::spawnResonanceRing(float delaySec, float lifeSec, float thickness, float intensity,
                                        float hueShift) {
    OpticalRing& r = m_rings[static_cast<std::size_t>(m_nextRingCursor)];
    m_nextRingCursor = (m_nextRingCursor + 1) % kMaxRings;
    if (!r.alive) {
        ++m_activeRingCount;
    }
    r.alive = true;
    r.delay = std::max(0.0f, delaySec);
    r.age = 0.0f;
    r.life = std::max(0.35f, lifeSec);
    r.startRadiusFrac = m_stageMode ? 0.16f : 0.10f;
    r.endRadiusFrac = 0.96f;
    r.thickness = thickness;
    r.intensity = intensity;
    r.hueShift = hueShift;
}

void KiaiLightsItem::spawnFountainStar(bool fromRight) {
    Star& s = m_stars[static_cast<std::size_t>(m_nextStarCursor)];
    m_nextStarCursor = (m_nextStarCursor + 1) % kMaxStars;
    if (!s.alive) {
        ++m_activeStarCount;
    }
    s.alive = true;
    s.fromRight = fromRight;
    s.visual = ParticleVisual::Star;
    s.age = 0.0f;
    s.wobbleAmp = 0.0f;

    const float baseAnchor = m_stageMode ? 0.135f : 0.085f;
    const float jitterX = (nextRand() - 0.5f) * 0.022f;
    s.x = fromRight ? (1.0f - baseAnchor + jitterX) : (baseAnchor + jitterX);
    s.y = 1.02f - nextRand() * 0.02f;

    constexpr float kDegToRad = static_cast<float>(std::numbers::pi / 180.0);
    const float spreadDeg = (nextRand() - 0.5f) * 14.0f;
    const float launchRad = (90.0f + spreadDeg) * kDegToRad;
    const float speed = 1.12f + nextRand() * 0.42f;

    s.vx = std::cos(launchRad) * speed * 0.55f;
    s.vy = -std::sin(launchRad) * speed;
    s.drag = 0.36f + nextRand() * 0.18f;
    s.gravity = 1.12f + nextRand() * 0.24f;
    s.life = 1.35f + nextRand() * 0.55f;
    s.radius = 19.0f + nextRand() * 14.0f;
    s.angle = nextRand() * static_cast<float>(2.0 * std::numbers::pi);
    s.spin = (nextRand() - 0.5f) * 5.2f;
    s.alpha = 0.68f + nextRand() * 0.26f;
}

void KiaiLightsItem::spawnNovaBurst() {
    // 3 staggered chromatic optical shock-rings sweeping cleanly outward from behind the Beat Orb
    spawnResonanceRing(0.00f, 1.05f, 36.0f, 0.38f, -14.0f);
    spawnResonanceRing(0.11f, 1.15f, 26.0f, 0.30f, 0.0f);
    spawnResonanceRing(0.22f, 1.25f, 18.0f, 0.24f, +18.0f);

    // 40 crisp radial micro-sparks gliding gracefully outward from the center ring
    constexpr float kTwoPi = static_cast<float>(2.0 * std::numbers::pi);
    const int sparkCount = m_stageMode ? 44 : 32;
    for (int i = 0; i < sparkCount; ++i) {
        Star& s = m_stars[static_cast<std::size_t>(m_nextStarCursor)];
        m_nextStarCursor = (m_nextStarCursor + 1) % kMaxStars;
        if (!s.alive) {
            ++m_activeStarCount;
        }
        s.alive = true;
        s.visual = ParticleVisual::Spark;
        s.age = 0.0f;
        s.wobbleAmp = 0.0f;
        const float ang = (static_cast<float>(i) / static_cast<float>(sparkCount)) * kTwoPi +
                          (nextRand() - 0.5f) * 0.14f;
        s.fromRight = (std::cos(ang) >= 0.0f);
        const float startR = (m_stageMode ? 0.11f : 0.06f) + nextRand() * 0.03f;
        s.x = 0.5f + std::cos(ang) * startR;
        s.y = 0.5f + std::sin(ang) * startR;
        const float spd = 0.32f + nextRand() * 0.42f;
        s.vx = std::cos(ang) * spd;
        s.vy = std::sin(ang) * spd;
        s.drag = 1.65f + nextRand() * 0.55f;
        s.gravity = 0.0f;
        s.life = 0.95f + nextRand() * 0.55f;
        s.radius = 18.0f + nextRand() * 24.0f;
        s.angle = ang;
        s.spin = 0.0f;
        s.alpha = 0.62f + nextRand() * 0.32f;
    }
}

void KiaiLightsItem::spawnAuroraFireflies(int count) {
    const int n = std::clamp(count, 1, 76);
    for (int i = 0; i < n; ++i) {
        Star& s = m_stars[static_cast<std::size_t>(m_nextStarCursor)];
        m_nextStarCursor = (m_nextStarCursor + 1) % kMaxStars;
        if (!s.alive) {
            ++m_activeStarCount;
        }
        s.alive = true;
        s.visual = ParticleVisual::Orb;
        s.age = 0.0f;
        s.x = 0.05f + nextRand() * 0.90f;
        s.fromRight = (s.x >= 0.5f);
        s.y = 0.88f + nextRand() * 0.16f;
        s.vx = (nextRand() - 0.5f) * 0.03f;
        s.vy = -(0.16f + nextRand() * 0.24f);
        s.drag = 0.22f + nextRand() * 0.18f;
        s.gravity = -0.02f; // slight dreamy buoyancy
        s.wobbleAmp = 0.018f + nextRand() * 0.026f;
        s.wobbleFreq = 1.8f + nextRand() * 2.4f;
        s.wobblePhase = nextRand() * static_cast<float>(2.0 * std::numbers::pi);
        s.life = 2.10f + nextRand() * 1.40f;
        s.radius = 3.5f + nextRand() * 7.5f;
        s.angle = 0.0f;
        s.spin = 0.0f;
        s.alpha = 0.48f + nextRand() * 0.38f;
    }
}

void KiaiLightsItem::step(double dtMs) {
    if (!m_active) {
        syncAnimating();
        return;
    }

    const float dtSec = static_cast<float>(std::clamp(dtMs, 0.5, 50.0) * 0.001);
    m_timeSec = std::fmod(m_timeSec + dtSec, 6283.185f);
    m_auroraWaveAge = std::min(10.0f, m_auroraWaveAge + dtSec);

    // 1. Snappy Kiai ambient rise (150 ms) with graceful 460 ms tail on exit.
    const float kiaiTarget = (m_kiai && m_playing) ? 1.0f : 0.0f;
    const float kMixRate = (kiaiTarget > m_kiaiMix) ? 9.0f : 2.9f;
    m_kiaiMix += (kiaiTarget - m_kiaiMix) * (1.0f - std::exp(-dtSec * kMixRate));
    if (m_kiaiMix < 0.0015f && kiaiTarget == 0.0f) {
        m_kiaiMix = 0.0f;
    }

    const float rawE = static_cast<float>(m_energy);
    m_smoothEnergy += (rawE - m_smoothEnergy) * (1.0f - std::exp(-dtSec * 10.0f));

    // 2. Continuous ~0.62 s StarFountain geyser emission ONLY right at Kiai entry!
    if (m_fountainTimeLeft > 0.0f && m_burstStyle == QLatin1String("stars") && m_playing) {
        m_fountainTimeLeft = std::max(0.0f, m_fountainTimeLeft - dtSec);
        m_fountainSpawnAcc += dtSec * 48.0f;
        while (m_fountainSpawnAcc >= 1.0f) {
            m_fountainSpawnAcc -= 1.0f;
            spawnFountainStar(false);
            spawnFountainStar(true);
        }
    } else if (!m_playing) {
        m_fountainTimeLeft = 0.0f;
    }

    // 3. Beat-synchronized alternating flashes, aurora wave ripples & prism resonance rings.
    if (m_kiai && m_playing) {
        const double currentTrackTime = m_trackPositionMs + m_beatOffsetMs;
        double tpTime = 0.0;
        double beatLen = 500.0;
        int meter = 4;
        if (!m_parsedTiming.empty()) {
            const TimingSegment* chosen = &m_parsedTiming.front();
            for (const TimingSegment& seg : m_parsedTiming) {
                if (seg.timeMs <= currentTrackTime) {
                    chosen = &seg;
                } else {
                    break;
                }
            }
            tpTime = chosen->timeMs;
            beatLen = chosen->beatLengthMs;
            meter = chosen->meter;
        }

        const int beatIdx = static_cast<int>(std::floor((currentTrackTime - tpTime) / beatLen));
        double timeSinceBeat = (currentTrackTime - tpTime) - static_cast<double>(beatIdx) * beatLen;
        if (timeSinceBeat < 0.0) {
            timeSinceBeat += beatLen;
        }

        const bool sameTp = std::abs(tpTime - m_lastTpTimeMs) < 0.01;
        if (!sameTp || beatIdx != m_lastBeatIndex) {
            if (beatIdx >= 0 && timeSinceBeat < beatLen * 0.45) {
                const bool isDownbeat = (beatIdx % meter) == 0;
                const float intensity = std::clamp(static_cast<float>(m_beatIntensity), 0.40f, 1.50f);
                const float power =
                    std::clamp((0.78f + 0.32f * m_smoothEnergy) * intensity * (isDownbeat ? 1.15f : 0.96f),
                               0.45f, 1.25f);

                const bool flashRight = m_nextIsRight;
                m_nextIsRight = !m_nextIsRight;

                m_beatBreath = std::max(m_beatBreath, std::min(1.0f, power));
                if (isDownbeat || m_auroraWaveAge > 0.48f) {
                    m_auroraWaveAge = 0.0f;
                }
                if (flashRight) {
                    m_rightFlash = std::max(m_rightFlash, std::min(1.0f, power));
                    if (isDownbeat) {
                        m_leftFlash = std::max(m_leftFlash, power * 0.34f);
                    }
                } else {
                    m_leftFlash = std::max(m_leftFlash, std::min(1.0f, power));
                    if (isDownbeat) {
                        m_rightFlash = std::max(m_rightFlash, power * 0.34f);
                    }
                }

                // Anamorphic Prism mode launches expanding acoustic optical resonance rings on beats!
                if (m_lightStyle == QLatin1String("prism") && (isDownbeat || (beatIdx % 2 == 0))) {
                    spawnResonanceRing(0.0f, isDownbeat ? 1.15f : 0.92f, isDownbeat ? 28.0f : 18.0f,
                                       isDownbeat ? 0.28f : 0.19f, flashRight ? +16.0f : -16.0f);
                }
            }
            m_lastBeatIndex = beatIdx;
            m_lastTpTimeMs = tpTime;
        }
    }

    // 4. Smooth exponential decays.
    const float flashDecay = std::exp(-dtSec * 4.2f);
    m_leftFlash *= flashDecay;
    if (m_leftFlash < 0.002f) {
        m_leftFlash = 0.0f;
    }
    m_rightFlash *= flashDecay;
    if (m_rightFlash < 0.002f) {
        m_rightFlash = 0.0f;
    }
    m_beatBreath *= std::exp(-dtSec * 5.6f);
    if (m_beatBreath < 0.002f) {
        m_beatBreath = 0.0f;
    }
    m_entryBreath *= std::exp(-dtSec * 2.4f);
    if (m_entryBreath < 0.002f) {
        m_entryBreath = 0.0f;
    }

    // 5. Advance expanding optical resonance rings.
    int aliveRings = 0;
    for (OpticalRing& r : m_rings) {
        if (!r.alive) {
            continue;
        }
        if (r.delay > 0.0f) {
            r.delay -= dtSec;
            ++aliveRings;
            continue;
        }
        r.age += dtSec;
        if (r.age >= r.life) {
            r.alive = false;
            continue;
        }
        ++aliveRings;
    }
    m_activeRingCount = aliveRings;

    // 6. Advance particles (StarFountain stars / Nova micro-sparks / Aurora fireflies).
    int aliveCount = 0;
    for (Star& s : m_stars) {
        if (!s.alive) {
            continue;
        }
        s.age += dtSec;
        if (s.age >= s.life || s.y < -0.10f || s.y > 1.12f || s.x < -0.08f || s.x > 1.08f) {
            s.alive = false;
            continue;
        }
        const float dragFactor = std::exp(-dtSec * s.drag);
        s.vx *= dragFactor;
        s.vy = s.vy * dragFactor + s.gravity * dtSec;
        const float wobbleVx =
            (s.wobbleAmp > 0.0001f) ? (std::cos(s.age * s.wobbleFreq + s.wobblePhase) * s.wobbleAmp) : 0.0f;
        s.x += (s.vx + wobbleVx) * dtSec;
        s.y += s.vy * dtSec;
        s.angle += s.spin * dtSec;
        ++aliveCount;
    }
    m_activeStarCount = aliveCount;

    syncAnimating();
    update();
}

QSGNode* KiaiLightsItem::updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData* /*data*/) {
    auto* node = static_cast<QSGGeometryNode*>(oldNode);
    if (node == nullptr) {
        node = new QSGGeometryNode();
        auto* geom = new QSGGeometry(QSGGeometry::defaultAttributes_ColoredPoint2D(), 0);
        geom->setDrawingMode(QSGGeometry::DrawTriangles);
        geom->setVertexDataPattern(QSGGeometry::StreamPattern);
        node->setGeometry(geom);
        node->setFlag(QSGNode::OwnsGeometry);

        auto* mat = new QSGVertexColorMaterial();
        mat->setFlag(QSGMaterial::Blending, true);
        node->setMaterial(mat);
        node->setFlag(QSGNode::OwnsMaterial);
    }

    const float w = static_cast<float>(width());
    const float h = static_cast<float>(height());
    const bool drawAnything =
        m_active && w > 8.0f && h > 8.0f &&
        (m_kiaiMix > 0.002f || m_leftFlash > 0.002f || m_rightFlash > 0.002f || m_beatBreath > 0.002f ||
         m_entryBreath > 0.002f || m_activeStarCount > 0 || m_activeRingCount > 0);

    QSGGeometry* geom = node->geometry();
    if (!drawAnything) {
        if (geom->vertexCount() > 0) {
            auto* verts = geom->vertexDataAsColoredPoint2D();
            for (int i = 0; i < geom->vertexCount(); ++i) {
                verts[i].set(0.0f, 0.0f, 0, 0, 0, 0);
            }
            node->markDirty(QSGNode::DirtyGeometry);
        }
        return node;
    }

    // Upper-bound single-draw-call vertex budget (allocated once on demand, zero mid-playback reallocs):
    constexpr int kWashVerts = 6;
    constexpr int kDomeVerts = 2 * kDomeAngles * kDomeRings * 6;
    constexpr int kCornerVerts = 2 * kCornerAngles * kCornerRings * 6;
    constexpr int kHorizonVerts = kHorizonAngles * kHorizonRings * 6;
    constexpr int kRimVerts = 2 * kRimSegments * 6;
    constexpr int kBeamVerts = 2 * kBeamsPerSide * kBeamSlices * kBeamLongSteps * 6;
    constexpr int kAuroraVerts = kAuroraRibbons * kAuroraCols * kAuroraBands * 6;
    constexpr int kFlareVerts = 2 * kFlareCols * kFlareRows * 6;
    constexpr int kRingVerts = kMaxRings * kRingSegs * 12;
    constexpr int kStarVerts = kMaxStars * kVertsPerStar;
    // Note: Aurora/Prism/Beams are mutually exclusive styles, so worst-case active sum is well below kMaxVerts.
    constexpr int kMaxVerts = kWashVerts + kDomeVerts + kCornerVerts + kHorizonVerts + kRimVerts +
                              std::max({kBeamVerts, kAuroraVerts, kFlareVerts}) + kRingVerts + kStarVerts;

    if (geom->vertexCount() < kMaxVerts) {
        geom->allocate(kMaxVerts);
    }
    auto* verts = geom->vertexDataAsColoredPoint2D();
    int vIdx = 0;

    // Cover-faithful harmonic concert palette
    float leftR = 1.0f, leftG = 0.42f, leftB = 0.72f;
    harmonicAccent(m_accentColor, -6.0f, 0.04f, leftR, leftG, leftB);

    float rightR = 0.56f, rightG = 0.78f, rightB = 1.0f;
    harmonicAccent(m_accentColor, +22.0f, 0.06f, rightR, rightG, rightB);

    float coolR = 0.44f, coolG = 0.80f, coolB = 1.0f;
    harmonicAccent(m_accentColor, -26.0f, 0.08f, coolR, coolG, coolB);

    float coreL_R = 1.0f, coreL_G = 0.86f, coreL_B = 0.92f;
    harmonicAccent(m_accentColor, -2.0f, 0.28f, coreL_R, coreL_G, coreL_B);

    float coreR_R = 0.88f, coreR_G = 0.92f, coreR_B = 1.0f;
    harmonicAccent(m_accentColor, +16.0f, 0.30f, coreR_R, coreR_G, coreR_B);

    const float userGain = static_cast<float>(std::clamp(m_lightIntensity, 0.30, 1.60));
    const float modeGain = (m_stageMode ? 1.0f : 0.80f) * userGain;
    const bool styleOff = (m_lightStyle == QLatin1String("off"));
    const bool isAurora = (m_lightStyle == QLatin1String("aurora"));
    const bool isPrism = (m_lightStyle == QLatin1String("prism"));
    const bool showBeams = (m_lightStyle == QLatin1String("beams") || m_lightStyle == QLatin1String("both"));

    const float sideWeight =
        styleOff ? 0.0f
                 : (m_lightStyle == QLatin1String("side")
                        ? 1.0f
                        : (m_lightStyle == QLatin1String("both")
                               ? 0.68f
                               : (m_lightStyle == QLatin1String("beams") ? 0.40f : 0.26f)));
    const float beamWeight =
        !showBeams ? 0.0f : (m_lightStyle == QLatin1String("both") ? 0.76f : 1.0f);

    // -------------------------------------------------------------------------
    // Layer 0: Ultra-Delicate Stage Beat Breath
    // -------------------------------------------------------------------------
    if (!styleOff) {
        const float washI = (m_kiaiMix * 0.012f + m_beatBreath * 0.022f + m_entryBreath * 0.036f) * modeGain;
        if (washI > 0.002f) {
            const float wr = 0.5f * (leftR + rightR);
            const float wg = 0.5f * (leftG + rightG);
            const float wb = 0.5f * (leftB + rightB);
            setAdditive(verts[vIdx++], 0.0f, 0.0f, wr, wg, wb, washI);
            setAdditive(verts[vIdx++], w, 0.0f, wr, wg, wb, washI);
            setAdditive(verts[vIdx++], 0.0f, h, wr, wg, wb, washI);
            setAdditive(verts[vIdx++], w, 0.0f, wr, wg, wb, washI);
            setAdditive(verts[vIdx++], w, h, wr, wg, wb, washI);
            setAdditive(verts[vIdx++], 0.0f, h, wr, wg, wb, washI);
        }
    }

    // -------------------------------------------------------------------------
    // Layer 1: Calibrated Alternating Left <-> Right Gaussian Side-Blooms + Rims
    // -------------------------------------------------------------------------
    if (sideWeight > 0.01f) {
        const float sideGain = modeGain * sideWeight;
        const float ambientBase = m_kiaiMix * 0.095f;
        const float leftEnergy =
            std::min(0.46f, ambientBase + m_leftFlash * (0.23f + 0.07f * m_entryBreath));
        const float rightEnergy =
            std::min(0.46f, ambientBase + m_rightFlash * (0.23f + 0.07f * m_entryBreath));

        const float baseRx = w * (m_stageMode ? 0.30f : 0.22f);
        const float baseRy = h * 0.72f;
        const float cy = h * 0.52f;

        const float leftRx = baseRx * (0.86f + 0.32f * m_leftFlash + 0.10f * m_entryBreath);
        const float leftRy = baseRy * (0.94f + 0.12f * m_leftFlash);
        emitSideGaussianDome(verts, vIdx, -w * 0.02f, cy, leftRx, leftRy, false, coreL_R, coreL_G, coreL_B,
                             leftR, leftG, leftB, leftEnergy * sideGain);

        const float rightRx = baseRx * (0.86f + 0.32f * m_rightFlash + 0.10f * m_entryBreath);
        const float rightRy = baseRy * (0.94f + 0.12f * m_rightFlash);
        emitSideGaussianDome(verts, vIdx, w * 1.02f, cy, rightRx, rightRy, true, coreR_R, coreR_G, coreR_B,
                             rightR, rightG, rightB, rightEnergy * sideGain);

        if (!isAurora && !isPrism) {
            const float baseCornerR = std::min(w, h) * (m_stageMode ? 0.30f : 0.24f);
            const float leftCornerI =
                (m_kiaiMix * 0.065f + m_leftFlash * 0.14f + m_entryBreath * 0.15f) * sideGain;
            const float rightCornerI =
                (m_kiaiMix * 0.065f + m_rightFlash * 0.14f + m_entryBreath * 0.15f) * sideGain;

            emitCornerBloom(verts, vIdx, 0.0f, h,
                            baseCornerR * (0.88f + 0.22f * m_leftFlash + 0.16f * m_entryBreath), false,
                            coreL_R, coreL_G, coreL_B, leftR, leftG, leftB, leftCornerI);
            emitCornerBloom(verts, vIdx, w, h,
                            baseCornerR * (0.88f + 0.22f * m_rightFlash + 0.16f * m_entryBreath), true,
                            coreR_R, coreR_G, coreR_B, rightR, rightG, rightB, rightCornerI);

            const float uplightI =
                (m_entryBreath * 0.18f + m_kiaiMix * 0.032f + m_beatBreath * 0.035f) * sideGain;
            if (uplightI > 0.002f) {
                const float midR = 0.5f * (leftR + rightR);
                const float midG = 0.5f * (leftG + rightG);
                const float midB = 0.5f * (leftB + rightB);
                const float midCoreR = 0.5f * (coreL_R + coreR_R);
                const float midCoreG = 0.5f * (coreL_G + coreR_G);
                const float midCoreB = 0.5f * (coreL_B + coreR_B);
                const float horRx = w * 0.62f * (0.90f + 0.18f * (1.0f - m_entryBreath));
                const float horRy = h * 0.22f * (0.72f + 0.44f * m_entryBreath);
                emitBottomHorizonDome(verts, vIdx, w * 0.5f, h * 1.04f, horRx, horRy, midCoreR, midCoreG,
                                      midCoreB, midR, midG, midB, uplightI);
            }
        }

        const float rimThick = m_stageMode ? 7.0f : 5.0f;
        emitEdgeFilament(verts, vIdx, w, h, false, rimThick * (0.80f + 0.55f * m_leftFlash), coreL_R, coreL_G,
                         coreL_B, (m_kiaiMix * 0.08f + m_leftFlash * 0.36f) * sideGain);
        emitEdgeFilament(verts, vIdx, w, h, true, rimThick * (0.80f + 0.55f * m_rightFlash), coreR_R, coreR_G,
                         coreR_B, (m_kiaiMix * 0.08f + m_rightFlash * 0.36f) * sideGain);
    }

    // -------------------------------------------------------------------------
    // Layer 2A: NEW "Aurora Silk" — 3 Flowing Iridescent Northern-Lights Curtains
    // -------------------------------------------------------------------------
    if (isAurora && (m_kiaiMix > 0.002f || m_entryBreath > 0.002f)) {
        const float env = std::min(1.15f, m_kiaiMix + m_entryBreath * 0.40f) * modeGain;
        const float waveDist = m_auroraWaveAge * 1.35f;

        // Back deep velvet aurora curtain (cool harmonic <-> primary)
        emitAuroraRibbon(verts, vIdx, w, h, 0.28f, 0.34f, 0.065f, 1.15f, 0.42f, 0.4f, m_timeSec, waveDist,
                         m_leftFlash, m_rightFlash, coolR, coolG, coolB, leftR, leftG, leftB, coreL_R,
                         coreL_G, coreL_B, env * 0.15f);

        // Hero silk aurora curtain (primary <-> +22 deg iridescent pearl)
        emitAuroraRibbon(verts, vIdx, w, h, 0.39f, 0.28f, 0.082f, 1.45f, 0.62f, 2.2f, m_timeSec, waveDist,
                         m_leftFlash, m_rightFlash, leftR, leftG, leftB, rightR, rightG, rightB, 1.0f, 0.98f,
                         1.0f, env * 0.20f);

        // Lower-flank reflection veil for balanced vertical stage framing
        emitAuroraRibbon(verts, vIdx, w, h, 0.72f, 0.24f, 0.055f, 1.25f, -0.50f, 4.1f, m_timeSec, waveDist,
                         m_rightFlash, m_leftFlash, rightR, rightG, rightB, coolR, coolG, coolB, coreR_R,
                         coreR_G, coreR_B, env * 0.13f);
    }

    // -------------------------------------------------------------------------
    // Layer 2B: NEW "Anamorphic Prism" — Cinema Horizontal Lens Flare + Optical Rings
    // -------------------------------------------------------------------------
    if (isPrism && (m_kiaiMix > 0.002f || m_beatBreath > 0.002f || m_entryBreath > 0.002f)) {
        const float env = std::min(1.20f, m_kiaiMix + m_entryBreath * 0.45f) * modeGain;
        const float fcx = w * 0.5f;
        const float fcy = h * (m_stageMode ? 0.50f : 0.46f);
        // Wide horizontal chromatic optical halo breathing cleanly with every beat
        const float haloW = w * (0.36f + 0.14f * m_beatBreath + 0.16f * m_entryBreath);
        const float haloH = h * (0.042f + 0.028f * m_beatBreath + 0.024f * m_entryBreath);
        emitAnamorphicFlare(verts, vIdx, fcx, fcy, haloW, haloH, coolR, coolG, coolB, rightR, rightG, rightB,
                            env * (0.14f + 0.14f * m_beatBreath + 0.10f * m_entryBreath));

        // Razor-sleek anamorphic cinema core filament cutting cleanly across the horizon
        const float coreW = w * (0.28f + 0.20f * m_beatBreath + 0.22f * m_entryBreath);
        const float coreH = std::max(3.0f, h * (0.0055f + 0.0045f * m_beatBreath));
        emitAnamorphicFlare(verts, vIdx, fcx, fcy, coreW, coreH, coreL_R, coreL_G, coreL_B, coreR_R, coreR_G,
                            coreR_B, env * (0.22f + 0.24f * m_beatBreath + 0.16f * m_entryBreath));
    }

    // -------------------------------------------------------------------------
    // Layer 2C: Soft-Gaussian Sweeping Concert Beams ("beams" / "both")
    // -------------------------------------------------------------------------
    if (beamWeight > 0.01f) {
        const float beamGain = modeGain * beamWeight;
        const float diag = std::hypot(w, h);
        constexpr float kDegToRad = static_cast<float>(std::numbers::pi / 180.0);
        constexpr std::array<float, kBeamsPerSide> baseDegs{30.0f, 50.0f, 68.0f};
        constexpr std::array<float, kBeamsPerSide> sweepAmps{9.0f, 12.0f, 8.0f};
        constexpr std::array<float, kBeamsPerSide> sweepSpeeds{0.46f, 0.34f, 0.58f};
        constexpr std::array<float, kBeamsPerSide> spreadDegs{11.5f, 14.5f, 10.0f};

        for (int side = 0; side < 2; ++side) {
            const bool isRight = (side == 1);
            const float ox = isRight ? (w * 1.06f) : (-w * 0.06f);
            const float oy = -h * 0.08f;
            const float sidePulse = isRight ? m_rightFlash : m_leftFlash;
            const float br = isRight ? rightR : leftR;
            const float bg = isRight ? rightG : leftG;
            const float bb = isRight ? rightB : leftB;
            const float bcr = isRight ? coreR_R : coreL_R;
            const float bcg = isRight ? coreR_G : coreL_G;
            const float bcb = isRight ? coreR_B : coreL_B;

            for (int bi = 0; bi < kBeamsPerSide; ++bi) {
                const auto ubi = static_cast<std::size_t>(bi);
                const float phase = static_cast<float>(bi * 2.05 + side * 1.35);
                const float sweepDeg =
                    baseDegs[ubi] + std::sin(m_timeSec * sweepSpeeds[ubi] + phase) * sweepAmps[ubi];
                const float centerAngle = isRight ? (static_cast<float>(std::numbers::pi) - sweepDeg * kDegToRad)
                                                  : (sweepDeg * kDegToRad);
                const float halfSpread = spreadDegs[ubi] * kDegToRad;
                const float len = diag * (0.76f + 0.12f * sidePulse + 0.08f * m_entryBreath) *
                                  (bi == 1 ? 1.08f : 0.90f);
                const float peakI =
                    (m_kiaiMix * 0.065f + sidePulse * 0.135f + m_entryBreath * 0.08f) * beamGain *
                    (bi == 1 ? 1.12f : 0.88f);

                emitVolumetricBeam(verts, vIdx, ox, oy, centerAngle, halfSpread, len, bcr, bcg, bcb, br, bg,
                                   bb, peakI);
            }
        }
    }

    // -------------------------------------------------------------------------
    // Layer 3: Expanding Chromatic Optical Resonance Rings (Prism mode & Nova entry burst)
    // -------------------------------------------------------------------------
    if (m_activeRingCount > 0) {
        const float rcx = w * 0.5f;
        const float rcy = h * (m_stageMode ? 0.50f : 0.46f);
        const float minDim = std::min(w, h);
        const float maxR = std::hypot(w, h) * 0.56f;
        const float ringGain = (m_stageMode ? 1.0f : 0.84f) * std::clamp(userGain, 0.55f, 1.35f);

        for (const OpticalRing& r : m_rings) {
            if (!r.alive || r.delay > 0.0f) {
                continue;
            }
            const float u = std::clamp(r.age / std::max(0.05f, r.life), 0.0f, 1.0f);
            // Smooth OutCubic deceleration as the acoustic wave propagates across the stage
            const float eq = 1.0f - std::pow(1.0f - u, 2.8f);
            const float radius = minDim * r.startRadiusFrac + (maxR * r.endRadiusFrac - minDim * r.startRadiusFrac) * eq;
            const float fadeIn = std::min(1.0f, u * 9.0f);
            const float fadeOut = std::pow(1.0f - u, 1.65f);
            const float crestI = r.intensity * fadeIn * fadeOut * ringGain;
            if (crestI < 0.002f) {
                continue;
            }
            float inR = coolR, inG = coolG, inB = coolB;
            float outR = rightR, outG = rightG, outB = rightB;
            if (std::abs(r.hueShift) > 1.0f) {
                harmonicAccent(m_accentColor, r.hueShift - 14.0f, 0.08f, inR, inG, inB);
                harmonicAccent(m_accentColor, r.hueShift + 16.0f, 0.14f, outR, outG, outB);
            }
            emitOpticalRing(verts, vIdx, rcx, rcy, radius, r.thickness * (0.85f + 0.40f * eq), inR, inG, inB,
                            outR, outG, outB, crestI);
        }
    }

    // -------------------------------------------------------------------------
    // Layer 4: Selectable One-Shot Kiai Entry Burst ("stars" | "nova" | "motes")
    // -------------------------------------------------------------------------
    if (m_activeStarCount > 0 && m_burstStyle != QLatin1String("off")) {
        const float pxScale = std::clamp(std::min(w, h) / 900.0f, 0.72f, 1.45f);
        const float starGain = (m_stageMode ? 1.0f : 0.85f) * std::clamp(userGain, 0.65f, 1.25f);

        for (const Star& s : m_stars) {
            if (!s.alive) {
                continue;
            }
            const float u = std::clamp(s.age / std::max(0.05f, s.life), 0.0f, 1.0f);
            const float fadeIn = std::min(1.0f, u * 8.5f);
            const float fadeOut = std::pow(1.0f - u, 1.35f);
            const float baseR = s.fromRight ? rightR : leftR;
            const float baseG = s.fromRight ? rightG : leftG;
            const float baseB = s.fromRight ? rightB : leftB;

            if (s.visual == ParticleVisual::Star) {
                const float alpha = std::clamp(s.alpha * fadeIn * fadeOut * starGain, 0.0f, 0.92f);
                if (alpha < 0.008f) {
                    continue;
                }
                const float hR = baseR * 0.65f + 1.00f * 0.35f;
                const float hG = baseG * 0.65f + 0.94f * 0.35f;
                const float hB = baseB * 0.65f + 0.76f * 0.35f;
                const float radius = s.radius * pxScale * (0.76f + 0.24f * fadeIn) * (1.0f - 0.16f * u);
                emitSoftFivePointStar(verts, vIdx, s.x * w, s.y * h, radius, s.angle, hR, hG, hB, alpha);
            } else if (s.visual == ParticleVisual::Orb) {
                const float twinkle = 0.68f + 0.32f * std::sin(s.age * 4.5f + s.wobblePhase);
                const float alpha = std::clamp(s.alpha * fadeIn * fadeOut * twinkle * starGain, 0.0f, 0.90f);
                if (alpha < 0.008f) {
                    continue;
                }
                const float hR = baseR * 0.72f + 1.0f * 0.28f;
                const float hG = baseG * 0.72f + 0.96f * 0.28f;
                const float hB = baseB * 0.72f + 1.0f * 0.28f;
                emitSoftFireflyOrb(verts, vIdx, s.x * w, s.y * h, s.radius * pxScale, hR, hG, hB, alpha);
            } else {
                const float alpha = std::clamp(s.alpha * fadeIn * fadeOut * starGain, 0.0f, 0.90f);
                if (alpha < 0.008f) {
                    continue;
                }
                const float vpx = s.vx * w;
                const float vpy = s.vy * h;
                const float spd = std::hypot(vpx, vpy);
                const float dx = spd > 0.5f ? (vpx / spd) : std::cos(s.angle);
                const float dy = spd > 0.5f ? (vpy / spd) : std::sin(s.angle);
                const float len = s.radius * pxScale * (1.0f - 0.35f * u);
                emitNovaSpark(verts, vIdx, s.x * w, s.y * h, dx, dy, len, 1.8f * pxScale, baseR, baseG,
                              baseB, alpha);
            }
        }
    }

    while (vIdx < geom->vertexCount()) {
        verts[vIdx++].set(0.0f, 0.0f, 0, 0, 0, 0);
    }

    node->markDirty(QSGNode::DirtyGeometry);
    return node;
}

} // namespace opus::ui
