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
constexpr int kMoteSegments = 8;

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
        // Fuller Gaussian shoulder (-3.05 * t^2) gives bold, rich luminous presence without sharp edges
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

/// Emits a grand, velocity-aligned silk-light plume streak (12 vertices).
void emitLightFeather(QSGGeometry::ColoredPoint2D* verts, int& vIdx, float cx, float cy, float dirX,
                      float dirY, float headLen, float tailLen, float halfW, float r, float g, float b,
                      float intensity) {
    const float px = -dirY * halfW;
    const float py = dirX * halfW;

    const float hx = cx + dirX * headLen;
    const float hy = cy + dirY * headLen;
    const float tx = cx - dirX * tailLen;
    const float ty = cy - dirY * tailLen;
    const float lx = cx - px;
    const float ly = cy - py;
    const float rx = cx + px;
    const float ry = cy + py;

    const float coreI = std::min(1.0f, intensity * 1.12f);
    const float edgeI = intensity * 0.52f;

    setAdditive(verts[vIdx++], cx, cy, 1.0f, 1.0f, 1.0f, coreI);
    setAdditive(verts[vIdx++], lx, ly, r, g, b, edgeI);
    setAdditive(verts[vIdx++], hx, hy, 1.0f, 1.0f, 1.0f, 0.0f);

    setAdditive(verts[vIdx++], cx, cy, 1.0f, 1.0f, 1.0f, coreI);
    setAdditive(verts[vIdx++], hx, hy, 1.0f, 1.0f, 1.0f, 0.0f);
    setAdditive(verts[vIdx++], rx, ry, r, g, b, edgeI);

    setAdditive(verts[vIdx++], cx, cy, 1.0f, 1.0f, 1.0f, coreI);
    setAdditive(verts[vIdx++], rx, ry, r, g, b, edgeI);
    setAdditive(verts[vIdx++], tx, ty, r, g, b, 0.0f);

    setAdditive(verts[vIdx++], cx, cy, 1.0f, 1.0f, 1.0f, coreI);
    setAdditive(verts[vIdx++], tx, ty, r, g, b, 0.0f);
    setAdditive(verts[vIdx++], lx, ly, r, g, b, edgeI);
}

/// Emits a bold translucent crystalline prism diamond facet with luminous specular glint (12 vertices).
void emitPrismFacet(QSGGeometry::ColoredPoint2D* verts, int& vIdx, float cx, float cy, float majorR,
                    float minorR, float angle, float glint, float r, float g, float b, float intensity) {
    const float ca = std::cos(angle);
    const float sa = std::sin(angle);
    const float tipX = ca * majorR;
    const float tipY = sa * majorR;
    const float wingX = -sa * minorR;
    const float wingY = ca * minorR;

    const float pTopX = cx + tipX;
    const float pTopY = cy + tipY;
    const float pBotX = cx - tipX;
    const float pBotY = cy - tipY;
    const float pLeftX = cx - wingX;
    const float pLeftY = cy - wingY;
    const float pRightX = cx + wingX;
    const float pRightY = cy + wingY;

    const float hiI = std::min(1.0f, intensity * (0.86f + 0.30f * glint));
    const float bodyI = intensity * 0.50f;
    const float tipI = intensity * 0.22f;

    setAdditive(verts[vIdx++], cx, cy, 1.0f, 1.0f, 1.0f, hiI);
    setAdditive(verts[vIdx++], pLeftX, pLeftY, r, g, b, bodyI);
    setAdditive(verts[vIdx++], pTopX, pTopY, 1.0f, 1.0f, 1.0f, tipI);

    setAdditive(verts[vIdx++], cx, cy, 1.0f, 1.0f, 1.0f, hiI);
    setAdditive(verts[vIdx++], pTopX, pTopY, 1.0f, 1.0f, 1.0f, tipI);
    setAdditive(verts[vIdx++], pRightX, pRightY, r, g, b, bodyI * 0.82f);

    setAdditive(verts[vIdx++], cx, cy, 1.0f, 1.0f, 1.0f, hiI * 0.88f);
    setAdditive(verts[vIdx++], pRightX, pRightY, r, g, b, bodyI * 0.82f);
    setAdditive(verts[vIdx++], pBotX, pBotY, r, g, b, 0.0f);

    setAdditive(verts[vIdx++], cx, cy, 1.0f, 1.0f, 1.0f, hiI * 0.88f);
    setAdditive(verts[vIdx++], pBotX, pBotY, r, g, b, 0.0f);
    setAdditive(verts[vIdx++], pLeftX, pLeftY, r, g, b, bodyI);
}

/// Emits a sleek optical 4-point lens-flare starlight glint (razor-thin rays, 24 vertices).
void emitOpticalFlare(QSGGeometry::ColoredPoint2D* verts, int& vIdx, float cx, float cy, float outerR,
                      float angle, float r, float g, float b, float intensity) {
    // Ultra-slender inner waist (0.14) makes it look like a crisp anamorphic lens flare, not clipart
    const float innerR = outerR * 0.14f;
    const float ca = std::cos(angle);
    const float sa = std::sin(angle);
    constexpr float kInvSqrt2 = 0.70710678f;
    const std::array<float, 4> cos4{ca, -sa, -ca, sa};
    const std::array<float, 4> sin4{sa, ca, -sa, -ca};

    std::array<float, 4> tipX{};
    std::array<float, 4> tipY{};
    std::array<float, 4> notchX{};
    std::array<float, 4> notchY{};
    for (int k = 0; k < 4; ++k) {
        const auto uk = static_cast<std::size_t>(k);
        const float rayScale = (k % 2 == 0) ? 1.0f : 0.76f;
        tipX[uk] = cx + cos4[uk] * outerR * rayScale;
        tipY[uk] = cy + sin4[uk] * outerR * rayScale;
        const float dx = (cos4[uk] - sin4[uk]) * kInvSqrt2;
        const float dy = (sin4[uk] + cos4[uk]) * kInvSqrt2;
        notchX[uk] = cx + dx * innerR;
        notchY[uk] = cy + dy * innerR;
    }

    const float coreI = std::min(1.0f, intensity * 1.15f);
    const float notchI = intensity * 0.44f;
    for (int k = 0; k < 4; ++k) {
        const auto uk = static_cast<std::size_t>(k);
        const auto uPrev = static_cast<std::size_t>((k + 3) % 4);
        setAdditive(verts[vIdx++], cx, cy, 1.0f, 1.0f, 1.0f, coreI);
        setAdditive(verts[vIdx++], notchX[uPrev], notchY[uPrev], r, g, b, notchI);
        setAdditive(verts[vIdx++], tipX[uk], tipY[uk], r, g, b, 0.0f);

        setAdditive(verts[vIdx++], cx, cy, 1.0f, 1.0f, 1.0f, coreI);
        setAdditive(verts[vIdx++], tipX[uk], tipY[uk], r, g, b, 0.0f);
        setAdditive(verts[vIdx++], notchX[uk], notchY[uk], r, g, b, notchI);
    }
}

/// Emits a soft-feathered circular bokeh mote (8 radial triangles = 24 vertices).
void emitSoftMote(QSGGeometry::ColoredPoint2D* verts, int& vIdx, float cx, float cy, float radius, float r,
                  float g, float b, float intensity) {
    constexpr float kTwoPi = static_cast<float>(2.0 * std::numbers::pi);
    const float stepA = kTwoPi / static_cast<float>(kMoteSegments);
    const float coreI = std::min(1.0f, intensity);
    for (int s = 0; s < kMoteSegments; ++s) {
        const float a0 = static_cast<float>(s) * stepA;
        const float a1 = static_cast<float>(s + 1) * stepA;
        setAdditive(verts[vIdx++], cx, cy, 1.0f, 1.0f, 1.0f, coreI);
        setAdditive(verts[vIdx++], cx + std::cos(a0) * radius, cy + std::sin(a0) * radius, r, g, b, 0.0f);
        setAdditive(verts[vIdx++], cx + std::cos(a1) * radius, cy + std::sin(a1) * radius, r, g, b, 0.0f);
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
                                   m_entryBreath > 0.002f || m_activeParticleCount > 0);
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
        // Grand ONE-SHOT Kiai drop eruption (fires ONLY once at Kiai start — bold, soaring, dramatic!)
        m_entryBreath = 1.0f;
        m_beatBreath = 1.0f;
        m_leftFlash = 1.0f;
        m_rightFlash = 1.0f;
        m_nextIsRight = false;
        const int burstPerSide = m_stageMode ? 32 : 24;
        spawnEntryPlume(false, burstPerSide);
        spawnEntryPlume(true, burstPerSide);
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
    for (Particle& p : m_particles) {
        p.alive = false;
    }
    m_activeParticleCount = 0;
    syncAnimating();
    update();
}

void KiaiLightsItem::spawnEntryPlume(bool fromRight, int count) {
    const int n = std::clamp(count, 1, 36);
    const float dirSign = fromRight ? -1.0f : 1.0f;
    constexpr float kDegToRad = static_cast<float>(std::numbers::pi / 180.0);

    for (int i = 0; i < n; ++i) {
        Particle& p = m_particles[static_cast<std::size_t>(m_nextParticleCursor)];
        m_nextParticleCursor = (m_nextParticleCursor + 1) % kMaxParticles;
        if (!p.alive) {
            ++m_activeParticleCount;
        }
        p.alive = true;
        p.fromRight = fromRight;
        p.age = 0.0f;

        const float rKind = nextRand();
        if (rKind < 0.44f) {
            p.kind = ParticleKind::Feather;
        } else if (rKind < 0.74f) {
            p.kind = ParticleKind::Prism;
        } else {
            p.kind = ParticleKind::Flare;
        }

        // Launch cleanly from the lower-left / lower-right stage corners with broad graceful fan
        const float ox = 0.005f + nextRand() * 0.055f;
        p.x = fromRight ? (1.0f - ox) : ox;
        p.y = 1.00f - nextRand() * 0.03f;

        // Sweeping soaring arcs reaching 70..92% of viewport height like osu! 100-combo / Kiai fountains!
        const float launchDeg = 46.0f + nextRand() * 38.0f;
        const float launchRad = launchDeg * kDegToRad;
        const float speed = 0.92f + nextRand() * 0.72f;

        p.vx = dirSign * std::cos(launchRad) * speed * 0.62f;
        p.vy = -std::sin(launchRad) * speed;
        p.drag = 0.62f + nextRand() * 0.34f;
        p.gravity = 0.48f + nextRand() * 0.22f;
        p.life = 1.45f + nextRand() * 0.95f;
        p.angle = nextRand() * static_cast<float>(2.0 * std::numbers::pi);
        p.spin = (nextRand() - 0.5f) * 3.6f;
        p.shimmerPhase = nextRand() * static_cast<float>(2.0 * std::numbers::pi);

        if (p.kind == ParticleKind::Feather) {
            // Bold soaring silk-light streaks
            p.size = 34.0f + nextRand() * 44.0f;
            p.alpha = 0.78f + nextRand() * 0.22f;
        } else if (p.kind == ParticleKind::Prism) {
            // Luminous translucent glass diamond facets
            p.size = 10.0f + nextRand() * 11.0f;
            p.alpha = 0.74f + nextRand() * 0.24f;
        } else {
            // Crisp anamorphic 4-point optical starlight glints
            p.size = 13.0f + nextRand() * 14.0f;
            p.alpha = 0.80f + nextRand() * 0.20f;
        }
    }
}

void KiaiLightsItem::spawnSideMotes(bool fromRight, int count, float power) {
    const int n = std::clamp(count, 1, 4);
    const float dirSign = fromRight ? -1.0f : 1.0f;
    for (int i = 0; i < n; ++i) {
        Particle& p = m_particles[static_cast<std::size_t>(m_nextParticleCursor)];
        m_nextParticleCursor = (m_nextParticleCursor + 1) % kMaxParticles;
        if (!p.alive) {
            ++m_activeParticleCount;
        }
        p.alive = true;
        p.fromRight = fromRight;
        p.kind = ParticleKind::Mote;
        const float inset = 0.008f + nextRand() * 0.055f;
        p.x = fromRight ? (1.0f - inset) : inset;
        p.y = 0.16f + nextRand() * 0.72f;
        p.vx = dirSign * (0.030f + nextRand() * 0.065f) * (0.85f + 0.25f * power);
        p.vy = -(0.025f + nextRand() * 0.055f);
        p.drag = 1.05f;
        p.gravity = 0.0f;
        p.age = 0.0f;
        p.life = 1.25f + nextRand() * 1.05f;
        p.size = 3.2f + nextRand() * 4.8f;
        p.angle = 0.0f;
        p.spin = 0.0f;
        p.alpha = 0.44f + nextRand() * 0.34f;
        p.shimmerPhase = nextRand() * static_cast<float>(2.0 * std::numbers::pi);
    }
}

void KiaiLightsItem::step(double dtMs) {
    if (!m_active) {
        syncAnimating();
        return;
    }

    const float dtSec = static_cast<float>(std::clamp(dtMs, 0.5, 50.0) * 0.001);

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
                // Gentle floating bokeh motes drifting off the flashing edge (no repeated shooting!)
                spawnSideMotes(flashRight, isDownbeat ? 2 : 1, power);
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

    // 4. Advance soaring entry plume & side bokeh motes.
    int aliveCount = 0;
    for (Particle& p : m_particles) {
        if (!p.alive) {
            continue;
        }
        p.age += dtSec;
        if (p.age >= p.life || p.y < -0.10f || p.y > 1.10f || p.x < -0.06f || p.x > 1.06f) {
            p.alive = false;
            continue;
        }
        const float dragFactor = std::exp(-dtSec * p.drag);
        p.vx *= dragFactor;
        p.vy = p.vy * dragFactor + p.gravity * dtSec;
        p.x += p.vx * dtSec;
        p.y += p.vy * dtSec;
        p.angle += p.spin * dtSec;
        ++aliveCount;
    }
    m_activeParticleCount = aliveCount;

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
         m_entryBreath > 0.002f || m_activeParticleCount > 0);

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
    // - Layer 0: Subtle full-stage beat breath wash (6)
    // - Layer 1: Wide lush alternating Left & Right elliptical Gaussian domes (2 * kDomeAngles * kDomeRings * 6)
    // - Layer 2: Dual lower-corner starburst blooms (2 * kCornerAngles * kCornerRings * 6)
    // - Layer 3: Curved bottom-horizon Kiai entry uplight wave (kHorizonAngles * kHorizonRings * 6)
    // - Layer 4: Luminous Left & Right edge rim bands (2 * kRimSegments * 6)
    // - Layer 5: Grand one-shot soaring Kiai entry plume + soft side motes (kMaxParticles * 24)
    constexpr int kWashVerts = 6;
    constexpr int kDomeVerts = 2 * kDomeAngles * kDomeRings * 6;
    constexpr int kCornerVerts = 2 * kCornerAngles * kCornerRings * 6;
    constexpr int kHorizonVerts = kHorizonAngles * kHorizonRings * 6;
    constexpr int kRimVerts = 2 * kRimSegments * 6;
    constexpr int kParticleVerts = kMaxParticles * 24;
    constexpr int kMaxVerts =
        kWashVerts + kDomeVerts + kCornerVerts + kHorizonVerts + kRimVerts + kParticleVerts;

    if (geom->vertexCount() < kMaxVerts) {
        geom->allocate(kMaxVerts);
    }
    auto* verts = geom->vertexDataAsColoredPoint2D();
    int vIdx = 0;

    // Vivid cover-faithful concert palette (left: primary accent, right: +22 deg silk prism harmonic)
    float leftR = 1.0f, leftG = 0.42f, leftB = 0.72f;
    harmonicAccent(m_accentColor, -6.0f, 0.06f, leftR, leftG, leftB);

    float rightR = 0.56f, rightG = 0.78f, rightB = 1.0f;
    harmonicAccent(m_accentColor, +22.0f, 0.10f, rightR, rightG, rightB);

    float coreL_R = 1.0f, coreL_G = 0.90f, coreL_B = 0.95f;
    harmonicAccent(m_accentColor, -2.0f, 0.46f, coreL_R, coreL_G, coreL_B);

    float coreR_R = 0.92f, coreR_G = 0.95f, coreR_B = 1.0f;
    harmonicAccent(m_accentColor, +16.0f, 0.48f, coreR_R, coreR_G, coreR_B);

    const float modeGain = m_stageMode ? 1.0f : 0.80f;

    // -------------------------------------------------------------------------
    // Layer 0: Subtle Full-Stage Beat Breath Wash (gives the entire stage electric Kiai lift!)
    // -------------------------------------------------------------------------
    const float washI = (m_kiaiMix * 0.028f + m_beatBreath * 0.052f + m_entryBreath * 0.085f) * modeGain;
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

    // -------------------------------------------------------------------------
    // Layer 1: Bold, Lush Alternating Left <-> Right Elliptical Gaussian Side-Blooms
    // -------------------------------------------------------------------------
    const float ambientBase = m_kiaiMix * 0.17f;
    const float leftEnergy =
        std::min(1.0f, ambientBase + m_leftFlash * (0.42f + 0.16f * m_entryBreath));
    const float rightEnergy =
        std::min(1.0f, ambientBase + m_rightFlash * (0.42f + 0.16f * m_entryBreath));

    const float baseRx = w * (m_stageMode ? 0.34f : 0.25f);
    const float baseRy = h * 0.76f;
    const float cy = h * 0.52f;

    const float leftRx = baseRx * (0.86f + 0.36f * m_leftFlash + 0.14f * m_entryBreath);
    const float leftRy = baseRy * (0.94f + 0.14f * m_leftFlash);
    emitSideGaussianDome(verts, vIdx, -w * 0.02f, cy, leftRx, leftRy, false, coreL_R, coreL_G, coreL_B, leftR,
                         leftG, leftB, leftEnergy * modeGain);

    const float rightRx = baseRx * (0.86f + 0.36f * m_rightFlash + 0.14f * m_entryBreath);
    const float rightRy = baseRy * (0.94f + 0.14f * m_rightFlash);
    emitSideGaussianDome(verts, vIdx, w * 1.02f, cy, rightRx, rightRy, true, coreR_R, coreR_G, coreR_B, rightR,
                         rightG, rightB, rightEnergy * modeGain);

    // -------------------------------------------------------------------------
    // Layer 2: Dual Lower-Corner Radial Starburst Blooms (rich concert floor energy, zero cones!)
    // -------------------------------------------------------------------------
    const float baseCornerR = std::min(w, h) * (m_stageMode ? 0.38f : 0.30f);
    const float leftCornerI =
        (m_kiaiMix * 0.14f + m_leftFlash * 0.34f + m_entryBreath * 0.36f) * modeGain;
    const float rightCornerI =
        (m_kiaiMix * 0.14f + m_rightFlash * 0.34f + m_entryBreath * 0.36f) * modeGain;

    emitCornerBloom(verts, vIdx, 0.0f, h, baseCornerR * (0.88f + 0.28f * m_leftFlash + 0.22f * m_entryBreath),
                    false, 1.0f, 1.0f, 1.0f, leftR, leftG, leftB, leftCornerI);
    emitCornerBloom(verts, vIdx, w, h, baseCornerR * (0.88f + 0.28f * m_rightFlash + 0.22f * m_entryBreath),
                    true, 1.0f, 1.0f, 1.0f, rightR, rightG, rightB, rightCornerI);

    // -------------------------------------------------------------------------
    // Layer 3: Curved Bottom-Horizon Kiai Entry Uplight Wave
    // -------------------------------------------------------------------------
    const float uplightI = (m_entryBreath * 0.36f + m_kiaiMix * 0.065f + m_beatBreath * 0.08f) * modeGain;
    if (uplightI > 0.002f) {
        const float midR = 0.5f * (leftR + rightR);
        const float midG = 0.5f * (leftG + rightG);
        const float midB = 0.5f * (leftB + rightB);
        const float midCoreR = 0.5f * (coreL_R + coreR_R);
        const float midCoreG = 0.5f * (coreL_G + coreR_G);
        const float midCoreB = 0.5f * (coreL_B + coreR_B);
        const float horRx = w * 0.66f * (0.90f + 0.20f * (1.0f - m_entryBreath));
        const float horRy = h * 0.28f * (0.72f + 0.52f * m_entryBreath);
        emitBottomHorizonDome(verts, vIdx, w * 0.5f, h * 1.04f, horRx, horRy, midCoreR, midCoreG, midCoreB,
                              midR, midG, midB, uplightI);
    }

    // -------------------------------------------------------------------------
    // Layer 4: Luminous Left & Right Screen-Edge Rim Bands
    // -------------------------------------------------------------------------
    const float rimThick = m_stageMode ? 12.0f : 8.0f;
    emitEdgeFilament(verts, vIdx, w, h, false, rimThick * (0.75f + 0.70f * m_leftFlash), coreL_R, coreL_G,
                     coreL_B, (m_kiaiMix * 0.16f + m_leftFlash * 0.68f) * modeGain);
    emitEdgeFilament(verts, vIdx, w, h, true, rimThick * (0.75f + 0.70f * m_rightFlash), coreR_R, coreR_G,
                     coreR_B, (m_kiaiMix * 0.16f + m_rightFlash * 0.68f) * modeGain);

    // -------------------------------------------------------------------------
    // Layer 5: Grand One-Shot Soaring Kiai Entry Plume + Soft Side Motes
    // -------------------------------------------------------------------------
    if (m_activeParticleCount > 0) {
        const float pxScale = std::clamp(std::min(w, h) / 860.0f, 0.72f, 1.55f);

        for (const Particle& p : m_particles) {
            if (!p.alive) {
                continue;
            }
            const float u = std::clamp(p.age / std::max(0.05f, p.life), 0.0f, 1.0f);
            const float fadeIn = std::min(1.0f, u * 9.0f);
            const float fadeOut = std::pow(1.0f - u, 1.35f);
            const float glint = 0.5f + 0.5f * std::sin(p.age * 8.0f + p.shimmerPhase);
            const float alpha = std::clamp(p.alpha * fadeIn * fadeOut * (0.78f + 0.26f * glint) * modeGain,
                                           0.0f, 0.98f);
            if (alpha < 0.008f) {
                continue;
            }

            const float px = p.x * w;
            const float py = p.y * h;
            const float mr = p.fromRight ? coreR_R : coreL_R;
            const float mg = p.fromRight ? coreR_G : coreL_G;
            const float mb = p.fromRight ? coreR_B : coreL_B;
            const float bodyR = p.fromRight ? rightR : leftR;
            const float bodyG = p.fromRight ? rightG : leftG;
            const float bodyB = p.fromRight ? rightB : leftB;

            if (p.kind == ParticleKind::Feather) {
                const float vpx = p.vx * w;
                const float vpy = p.vy * h;
                const float speedPx = std::hypot(vpx, vpy);
                const float dirX = speedPx > 1.0f ? (vpx / speedPx) : 0.0f;
                const float dirY = speedPx > 1.0f ? (vpy / speedPx) : -1.0f;
                const float stretch = std::clamp(speedPx * 0.025f, 0.45f, 2.2f);
                const float tailLen = p.size * pxScale * (0.78f + 0.72f * stretch) * (1.0f - 0.30f * u);
                const float headLen = std::max(5.0f, tailLen * 0.24f);
                const float halfW = std::clamp(p.size * 0.075f * pxScale, 2.2f, 5.4f) * (1.0f - 0.28f * u);
                emitLightFeather(verts, vIdx, px, py, dirX, dirY, headLen, tailLen, halfW, bodyR, bodyG,
                                 bodyB, alpha);
            } else if (p.kind == ParticleKind::Prism) {
                const float scaleBreath = 0.78f + 0.35f * std::sin(u * static_cast<float>(std::numbers::pi));
                const float majorR = p.size * pxScale * scaleBreath;
                const float minorR =
                    majorR * (0.36f + 0.28f * std::abs(std::cos(p.age * 4.8f + p.shimmerPhase)));
                emitPrismFacet(verts, vIdx, px, py, majorR, minorR, p.angle, glint, bodyR, bodyG, bodyB,
                               alpha);
            } else if (p.kind == ParticleKind::Flare) {
                const float scaleBreath = 0.72f + 0.45f * std::sin(u * static_cast<float>(std::numbers::pi));
                emitOpticalFlare(verts, vIdx, px, py, p.size * pxScale * scaleBreath, p.angle, bodyR, bodyG,
                                 bodyB, alpha);
            } else {
                const float env = std::sin(u * static_cast<float>(std::numbers::pi));
                emitSoftMote(verts, vIdx, px, py, p.size * pxScale, mr, mg, mb, alpha * env);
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
