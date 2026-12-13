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
constexpr int kBubbleSegs = 18;
constexpr int kSpecularSegs = 6;
// Per bubble: inner translucent fan (kBubbleSegs * 3) + glowing shell ring (kBubbleSegs * 6) +
// outer soft halo feather (kBubbleSegs * 6) + upper-left specular highlight dot (kSpecularSegs * 3)
constexpr int kVertsPerBubble = kBubbleSegs * (3 + 6 + 6) + kSpecularSegs * 3;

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

/// Emits one smooth, lush half-elliptical 2D Gaussian bloom dome anchored along the left or right edge.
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

/// Emits a lush quarter-circle radial starburst bloom anchored at the bottom-left or bottom-right corner.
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

/// Emits one redesigned cinematic volumetric Gaussian light beam (zero sharp linear cone edges):
/// 6-slice transverse Gaussian cross-section x 4 longitudinal smooth-attenuation rings.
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
        // True smooth Gaussian profile vanishing strictly to 0 at u = +-1 (zero hard edges!)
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

/// Emits a translucent, hollow liquid-glass light bubble with a crisp luminous shell rim,
/// soft outer glow halo, and an upper-left glass specular highlight dot (`kVertsPerBubble` verts).
void emitLightBubble(QSGGeometry::ColoredPoint2D* verts, int& vIdx, float cx, float cy, float radius,
                     float r, float g, float b, float coreR, float coreG, float coreB, float intensity) {
    constexpr float kTwoPi = static_cast<float>(2.0 * std::numbers::pi);
    const float stepA = kTwoPi / static_cast<float>(kBubbleSegs);

    const float rInner = radius * 0.72f;
    const float rRim = radius * 0.94f;
    const float rOuter = radius * 1.16f;

    // Hollow airy interior (0.07 -> 0.16) -> blazing luminous glass meniscus rim (0.86) -> soft halo (0.0)
    const float centerI = intensity * 0.07f;
    const float innerI = intensity * 0.16f;
    const float rimI = std::min(1.0f, intensity * 0.88f);

    for (int s = 0; s < kBubbleSegs; ++s) {
        const float a0 = static_cast<float>(s) * stepA;
        const float a1 = static_cast<float>(s + 1) * stepA;
        const float c0 = std::cos(a0);
        const float s0 = std::sin(a0);
        const float c1 = std::cos(a1);
        const float s1 = std::sin(a1);

        // Directional Fresnel-like rim shimmer: upper-left catches slightly more silk-white light
        const float f0 = 0.78f + 0.22f * std::max(0.0f, -0.707f * c0 - 0.707f * s0);
        const float f1 = 0.78f + 0.22f * std::max(0.0f, -0.707f * c1 - 0.707f * s1);

        const float ix0 = cx + c0 * rInner;
        const float iy0 = cy + s0 * rInner;
        const float ix1 = cx + c1 * rInner;
        const float iy1 = cy + s1 * rInner;

        const float rx0 = cx + c0 * rRim;
        const float ry0 = cy + s0 * rRim;
        const float rx1 = cx + c1 * rRim;
        const float ry1 = cy + s1 * rRim;

        const float ox0 = cx + c0 * rOuter;
        const float oy0 = cy + s0 * rOuter;
        const float ox1 = cx + c1 * rOuter;
        const float oy1 = cy + s1 * rOuter;

        // 1. Hollow translucent bubble interior fan
        setAdditive(verts[vIdx++], cx, cy, r, g, b, centerI);
        setAdditive(verts[vIdx++], ix0, iy0, r, g, b, innerI);
        setAdditive(verts[vIdx++], ix1, iy1, r, g, b, innerI);

        // 2. Crisp glowing meniscus shell wall (accent -> bright silk core)
        setAdditive(verts[vIdx++], ix0, iy0, r, g, b, innerI);
        setAdditive(verts[vIdx++], rx0, ry0, coreR, coreG, coreB, rimI * f0);
        setAdditive(verts[vIdx++], ix1, iy1, r, g, b, innerI);

        setAdditive(verts[vIdx++], rx0, ry0, coreR, coreG, coreB, rimI * f0);
        setAdditive(verts[vIdx++], rx1, ry1, coreR, coreG, coreB, rimI * f1);
        setAdditive(verts[vIdx++], ix1, iy1, r, g, b, innerI);

        // 3. Soft feathered outer bloom halo
        setAdditive(verts[vIdx++], rx0, ry0, coreR, coreG, coreB, rimI * f0);
        setAdditive(verts[vIdx++], ox0, oy0, r, g, b, 0.0f);
        setAdditive(verts[vIdx++], rx1, ry1, coreR, coreG, coreB, rimI * f1);

        setAdditive(verts[vIdx++], ox0, oy0, r, g, b, 0.0f);
        setAdditive(verts[vIdx++], ox1, oy1, r, g, b, 0.0f);
        setAdditive(verts[vIdx++], rx1, ry1, coreR, coreG, coreB, rimI * f1);
    }

    // 4. Crisp upper-left liquid-glass specular reflection glint inside the bubble
    const float specX = cx - radius * 0.34f;
    const float specY = cy - radius * 0.34f;
    const float specR = std::max(1.5f, radius * 0.24f);
    const float specI = std::min(1.0f, intensity * 0.92f);
    const float specStep = kTwoPi / static_cast<float>(kSpecularSegs);
    for (int s = 0; s < kSpecularSegs; ++s) {
        const float a0 = static_cast<float>(s) * specStep;
        const float a1 = static_cast<float>(s + 1) * specStep;
        setAdditive(verts[vIdx++], specX, specY, 1.0f, 1.0f, 1.0f, specI);
        setAdditive(verts[vIdx++], specX + std::cos(a0) * specR, specY + std::sin(a0) * specR, coreR, coreG,
                    coreB, 0.0f);
        setAdditive(verts[vIdx++], specX + std::cos(a1) * specR, specY + std::sin(a1) * specR, coreR, coreG,
                    coreB, 0.0f);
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
    const bool want = m_active && (m_kiai || m_kiaiMix > 0.002f || m_leftFlash > 0.002f ||
                                   m_rightFlash > 0.002f || m_beatBreath > 0.002f ||
                                   m_entryBreath > 0.002f || m_activeBubbleCount > 0);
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
        // Grand ONE-SHOT Kiai drop bubble eruption (fires ONLY once at Kiai start!)
        m_entryBreath = 1.0f;
        m_beatBreath = 1.0f;
        m_leftFlash = 1.0f;
        m_rightFlash = 1.0f;
        m_nextIsRight = false;
        if (m_bubblesEnabled) {
            const int burstPerSide = m_stageMode ? 34 : 26;
            spawnEntryBubbles(false, burstPerSide);
            spawnEntryBubbles(true, burstPerSide);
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
    const QString valid = (norm == QLatin1String("side") || norm == QLatin1String("beams") ||
                           norm == QLatin1String("both") || norm == QLatin1String("off"))
                              ? norm
                              : QStringLiteral("side");
    if (m_lightStyle == valid) {
        return;
    }
    m_lightStyle = valid;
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

void KiaiLightsItem::setBubblesEnabled(bool enabled) {
    if (m_bubblesEnabled == enabled) {
        return;
    }
    m_bubblesEnabled = enabled;
    if (!m_bubblesEnabled) {
        for (Bubble& b : m_bubbles) {
            b.alive = false;
        }
        m_activeBubbleCount = 0;
        syncAnimating();
    }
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
    m_lastBeatIndex = -999999;
    m_lastTpTimeMs = -1e12;
    m_nextIsRight = false;
    for (Bubble& b : m_bubbles) {
        b.alive = false;
    }
    m_activeBubbleCount = 0;
    syncAnimating();
    update();
}

void KiaiLightsItem::spawnEntryBubbles(bool fromRight, int count) {
    const int n = std::clamp(count, 1, 38);
    const float dirSign = fromRight ? -1.0f : 1.0f;
    constexpr float kDegToRad = static_cast<float>(std::numbers::pi / 180.0);

    for (int i = 0; i < n; ++i) {
        Bubble& b = m_bubbles[static_cast<std::size_t>(m_nextBubbleCursor)];
        m_nextBubbleCursor = (m_nextBubbleCursor + 1) % kMaxBubbles;
        if (!b.alive) {
            ++m_activeBubbleCount;
        }
        b.alive = true;
        b.fromRight = fromRight;
        b.age = 0.0f;

        // Launch cleanly from lower-left / lower-right stage corners
        const float ox = 0.008f + nextRand() * 0.065f;
        b.x = fromRight ? (1.0f - ox) : ox;
        b.y = 1.01f - nextRand() * 0.04f;

        // Rich organic bubble size hierarchy: hero glass bubbles (16..29 px), medium (9..16 px), fizz (4..9 px)
        const float tier = nextRand();
        if (tier < 0.28f) {
            b.radius = 16.0f + nextRand() * 13.0f;
            b.alpha = 0.72f + nextRand() * 0.22f;
        } else if (tier < 0.70f) {
            b.radius = 9.0f + nextRand() * 7.5f;
            b.alpha = 0.76f + nextRand() * 0.22f;
        } else {
            b.radius = 4.2f + nextRand() * 4.8f;
            b.alpha = 0.70f + nextRand() * 0.26f;
        }

        // Joyous sweeping upward fan reaching 70..94% height, then gracefully decelerating into buoyant float!
        const float launchDeg = 44.0f + nextRand() * 40.0f;
        const float launchRad = launchDeg * kDegToRad;
        const float speed = 0.85f + nextRand() * 0.78f;

        b.vx = dirSign * std::cos(launchRad) * speed * 0.60f;
        b.vy = -std::sin(launchRad) * speed;
        // Authentic bubble drag + gentle buoyancy lift + natural side-to-side wobble as they rise
        b.drag = 1.05f + nextRand() * 0.55f;
        b.buoyancy = -(0.045f + nextRand() * 0.055f);
        b.wobbleAmp = 0.012f + nextRand() * 0.022f;
        b.wobbleFreq = 2.6f + nextRand() * 2.8f;
        b.wobblePhase = nextRand() * static_cast<float>(2.0 * std::numbers::pi);
        b.life = 1.65f + nextRand() * 1.15f;
    }
}

void KiaiLightsItem::spawnEdgeBubble(bool fromRight) {
    Bubble& b = m_bubbles[static_cast<std::size_t>(m_nextBubbleCursor)];
    m_nextBubbleCursor = (m_nextBubbleCursor + 1) % kMaxBubbles;
    if (!b.alive) {
        ++m_activeBubbleCount;
    }
    b.alive = true;
    b.fromRight = fromRight;
    b.age = 0.0f;
    const float inset = 0.012f + nextRand() * 0.055f;
    b.x = fromRight ? (1.0f - inset) : inset;
    b.y = 0.35f + nextRand() * 0.60f;
    b.vx = (fromRight ? -1.0f : 1.0f) * (0.012f + nextRand() * 0.024f);
    b.vy = -(0.08f + nextRand() * 0.10f);
    b.drag = 0.65f;
    b.buoyancy = -0.05f;
    b.wobbleAmp = 0.010f + nextRand() * 0.014f;
    b.wobbleFreq = 2.4f + nextRand() * 2.2f;
    b.wobblePhase = nextRand() * static_cast<float>(2.0 * std::numbers::pi);
    b.life = 1.60f + nextRand() * 1.10f;
    b.radius = 4.5f + nextRand() * 6.5f;
    b.alpha = 0.42f + nextRand() * 0.28f;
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

    // 2. Bold alternating Left <-> Right osu!lazer beat flashes (NO mid-chorus fountain spam!).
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
                // One tiny calm rising edge bubble on downbeats only (main eruption is entry-only!)
                if (isDownbeat && m_bubblesEnabled) {
                    spawnEdgeBubble(flashRight);
                }
            }
            m_lastBeatIndex = beatIdx;
            m_lastTpTimeMs = tpTime;
        }
    }

    // 3. Smooth exponential decays calibrated for vibrant yet silky-comfortable pulsing.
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

    // 4. Advance buoyant optical bubbles with smooth drag & gentle sinusoidal drift wobble.
    int aliveCount = 0;
    for (Bubble& b : m_bubbles) {
        if (!b.alive) {
            continue;
        }
        b.age += dtSec;
        if (b.age >= b.life || b.y < -0.10f || b.x < -0.08f || b.x > 1.08f) {
            b.alive = false;
            continue;
        }
        const float dragFactor = std::exp(-dtSec * b.drag);
        b.vx *= dragFactor;
        b.vy = b.vy * dragFactor + b.buoyancy * dtSec;
        const float wobbleVx = std::cos(b.age * b.wobbleFreq + b.wobblePhase) * b.wobbleAmp;
        b.x += (b.vx + wobbleVx) * dtSec;
        b.y += b.vy * dtSec;
        ++aliveCount;
    }
    m_activeBubbleCount = aliveCount;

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
         m_entryBreath > 0.002f || m_activeBubbleCount > 0);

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

    // Fixed single-draw-call vertex budget (zero per-frame GPU buffer reallocations):
    constexpr int kWashVerts = 6;
    constexpr int kDomeVerts = 2 * kDomeAngles * kDomeRings * 6;
    constexpr int kCornerVerts = 2 * kCornerAngles * kCornerRings * 6;
    constexpr int kHorizonVerts = kHorizonAngles * kHorizonRings * 6;
    constexpr int kRimVerts = 2 * kRimSegments * 6;
    constexpr int kBeamVerts = 2 * kBeamsPerSide * kBeamSlices * kBeamLongSteps * 6;
    constexpr int kBubbleVerts = kMaxBubbles * kVertsPerBubble;
    constexpr int kMaxVerts =
        kWashVerts + kDomeVerts + kCornerVerts + kHorizonVerts + kRimVerts + kBeamVerts + kBubbleVerts;

    if (geom->vertexCount() < kMaxVerts) {
        geom->allocate(kMaxVerts);
    }
    auto* verts = geom->vertexDataAsColoredPoint2D();
    int vIdx = 0;

    // Vivid cover-faithful concert palette (rich saturation, never white-clipped!)
    float leftR = 1.0f, leftG = 0.42f, leftB = 0.72f;
    harmonicAccent(m_accentColor, -6.0f, 0.04f, leftR, leftG, leftB);

    float rightR = 0.56f, rightG = 0.78f, rightB = 1.0f;
    harmonicAccent(m_accentColor, +22.0f, 0.06f, rightR, rightG, rightB);

    float coreL_R = 1.0f, coreL_G = 0.86f, coreL_B = 0.92f;
    harmonicAccent(m_accentColor, -2.0f, 0.28f, coreL_R, coreL_G, coreL_B);

    float coreR_R = 0.88f, coreR_G = 0.92f, coreR_B = 1.0f;
    harmonicAccent(m_accentColor, +16.0f, 0.30f, coreR_R, coreR_G, coreR_B);

    const float userGain = static_cast<float>(std::clamp(m_lightIntensity, 0.30, 1.60));
    const float modeGain = (m_stageMode ? 1.0f : 0.78f) * userGain;
    const bool styleOff = (m_lightStyle == QLatin1String("off"));
    const bool showBeams = (m_lightStyle == QLatin1String("beams") || m_lightStyle == QLatin1String("both"));
    // Carefully balanced weights so no layer combination ever overexposes / clips to flat white!
    const float sideWeight =
        styleOff ? 0.0f
                 : (m_lightStyle == QLatin1String("beams") ? 0.40f
                                                           : (m_lightStyle == QLatin1String("both") ? 0.68f : 1.0f));
    const float beamWeight =
        !showBeams ? 0.0f : (m_lightStyle == QLatin1String("both") ? 0.76f : 1.0f);

    // -------------------------------------------------------------------------
    // Layer 0: Ultra-Delicate Stage Beat Breath (adds depth without ever turning milky)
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
    // Layer 1: Calibrated Alternating Left <-> Right Elliptical Gaussian Side-Blooms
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

        // Soft Lower-Corner Blooms (calibrated so corner sum never clips to white)
        const float baseCornerR = std::min(w, h) * (m_stageMode ? 0.30f : 0.24f);
        const float leftCornerI =
            (m_kiaiMix * 0.065f + m_leftFlash * 0.14f + m_entryBreath * 0.15f) * sideGain;
        const float rightCornerI =
            (m_kiaiMix * 0.065f + m_rightFlash * 0.14f + m_entryBreath * 0.15f) * sideGain;

        emitCornerBloom(verts, vIdx, 0.0f, h,
                        baseCornerR * (0.88f + 0.22f * m_leftFlash + 0.16f * m_entryBreath), false, coreL_R,
                        coreL_G, coreL_B, leftR, leftG, leftB, leftCornerI);
        emitCornerBloom(verts, vIdx, w, h,
                        baseCornerR * (0.88f + 0.22f * m_rightFlash + 0.16f * m_entryBreath), true, coreR_R,
                        coreR_G, coreR_B, rightR, rightG, rightB, rightCornerI);

        // Curved Bottom-Horizon Kiai Entry Uplight Wave
        const float uplightI = (m_entryBreath * 0.18f + m_kiaiMix * 0.032f + m_beatBreath * 0.035f) * sideGain;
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

        // Crisp Luminous Screen-Edge Rim Bands
        const float rimThick = m_stageMode ? 7.0f : 5.0f;
        emitEdgeFilament(verts, vIdx, w, h, false, rimThick * (0.80f + 0.55f * m_leftFlash), coreL_R, coreL_G,
                         coreL_B, (m_kiaiMix * 0.08f + m_leftFlash * 0.36f) * sideGain);
        emitEdgeFilament(verts, vIdx, w, h, true, rimThick * (0.80f + 0.55f * m_rightFlash), coreR_R, coreR_G,
                         coreR_B, (m_kiaiMix * 0.08f + m_rightFlash * 0.36f) * sideGain);
    }

    // -------------------------------------------------------------------------
    // Layer 2: Redesigned Cinematic Soft-Gaussian Sweeping Concert Beams (zero hard cone edges!)
    // -------------------------------------------------------------------------
    if (beamWeight > 0.01f) {
        const float beamGain = modeGain * beamWeight;
        const float diag = std::hypot(w, h);
        constexpr float kDegToRad = static_cast<float>(std::numbers::pi / 180.0);
        // Sweeping softly downward & inward from off-screen top-left / top-right stage rigging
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
                // Point downward-right from top-left, or downward-left from top-right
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
    // Layer 3: Translucent Hollow Liquid-Glass Light Bubbles
    // -------------------------------------------------------------------------
    if (m_activeBubbleCount > 0 && m_bubblesEnabled) {
        const float pxScale = std::clamp(std::min(w, h) / 860.0f, 0.75f, 1.55f);
        const float bubbleGain = (m_stageMode ? 1.0f : 0.84f) * std::clamp(userGain, 0.65f, 1.25f);

        for (const Bubble& b : m_bubbles) {
            if (!b.alive) {
                continue;
            }
            const float u = std::clamp(b.age / std::max(0.05f, b.life), 0.0f, 1.0f);
            const float fadeIn = std::min(1.0f, u * 7.5f);
            const float fadeOut = std::pow(1.0f - u, 1.25f);
            const float alpha = std::clamp(b.alpha * fadeIn * fadeOut * bubbleGain, 0.0f, 0.90f);
            if (alpha < 0.008f) {
                continue;
            }
            const float popExpand =
                (u > 0.75f) ? (1.0f + ((u - 0.75f) / 0.25f) * 0.20f) : (0.72f + 0.28f * fadeIn);
            const float radius = b.radius * pxScale * popExpand;
            const float bodyR = b.fromRight ? rightR : leftR;
            const float bodyG = b.fromRight ? rightG : leftG;
            const float bodyB = b.fromRight ? rightB : leftB;
            const float cR = b.fromRight ? coreR_R : coreL_R;
            const float cG = b.fromRight ? coreR_G : coreL_G;
            const float cB = b.fromRight ? coreR_B : coreL_B;

            emitLightBubble(verts, vIdx, b.x * w, b.y * h, radius, bodyR, bodyG, bodyB, cR, cG, cB, alpha);
        }
    }

    while (vIdx < geom->vertexCount()) {
        verts[vIdx++].set(0.0f, 0.0f, 0, 0, 0, 0);
    }

    node->markDirty(QSGNode::DirtyGeometry);
    return node;
}

} // namespace opus::ui
