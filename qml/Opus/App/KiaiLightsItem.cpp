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
constexpr int kCornerAngles = 22;
constexpr int kCornerRings = 5;
constexpr int kHorizonAngles = 28;
constexpr int kHorizonRings = 5;
constexpr int kRimSegments = 16;
constexpr int kBeamsPerSide = 3;
constexpr int kBeamSlices = 6;
constexpr int kBeamLongSteps = 4;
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

/// Emits a soft quarter-ellipse Gaussian radial bloom anchored at any viewport corner.
/// `startAngleRad`: TL = 0, TR = +pi/2, BR = +pi, BL = -pi/2.
void emitCornerBloom(QSGGeometry::ColoredPoint2D* verts, int& vIdx, float cx, float cy, float rx, float ry,
                     float startAngleRad, float coreR, float coreG, float coreB, float outerR, float outerG,
                     float outerB, float peakIntensity) {
    if (peakIntensity <= 0.001f || rx <= 1.0f || ry <= 1.0f) {
        return;
    }
    constexpr float kHalfPi = static_cast<float>(0.5 * std::numbers::pi);
    const float stepA = kHalfPi / static_cast<float>(kCornerAngles);

    std::array<float, kCornerRings + 1> ringT{};
    std::array<float, kCornerRings + 1> ringI{};
    for (int r = 0; r <= kCornerRings; ++r) {
        const float t = static_cast<float>(r) / static_cast<float>(kCornerRings);
        ringT[static_cast<std::size_t>(r)] = t;
        const float g = std::exp(-3.35f * t * t);
        ringI[static_cast<std::size_t>(r)] = (r == kCornerRings) ? 0.0f : (peakIntensity * g * (1.0f - t * t));
    }

    for (int s = 0; s < kCornerAngles; ++s) {
        const float a0 = startAngleRad + static_cast<float>(s) * stepA;
        const float a1 = startAngleRad + static_cast<float>(s + 1) * stepA;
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

/// Emits a curved upward Gaussian horizon dome along the bottom stage floor.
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

/// Emits one soft cinematic volumetric Gaussian light cone (6-slice lateral Gaussian cross-section).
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

    for (int step = 0; step < kBeamLongSteps; ++step) {
        const float r0 = length * distFracs[static_cast<std::size_t>(step)];
        const float r1 = length * distFracs[static_cast<std::size_t>(step + 1)];
        const float dw0 = distWeights[static_cast<std::size_t>(step)];
        const float dw1 = distWeights[static_cast<std::size_t>(step + 1)];
        const float mix0 = distFracs[static_cast<std::size_t>(step)];
        const float mix1 = distFracs[static_cast<std::size_t>(step + 1)];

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
    const bool quadAlive = m_quadCornerFlashes[0] > 0.002f || m_quadCornerFlashes[1] > 0.002f ||
                           m_quadCornerFlashes[2] > 0.002f || m_quadCornerFlashes[3] > 0.002f;
    const bool want = m_active && (m_kiai || m_kiaiMix > 0.002f || m_leftFlash > 0.002f ||
                                   m_rightFlash > 0.002f || m_beatBreath > 0.002f ||
                                   m_entryBreath > 0.002f || quadAlive || m_fountainTimeLeft > 0.0f ||
                                   m_activeStarCount > 0);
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

void KiaiLightsItem::triggerEntryBurst(bool preview) {
    m_fountainElapsed = 0.0f;
    m_fountainSpawnAcc = 0.0f;
    m_fountainInnerAcc = 0.0f;

    if (m_burstStyle == QLatin1String("stars")) {
        m_fountainTimeLeft = preview ? 0.54f : 0.62f;
        const float anchor = m_stageMode ? 0.135f : 0.085f;
        for (int i = 0; i < 3; ++i) {
            spawnVerticalStar(anchor, false, 1.0f, 1.0f);
            spawnVerticalStar(1.0f - anchor, true, 1.0f, 1.0f);
        }
    } else if (m_burstStyle == QLatin1String("arc")) {
        m_fountainTimeLeft = preview ? 0.50f : 0.56f;
        for (int i = 0; i < 3; ++i) {
            spawnArcStar(false);
            spawnArcStar(true);
        }
    } else if (m_burstStyle == QLatin1String("quadstars")) {
        m_fountainTimeLeft = preview ? 0.58f : 0.66f;
        const float outerAnchor = m_stageMode ? 0.075f : 0.055f;
        for (int i = 0; i < 2; ++i) {
            spawnVerticalStar(outerAnchor, false, 1.04f, 0.96f);
            spawnVerticalStar(1.0f - outerAnchor, true, 1.04f, 0.96f);
        }
    } else {
        m_fountainTimeLeft = 0.0f;
    }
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
        m_quadCornerFlashes = {0.85f, 0.85f, 0.85f, 0.85f};
        m_quadStep = 0;
        m_nextIsRight = false;
        triggerEntryBurst(false);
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
    const QString valid = (norm == QLatin1String("both") || norm == QLatin1String("side") ||
                           norm == QLatin1String("beams") || norm == QLatin1String("halo") ||
                           norm == QLatin1String("quad") || norm == QLatin1String("off"))
                              ? norm
                              : QStringLiteral("both");
    if (m_lightStyle == valid) {
        return;
    }
    m_lightStyle = valid;
    if (m_lightStyle == QLatin1String("quad") && m_kiai && m_playing) {
        m_quadCornerFlashes[static_cast<std::size_t>(m_quadStep)] = 0.95f;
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
    const QString valid = (norm == QLatin1String("stars") || norm == QLatin1String("arc") ||
                           norm == QLatin1String("quadstars") || norm == QLatin1String("off"))
                              ? norm
                              : QStringLiteral("stars");
    if (m_burstStyle == valid) {
        return;
    }
    m_burstStyle = valid;
    if (m_burstStyle == QLatin1String("off")) {
        m_fountainTimeLeft = 0.0f;
        m_fountainElapsed = 0.0f;
        m_fountainSpawnAcc = 0.0f;
        m_fountainInnerAcc = 0.0f;
        for (Star& s : m_stars) {
            s.alive = false;
        }
        m_activeStarCount = 0;
    } else if (m_kiai && m_playing && m_active) {
        // Immediate live preview when switching burst presets during Kiai Time.
        triggerEntryBurst(true);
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
    m_quadCornerFlashes = {0.0f, 0.0f, 0.0f, 0.0f};
    m_quadStep = 0;
    m_fountainTimeLeft = 0.0f;
    m_fountainElapsed = 0.0f;
    m_fountainSpawnAcc = 0.0f;
    m_fountainInnerAcc = 0.0f;
    m_lastBeatIndex = -999999;
    m_lastTpTimeMs = -1e12;
    m_nextIsRight = false;
    for (Star& s : m_stars) {
        s.alive = false;
    }
    m_activeStarCount = 0;
    syncAnimating();
    update();
}

void KiaiLightsItem::spawnVerticalStar(float anchorX, bool fromRight, float speedScale, float sizeScale) {
    Star& s = m_stars[static_cast<std::size_t>(m_nextStarCursor)];
    m_nextStarCursor = (m_nextStarCursor + 1) % kMaxStars;
    if (!s.alive) {
        ++m_activeStarCount;
    }
    s.alive = true;
    s.fromRight = fromRight;
    s.age = 0.0f;

    const float jitterX = (nextRand() - 0.5f) * 0.022f;
    s.x = std::clamp(anchorX + jitterX, 0.02f, 0.98f);
    s.y = 1.02f - nextRand() * 0.02f;

    constexpr float kDegToRad = static_cast<float>(std::numbers::pi / 180.0);
    const float spreadDeg = (nextRand() - 0.5f) * 14.0f;
    const float launchRad = (90.0f + spreadDeg) * kDegToRad;
    const float speed = (1.12f + nextRand() * 0.42f) * speedScale;

    s.vx = std::cos(launchRad) * speed * 0.55f;
    s.vy = -std::sin(launchRad) * speed;
    s.drag = 0.36f + nextRand() * 0.18f;
    s.gravity = 1.12f + nextRand() * 0.24f;
    s.life = 1.35f + nextRand() * 0.55f;
    s.radius = (19.0f + nextRand() * 14.0f) * sizeScale;
    s.angle = nextRand() * static_cast<float>(2.0 * std::numbers::pi);
    s.spin = (nextRand() - 0.5f) * 5.2f;
    s.alpha = 0.68f + nextRand() * 0.26f;
}

void KiaiLightsItem::spawnArcStar(bool fromRight) {
    Star& s = m_stars[static_cast<std::size_t>(m_nextStarCursor)];
    m_nextStarCursor = (m_nextStarCursor + 1) % kMaxStars;
    if (!s.alive) {
        ++m_activeStarCount;
    }
    s.alive = true;
    s.fromRight = fromRight;
    s.age = 0.0f;

    // Launch cleanly from the lower-left / lower-right stage corners into sweeping symmetrical arcs
    const float cornerJitterX = nextRand() * 0.028f;
    const float cornerJitterY = nextRand() * 0.045f;
    s.x = fromRight ? (0.985f - cornerJitterX) : (0.015f + cornerJitterX);
    s.y = 1.02f - cornerJitterY;

    constexpr float kDegToRad = static_cast<float>(std::numbers::pi / 180.0);
    // Inward launch angle 56..72 deg so the parabolic trajectory sweeps gracefully over the upper flanks
    const float elevDeg = 56.0f + nextRand() * 16.0f;
    const float rad = elevDeg * kDegToRad;
    const float speed = 1.16f + nextRand() * 0.44f;
    const float dirSign = fromRight ? -1.0f : 1.0f;

    s.vx = dirSign * std::cos(rad) * speed * 0.86f;
    s.vy = -std::sin(rad) * speed;
    s.drag = 0.42f + nextRand() * 0.18f;
    s.gravity = 1.05f + nextRand() * 0.22f;
    s.life = 1.48f + nextRand() * 0.58f;
    s.radius = 18.0f + nextRand() * 14.0f;
    s.angle = nextRand() * static_cast<float>(2.0 * std::numbers::pi);
    s.spin = dirSign * (2.6f + nextRand() * 3.8f);
    s.alpha = 0.66f + nextRand() * 0.28f;
}

void KiaiLightsItem::step(double dtMs) {
    if (!m_active) {
        syncAnimating();
        return;
    }

    const float dtSec = static_cast<float>(std::clamp(dtMs, 0.5, 50.0) * 0.001);
    m_timeSec = std::fmod(m_timeSec + dtSec, 6283.185f);

    // 1. Snappy Kiai ambient rise (150 ms) with graceful 460 ms tail on exit.
    const float kiaiTarget = (m_kiai && m_playing) ? 1.0f : 0.0f;
    const float kMixRate = (kiaiTarget > m_kiaiMix) ? 9.0f : 2.9f;
    m_kiaiMix += (kiaiTarget - m_kiaiMix) * (1.0f - std::exp(-dtSec * kMixRate));
    if (m_kiaiMix < 0.0015f && kiaiTarget == 0.0f) {
        m_kiaiMix = 0.0f;
    }

    const float rawE = static_cast<float>(m_energy);
    m_smoothEnergy += (rawE - m_smoothEnergy) * (1.0f - std::exp(-dtSec * 10.0f));

    // 2. One-shot continuous star burst stream ONLY right at Kiai entry!
    if (m_fountainTimeLeft > 0.0f && m_burstStyle != QLatin1String("off") && m_playing) {
        m_fountainTimeLeft = std::max(0.0f, m_fountainTimeLeft - dtSec);
        m_fountainElapsed += dtSec;

        if (m_burstStyle == QLatin1String("stars")) {
            const float anchor = m_stageMode ? 0.135f : 0.085f;
            m_fountainSpawnAcc += dtSec * 48.0f;
            while (m_fountainSpawnAcc >= 1.0f) {
                m_fountainSpawnAcc -= 1.0f;
                spawnVerticalStar(anchor, false, 1.0f, 1.0f);
                spawnVerticalStar(1.0f - anchor, true, 1.0f, 1.0f);
            }
        } else if (m_burstStyle == QLatin1String("arc")) {
            m_fountainSpawnAcc += dtSec * 44.0f;
            while (m_fountainSpawnAcc >= 1.0f) {
                m_fountainSpawnAcc -= 1.0f;
                spawnArcStar(false);
                spawnArcStar(true);
            }
        } else if (m_burstStyle == QLatin1String("quadstars")) {
            const float outerAnchor = m_stageMode ? 0.075f : 0.055f;
            const float innerAnchor = m_stageMode ? 0.205f : 0.145f;
            if (m_fountainElapsed <= 0.56f) {
                m_fountainSpawnAcc += dtSec * 30.0f;
                while (m_fountainSpawnAcc >= 1.0f) {
                    m_fountainSpawnAcc -= 1.0f;
                    spawnVerticalStar(outerAnchor, false, 1.04f, 0.96f);
                    spawnVerticalStar(1.0f - outerAnchor, true, 1.04f, 0.96f);
                }
            }
            if (m_fountainElapsed >= 0.10f) {
                m_fountainInnerAcc += dtSec * 30.0f;
                while (m_fountainInnerAcc >= 1.0f) {
                    m_fountainInnerAcc -= 1.0f;
                    spawnVerticalStar(innerAnchor, false, 0.94f, 0.92f);
                    spawnVerticalStar(1.0f - innerAnchor, true, 0.94f, 0.92f);
                }
            }
        }
    } else if (!m_playing) {
        m_fountainTimeLeft = 0.0f;
    }

    // 3. Beat-synchronized alternating flashes & 4-corner clockwise chase.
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

                // 4-corner clockwise chase (TL -> TR -> BR -> BL) with subtle diagonal resonance
                const auto activeCorner = static_cast<std::size_t>(m_quadStep % 4);
                const auto diagCorner = static_cast<std::size_t>((m_quadStep + 2) % 4);
                m_quadStep = (m_quadStep + 1) % 4;
                m_quadCornerFlashes[activeCorner] =
                    std::max(m_quadCornerFlashes[activeCorner], std::min(1.0f, power));
                m_quadCornerFlashes[diagCorner] =
                    std::max(m_quadCornerFlashes[diagCorner], std::min(0.65f, power * 0.40f));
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
    const float quadDecay = std::exp(-dtSec * 3.8f);
    for (float& qf : m_quadCornerFlashes) {
        qf *= quadDecay;
        if (qf < 0.002f) {
            qf = 0.0f;
        }
    }
    m_beatBreath *= std::exp(-dtSec * 5.6f);
    if (m_beatBreath < 0.002f) {
        m_beatBreath = 0.0f;
    }
    m_entryBreath *= std::exp(-dtSec * 2.4f);
    if (m_entryBreath < 0.002f) {
        m_entryBreath = 0.0f;
    }

    // 5. Advance star particles.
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
        s.x += s.vx * dtSec;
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
    const bool quadAlive = m_quadCornerFlashes[0] > 0.002f || m_quadCornerFlashes[1] > 0.002f ||
                           m_quadCornerFlashes[2] > 0.002f || m_quadCornerFlashes[3] > 0.002f;
    const bool drawAnything =
        m_active && w > 8.0f && h > 8.0f &&
        (m_kiaiMix > 0.002f || m_leftFlash > 0.002f || m_rightFlash > 0.002f || m_beatBreath > 0.002f ||
         m_entryBreath > 0.002f || quadAlive || m_activeStarCount > 0);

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
    constexpr int kCornerVerts = 4 * kCornerAngles * kCornerRings * 6;
    constexpr int kHorizonVerts = kHorizonAngles * kHorizonRings * 6;
    constexpr int kRimVerts = 2 * kRimSegments * 6;
    constexpr int kBeamVerts = 2 * kBeamsPerSide * kBeamSlices * kBeamLongSteps * 6;
    constexpr int kStarVerts = kMaxStars * kVertsPerStar;
    constexpr int kMaxVerts =
        kWashVerts + kDomeVerts + kCornerVerts + kHorizonVerts + kRimVerts + kBeamVerts + kStarVerts;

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
    harmonicAccent(m_accentColor, -22.0f, 0.06f, coolR, coolG, coolB);

    float coreL_R = 1.0f, coreL_G = 0.86f, coreL_B = 0.92f;
    harmonicAccent(m_accentColor, -2.0f, 0.28f, coreL_R, coreL_G, coreL_B);

    float coreR_R = 0.88f, coreR_G = 0.92f, coreR_B = 1.0f;
    harmonicAccent(m_accentColor, +16.0f, 0.30f, coreR_R, coreR_G, coreR_B);

    float keyCoreR = 1.0f, keyCoreG = 0.96f, keyCoreB = 0.98f;
    harmonicAccent(m_accentColor, +4.0f, 0.34f, keyCoreR, keyCoreG, keyCoreB);

    const float userGain = static_cast<float>(std::clamp(m_lightIntensity, 0.30, 1.60));
    const float modeGain = (m_stageMode ? 1.0f : 0.80f) * userGain;
    const bool styleOff = (m_lightStyle == QLatin1String("off"));
    const bool isHalo = (m_lightStyle == QLatin1String("halo"));
    const bool isQuad = (m_lightStyle == QLatin1String("quad"));
    const bool showBeams = (m_lightStyle == QLatin1String("beams") || m_lightStyle == QLatin1String("both"));

    const float sideWeight =
        (styleOff || isQuad)
            ? 0.0f
            : (m_lightStyle == QLatin1String("side")
                   ? 1.0f
                   : (m_lightStyle == QLatin1String("both")
                          ? 0.68f
                          : (m_lightStyle == QLatin1String("beams") ? 0.40f : 0.24f)));
    const float beamWeight =
        !showBeams ? 0.0f : (m_lightStyle == QLatin1String("both") ? 0.76f : 1.0f);

    constexpr float kHalfPi = static_cast<float>(0.5 * std::numbers::pi);
    constexpr float kPi = static_cast<float>(std::numbers::pi);
    constexpr float kDegToRad = static_cast<float>(std::numbers::pi / 180.0);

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

        if (!isHalo) {
            const float baseCornerR = std::min(w, h) * (m_stageMode ? 0.30f : 0.24f);
            const float leftCornerI =
                (m_kiaiMix * 0.065f + m_leftFlash * 0.14f + m_entryBreath * 0.15f) * sideGain;
            const float rightCornerI =
                (m_kiaiMix * 0.065f + m_rightFlash * 0.14f + m_entryBreath * 0.15f) * sideGain;

            const float leftCornerRad =
                baseCornerR * (0.88f + 0.22f * m_leftFlash + 0.16f * m_entryBreath);
            const float rightCornerRad =
                baseCornerR * (0.88f + 0.22f * m_rightFlash + 0.16f * m_entryBreath);
            emitCornerBloom(verts, vIdx, 0.0f, h, leftCornerRad, leftCornerRad, -kHalfPi, coreL_R, coreL_G,
                            coreL_B, leftR, leftG, leftB, leftCornerI);
            emitCornerBloom(verts, vIdx, w, h, rightCornerRad, rightCornerRad, kPi, coreR_R, coreR_G, coreR_B,
                            rightR, rightG, rightB, rightCornerI);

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
    // Layer 2A: "Stage Spotlight" ("halo") — Overhead Cathedral Key-Light + Crossing Floor Uplights
    // -------------------------------------------------------------------------
    if (isHalo && (m_kiaiMix > 0.002f || m_beatBreath > 0.002f || m_entryBreath > 0.002f)) {
        const float diag = std::hypot(w, h);
        // 1. Wide soft overhead cathedral key-light descending gently onto the Beat Orb
        const float keySway = std::sin(m_timeSec * 0.36f) * (3.2f * kDegToRad);
        const float keyAngle = kHalfPi + keySway;
        const float keySpread = (m_stageMode ? 30.0f : 26.0f) * kDegToRad;
        const float keyLen = h * (1.14f + 0.12f * m_beatBreath + 0.08f * m_entryBreath);
        const float keyI =
            (m_kiaiMix * 0.085f + m_beatBreath * 0.105f + m_entryBreath * 0.095f) * modeGain;
        const float midR = 0.5f * (leftR + rightR);
        const float midG = 0.5f * (leftG + rightG);
        const float midB = 0.5f * (leftB + rightB);
        emitVolumetricBeam(verts, vIdx, w * 0.50f, -h * 0.14f, keyAngle, keySpread, keyLen, keyCoreR,
                           keyCoreG, keyCoreB, midR, midG, midB, keyI);

        // 2. Four low-angle crossing concert floor uplights sweeping smoothly from bottom corners
        constexpr std::array<float, 2> upBaseDegs{34.0f, 54.0f};
        constexpr std::array<float, 2> upSweepAmps{7.5f, 9.5f};
        constexpr std::array<float, 2> upSweepSpeeds{0.44f, 0.32f};
        constexpr std::array<float, 2> upSpreadDegs{12.0f, 15.0f};

        for (int side = 0; side < 2; ++side) {
            const bool isRight = (side == 1);
            const float ox = isRight ? (w * 1.04f) : (-w * 0.04f);
            const float oy = h * 1.08f;
            const float sidePulse = isRight ? m_rightFlash : m_leftFlash;
            const float br = isRight ? rightR : leftR;
            const float bg = isRight ? rightG : leftG;
            const float bb = isRight ? rightB : leftB;
            const float bcr = isRight ? coreR_R : coreL_R;
            const float bcg = isRight ? coreR_G : coreL_G;
            const float bcb = isRight ? coreR_B : coreL_B;

            for (int bi = 0; bi < 2; ++bi) {
                const auto ubi = static_cast<std::size_t>(bi);
                const float phase = static_cast<float>(bi * 1.9 + side * 1.45);
                const float elevDeg =
                    upBaseDegs[ubi] + std::sin(m_timeSec * upSweepSpeeds[ubi] + phase) * upSweepAmps[ubi];
                // Bottom-left points up-right (-elevDeg); bottom-right points up-left (-180 + elevDeg)
                const float centerAngle =
                    isRight ? (-kPi + elevDeg * kDegToRad) : (-elevDeg * kDegToRad);
                const float halfSpread = upSpreadDegs[ubi] * kDegToRad;
                const float len = diag * (0.72f + 0.14f * sidePulse + 0.08f * m_entryBreath) *
                                  (bi == 1 ? 1.06f : 0.90f);
                const float peakI =
                    (m_kiaiMix * 0.068f + sidePulse * 0.145f + m_entryBreath * 0.08f) * modeGain *
                    (bi == 1 ? 1.08f : 0.88f);
                emitVolumetricBeam(verts, vIdx, ox, oy, centerAngle, halfSpread, len, bcr, bcg, bcb, br, bg,
                                   bb, peakI);
            }
        }

        // 3. Soft curved bottom stage floor mist grounding the uplights
        const float mistI =
            (m_kiaiMix * 0.075f + m_beatBreath * 0.085f + m_entryBreath * 0.12f) * modeGain;
        const float horRx = w * 0.66f * (0.92f + 0.10f * m_beatBreath);
        const float horRy = h * 0.24f * (0.85f + 0.22f * m_beatBreath + 0.16f * m_entryBreath);
        emitBottomHorizonDome(verts, vIdx, w * 0.50f, h * 1.05f, horRx, horRy, keyCoreR, keyCoreG, keyCoreB,
                              midR, midG, midB, mistI);
    }

    // -------------------------------------------------------------------------
    // Layer 2B: "Quad Chase" ("quad") — 4-Corner Clockwise Beat-Synced Radial Domes
    // -------------------------------------------------------------------------
    if (isQuad && (m_kiaiMix > 0.002f || quadAlive || m_entryBreath > 0.002f)) {
        const float baseRx = w * (m_stageMode ? 0.44f : 0.36f);
        const float baseRy = h * (m_stageMode ? 0.52f : 0.44f);
        const float ambient = m_kiaiMix * 0.075f;

        struct CornerSpec {
            float x;
            float y;
            float startA;
            float r, g, b;
            float cr, cg, cb;
        };
        const std::array<CornerSpec, 4> corners{{
            {0.0f, 0.0f, 0.0f, leftR, leftG, leftB, coreL_R, coreL_G, coreL_B},
            {w, 0.0f, kHalfPi, rightR, rightG, rightB, coreR_R, coreR_G, coreR_B},
            {w, h, kPi, coolR, coolG, coolB, coreR_R, coreR_G, coreR_B},
            {0.0f, h, -kHalfPi, leftR, leftG, leftB, coreL_R, coreL_G, coreL_B},
        }};

        for (std::size_t ci = 0; ci < 4; ++ci) {
            const float qf = m_quadCornerFlashes[ci];
            const float peakI =
                std::min(0.46f, ambient + qf * (0.27f + 0.06f * m_entryBreath)) * modeGain;
            if (peakI <= 0.002f) {
                continue;
            }
            const float rx = baseRx * (0.82f + 0.34f * qf + 0.12f * m_entryBreath);
            const float ry = baseRy * (0.82f + 0.34f * qf + 0.12f * m_entryBreath);
            const CornerSpec& cs = corners[ci];
            emitCornerBloom(verts, vIdx, cs.x, cs.y, rx, ry, cs.startA, cs.cr, cs.cg, cs.cb, cs.r, cs.g, cs.b,
                            peakI);
        }

        // Delicate perimeter filaments breathing with the active left/right corners
        const float leftSideMax = std::max(m_quadCornerFlashes[0], m_quadCornerFlashes[3]);
        const float rightSideMax = std::max(m_quadCornerFlashes[1], m_quadCornerFlashes[2]);
        const float rimThick = m_stageMode ? 6.5f : 4.5f;
        emitEdgeFilament(verts, vIdx, w, h, false, rimThick * (0.75f + 0.55f * leftSideMax), coreL_R, coreL_G,
                         coreL_B, (m_kiaiMix * 0.06f + leftSideMax * 0.32f) * modeGain);
        emitEdgeFilament(verts, vIdx, w, h, true, rimThick * (0.75f + 0.55f * rightSideMax), coreR_R, coreR_G,
                         coreR_B, (m_kiaiMix * 0.06f + rightSideMax * 0.32f) * modeGain);
    }

    // -------------------------------------------------------------------------
    // Layer 2C: Soft-Gaussian Sweeping Concert Beams ("beams" / "both")
    // -------------------------------------------------------------------------
    if (beamWeight > 0.01f) {
        const float beamGain = modeGain * beamWeight;
        const float diag = std::hypot(w, h);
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
                const float centerAngle = isRight ? (kPi - sweepDeg * kDegToRad) : (sweepDeg * kDegToRad);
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
    // Layer 3: Selectable One-Shot Star Entry Burst ("stars" | "arc" | "quadstars")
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
            const float alpha = std::clamp(s.alpha * fadeIn * fadeOut * starGain, 0.0f, 0.92f);
            if (alpha < 0.008f) {
                continue;
            }

            const float baseR = s.fromRight ? rightR : leftR;
            const float baseG = s.fromRight ? rightG : leftG;
            const float baseB = s.fromRight ? rightB : leftB;
            const float hR = baseR * 0.65f + 1.00f * 0.35f;
            const float hG = baseG * 0.65f + 0.94f * 0.35f;
            const float hB = baseB * 0.65f + 0.76f * 0.35f;
            const float radius = s.radius * pxScale * (0.76f + 0.24f * fadeIn) * (1.0f - 0.16f * u);
            emitSoftFivePointStar(verts, vIdx, s.x * w, s.y * h, radius, s.angle, hR, hG, hB, alpha);
        }
    }

    while (vIdx < geom->vertexCount()) {
        verts[vIdx++].set(0.0f, 0.0f, 0, 0, 0, 0);
    }

    node->markDirty(QSGNode::DirtyGeometry);
    return node;
}

} // namespace opus::ui
