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

constexpr int kCurtainCols = 4;
constexpr int kCurtainRows = 4;
constexpr int kBeamCountPerSide = 3;
constexpr int kFlareSegments = 16;

/// Hardware-additive premultiplied vertex (`ONE, ONE_MINUS_SRC_ALPHA` with `a = 0` -> `dst + src`).
inline void setAdditive(QSGGeometry::ColoredPoint2D& v, float x, float y, float r, float g, float b,
                        float intensity) {
    const float k = std::clamp(intensity, 0.0f, 1.0f);
    v.set(x, y, static_cast<std::uint8_t>(std::lround(std::clamp(r * k, 0.0f, 1.0f) * 255.0f)),
          static_cast<std::uint8_t>(std::lround(std::clamp(g * k, 0.0f, 1.0f) * 255.0f)),
          static_cast<std::uint8_t>(std::lround(std::clamp(b * k, 0.0f, 1.0f) * 255.0f)), 0u);
}

void harmonicKiaiColor(const QColor& base, float hueShiftDeg, float liftWhite, float& outR, float& outG,
                       float& outB) {
    float h = 0.0f;
    float s = 0.0f;
    float l = 0.0f;
    base.getHslF(&h, &s, &l);
    if (h < 0.0f) {
        // Achromatic cover -> luminous icy-champagne starlight instead of flat grey.
        h = 0.58f;
        s = 0.36f;
        l = 0.72f;
    }
    h = std::fmod(h + hueShiftDeg / 360.0f + 1.0f, 1.0f);
    s = std::clamp(std::max(s, 0.56f), 0.32f, 0.94f);
    l = std::clamp(std::max(l, 0.56f), 0.50f, 0.78f);
    const QColor c = QColor::fromHslF(h, s, l);
    outR = static_cast<float>(c.redF()) * (1.0f - liftWhite) + liftWhite;
    outG = static_cast<float>(c.greenF()) * (1.0f - liftWhite) + liftWhite;
    outB = static_cast<float>(c.blueF()) * (1.0f - liftWhite) + liftWhite;
}

inline void emitQuad(QSGGeometry::ColoredPoint2D* verts, int& vIdx, float x0, float y0, float r0, float g0,
                     float b0, float i0, float x1, float y1, float r1, float g1, float b1, float i1,
                     float x2, float y2, float r2, float g2, float b2, float i2, float x3, float y3,
                     float r3, float g3, float b3, float i3) {
    setAdditive(verts[vIdx++], x0, y0, r0, g0, b0, i0);
    setAdditive(verts[vIdx++], x1, y1, r1, g1, b1, i1);
    setAdditive(verts[vIdx++], x2, y2, r2, g2, b2, i2);

    setAdditive(verts[vIdx++], x1, y1, r1, g1, b1, i1);
    setAdditive(verts[vIdx++], x3, y3, r3, g3, b3, i3);
    setAdditive(verts[vIdx++], x2, y2, r2, g2, b2, i2);
}

/// Emits a crisp 4-point osu! Kiai starlight burst (24 vertices = 8 additive triangles).
void emitFourPointStar(QSGGeometry::ColoredPoint2D* verts, int& vIdx, float cx, float cy, float outerR,
                       float angle, float r, float g, float b, float intensity) {
    const float innerR = outerR * 0.24f;
    const float diagR = outerR * 0.42f;
    const float ca = std::cos(angle);
    const float sa = std::sin(angle);

    // 4 primary long rays at 0, 90, 180, 270 deg + 4 inner notches at 45, 135, 225, 315 deg
    std::array<float, 4> tipX{};
    std::array<float, 4> tipY{};
    std::array<float, 4> notchX{};
    std::array<float, 4> notchY{};

    constexpr float kInvSqrt2 = 0.70710678f;
    const std::array<float, 4> cos4{ca, -sa, -ca, sa};
    const std::array<float, 4> sin4{sa, ca, -sa, -ca};

    for (int k = 0; k < 4; ++k) {
        const float rayScale = (k % 2 == 0) ? 1.0f : 0.88f;
        tipX[static_cast<std::size_t>(k)] = cx + cos4[static_cast<std::size_t>(k)] * outerR * rayScale;
        tipY[static_cast<std::size_t>(k)] = cy + sin4[static_cast<std::size_t>(k)] * outerR * rayScale;

        // 45-degree rotated direction
        const float dx = (cos4[static_cast<std::size_t>(k)] - sin4[static_cast<std::size_t>(k)]) * kInvSqrt2;
        const float dy = (sin4[static_cast<std::size_t>(k)] + cos4[static_cast<std::size_t>(k)]) * kInvSqrt2;
        notchX[static_cast<std::size_t>(k)] = cx + dx * innerR;
        notchY[static_cast<std::size_t>(k)] = cy + dy * innerR;
    }

    const float coreI = std::min(1.0f, intensity * 1.15f);
    const float notchI = intensity * 0.42f;
    for (int k = 0; k < 4; ++k) {
        const auto uk = static_cast<std::size_t>(k);
        const auto uPrev = static_cast<std::size_t>((k + 3) % 4);
        // White-hot center -> accent-tinted notches -> tapered glowing spike tips
        setAdditive(verts[vIdx++], cx, cy, 1.0f, 0.98f, 0.95f, coreI);
        setAdditive(verts[vIdx++], notchX[uPrev], notchY[uPrev], r, g, b, notchI);
        setAdditive(verts[vIdx++], tipX[uk], tipY[uk], r, g, b, 0.0f);

        setAdditive(verts[vIdx++], cx, cy, 1.0f, 0.98f, 0.95f, coreI);
        setAdditive(verts[vIdx++], tipX[uk], tipY[uk], r, g, b, 0.0f);
        setAdditive(verts[vIdx++], notchX[uk], notchY[uk], r, g, b, notchI);
    }
    (void)diagR;
}

/// Emits a velocity-aligned luminous diamond/comet spark (12 vertices = 4 additive triangles).
void emitKineticSpark(QSGGeometry::ColoredPoint2D* verts, int& vIdx, float cx, float cy, float dirX,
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

    const float coreI = std::min(1.0f, intensity * 1.05f);
    const float sideI = intensity * 0.45f;

    // Front diamond cone (white-hot center -> crisp leading tip)
    setAdditive(verts[vIdx++], cx, cy, 1.0f, 0.98f, 0.96f, coreI);
    setAdditive(verts[vIdx++], lx, ly, r, g, b, sideI);
    setAdditive(verts[vIdx++], hx, hy, 1.0f, 0.99f, 0.97f, 0.0f);

    setAdditive(verts[vIdx++], cx, cy, 1.0f, 0.98f, 0.96f, coreI);
    setAdditive(verts[vIdx++], hx, hy, 1.0f, 0.99f, 0.97f, 0.0f);
    setAdditive(verts[vIdx++], rx, ry, r, g, b, sideI);

    // Trailing fading comet tail
    setAdditive(verts[vIdx++], cx, cy, 1.0f, 0.98f, 0.96f, coreI);
    setAdditive(verts[vIdx++], rx, ry, r, g, b, sideI);
    setAdditive(verts[vIdx++], tx, ty, r, g, b, 0.0f);

    setAdditive(verts[vIdx++], cx, cy, 1.0f, 0.98f, 0.96f, coreI);
    setAdditive(verts[vIdx++], tx, ty, r, g, b, 0.0f);
    setAdditive(verts[vIdx++], lx, ly, r, g, b, sideI);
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
    const bool want = m_active && (m_kiai || m_kiaiMix > 0.002f || m_ignitionFlash > 0.002f ||
                                   m_beatPulse > 0.002f || m_activeSparkCount > 0);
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
        // Dramatic osu!lazer Kiai drop ignition: bright starburst flare + twin fountain celebration!
        m_ignitionFlash = 1.0f;
        m_beatPulse = 1.0f;
        m_downbeatPulse = 1.0f;
        spawnFountainBurst(16, 1.25f, true);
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
    m_ignitionFlash = 0.0f;
    m_beatPulse = 0.0f;
    m_downbeatPulse = 0.0f;
    m_smoothEnergy = 0.0f;
    m_ambientSpawnAcc = 0.0f;
    m_lastBeatIndex = -999999;
    m_lastTpTimeMs = -1e12;
    for (Spark& s : m_sparks) {
        s.alive = false;
    }
    m_activeSparkCount = 0;
    syncAnimating();
    update();
}

void KiaiLightsItem::spawnOneSpark(bool fromRight, float power, bool ambientSide) {
    Spark& s = m_sparks[static_cast<std::size_t>(m_nextSparkCursor)];
    m_nextSparkCursor = (m_nextSparkCursor + 1) % kMaxSparks;
    if (!s.alive) {
        ++m_activeSparkCount;
    }
    s.alive = true;
    s.age = 0.0f;

    const float dirSign = fromRight ? -1.0f : 1.0f;
    if (ambientSide) {
        // Rising floating starlight embers drifting softly along the glowing screen flanks
        s.isStar = (nextRand() < 0.62f);
        const float edgeInset = 0.012f + nextRand() * 0.095f;
        s.x = fromRight ? (1.0f - edgeInset) : edgeInset;
        s.y = 0.25f + nextRand() * 0.72f;
        s.vx = dirSign * (0.018f + nextRand() * 0.045f);
        s.vy = -(0.09f + nextRand() * 0.16f);
        s.life = 1.05f + nextRand() * 0.85f;
        s.size = s.isStar ? (6.5f + nextRand() * 8.5f) : (5.0f + nextRand() * 6.5f);
        s.alpha = 0.50f + nextRand() * 0.36f;
    } else {
        // Iconic osu! Kiai Corner Fountain eruption: graceful inward-upward parabolic starlight arcs!
        s.isStar = (nextRand() < 0.56f);
        const float originJitterX = nextRand() * 0.025f;
        const float originJitterY = nextRand() * 0.025f;
        s.x = fromRight ? (0.988f - originJitterX) : (0.012f + originJitterX);
        s.y = 0.975f - originJitterY;

        // Fan angles from steep upward (~76 deg) to sweeping flank arc (~42 deg)
        const float launchDeg = 42.0f + nextRand() * 36.0f;
        const float launchRad = launchDeg * (static_cast<float>(std::numbers::pi) / 180.0f);
        const float speed = (0.42f + nextRand() * 0.44f) * (0.85f + 0.30f * power);
        s.vx = dirSign * std::cos(launchRad) * speed * 0.72f;
        s.vy = -std::sin(launchRad) * speed;
        s.life = 0.95f + nextRand() * 0.80f;
        s.size = s.isStar ? (8.0f + nextRand() * 11.5f) * (0.88f + 0.22f * power)
                          : (6.0f + nextRand() * 9.0f) * (0.88f + 0.22f * power);
        s.alpha = 0.68f + nextRand() * 0.30f;
    }

    s.angle = nextRand() * static_cast<float>(2.0 * std::numbers::pi);
    s.spin = (nextRand() - 0.5f) * 4.4f;
    s.twinkleFreq = 7.5f + nextRand() * 10.5f;
    s.twinklePhase = nextRand() * static_cast<float>(2.0 * std::numbers::pi);
    s.tintMix = nextRand();
}

void KiaiLightsItem::spawnFountainBurst(int countPerSide, float power, bool includeAmbientSide) {
    const int n = std::clamp(countPerSide, 1, 24);
    for (int i = 0; i < n; ++i) {
        spawnOneSpark(false, power, false);
        spawnOneSpark(true, power, false);
    }
    if (includeAmbientSide) {
        for (int i = 0; i < 4; ++i) {
            spawnOneSpark(false, power, true);
            spawnOneSpark(true, power, true);
        }
    }
}

void KiaiLightsItem::step(double dtMs) {
    if (!m_active) {
        syncAnimating();
        return;
    }

    const float dtSec = static_cast<float>(std::clamp(dtMs, 0.5, 50.0) * 0.001);
    m_timeSec = std::fmod(m_timeSec + dtSec, 6283.185f);

    // 1. Smooth Kiai envelope (snappy 160 ms rise on chorus drop, graceful 420 ms tail on exit).
    const float kiaiTarget = (m_kiai && m_playing) ? 1.0f : 0.0f;
    const float kMixRate = (kiaiTarget > m_kiaiMix) ? 8.5f : 3.2f;
    m_kiaiMix += (kiaiTarget - m_kiaiMix) * (1.0f - std::exp(-dtSec * kMixRate));
    if (m_kiaiMix < 0.0015f && kiaiTarget == 0.0f) {
        m_kiaiMix = 0.0f;
    }

    const float rawE = static_cast<float>(m_energy);
    m_smoothEnergy += (rawE - m_smoothEnergy) * (1.0f - std::exp(-dtSec * 10.0f));

    // 2. Beat-synchronized Kiai pulse & corner fountain trigger.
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
                const float intensity = std::clamp(static_cast<float>(m_beatIntensity), 0.35f, 1.5f);
                const float hitPower = std::clamp((0.68f + 0.40f * m_smoothEnergy) * intensity, 0.35f, 1.35f);
                m_beatPulse = std::max(m_beatPulse, std::min(1.0f, hitPower));
                m_beatParity = !m_beatParity;
                if (isDownbeat) {
                    m_downbeatPulse = 1.0f;
                    spawnFountainBurst(m_stageMode ? 9 : 6, hitPower * 1.12f, true);
                } else {
                    spawnFountainBurst(m_stageMode ? 5 : 3, hitPower * 0.86f, false);
                }
            }
            m_lastBeatIndex = beatIdx;
            m_lastTpTimeMs = tpTime;
        }

        // Gentle continuous rising starlight shimmer along the edges between beats
        m_ambientSpawnAcc += dtSec * (m_stageMode ? 11.0f : 7.0f);
        while (m_ambientSpawnAcc >= 1.0f) {
            m_ambientSpawnAcc -= 1.0f;
            spawnOneSpark(nextRand() >= 0.5f, 0.75f, true);
        }
    } else {
        m_ambientSpawnAcc = 0.0f;
    }

    // Exponential beat & ignition decays
    m_ignitionFlash *= std::exp(-dtSec * 4.2f);
    if (m_ignitionFlash < 0.002f) {
        m_ignitionFlash = 0.0f;
    }
    m_beatPulse *= std::exp(-dtSec * 6.4f);
    if (m_beatPulse < 0.002f) {
        m_beatPulse = 0.0f;
    }
    m_downbeatPulse *= std::exp(-dtSec * 3.8f);
    if (m_downbeatPulse < 0.002f) {
        m_downbeatPulse = 0.0f;
    }

    // 3. Advance active starlight & diamond sparks with parabolic gravity + air drag.
    int aliveCount = 0;
    const float drag = std::exp(-dtSec * 0.62f);
    for (Spark& s : m_sparks) {
        if (!s.alive) {
            continue;
        }
        s.age += dtSec;
        if (s.age >= s.life || s.y > 1.08f || s.x < -0.06f || s.x > 1.06f) {
            s.alive = false;
            continue;
        }
        s.vx *= drag;
        // Gravity arcs fountain bursts down gracefully; slow ambient stars float gently upward
        const float gravity = (s.vy < -0.22f || s.age > 0.25f) ? 0.52f : 0.08f;
        s.vy = s.vy * drag + gravity * dtSec;
        s.x += s.vx * dtSec;
        s.y += s.vy * dtSec;
        s.angle += s.spin * dtSec;
        ++aliveCount;
    }
    m_activeSparkCount = aliveCount;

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
        (m_kiaiMix > 0.002f || m_ignitionFlash > 0.002f || m_beatPulse > 0.002f || m_activeSparkCount > 0);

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

    // Fixed upper-bound geometry budget (zero per-frame GPU buffer reallocations):
    // - Layer 1: Left & right rhythmic curtains (2 * kCurtainCols * kCurtainRows * 6) + bottom footlight (18)
    // - Layer 2: Volumetric sweeping beams (2 * kBeamCountPerSide * 12)
    // - Layer 3: Corner horizon starburst flares (2 * kFlareSegments * 6)
    // - Layer 4: Starlight & diamond spark pool (kMaxSparks * 24)
    constexpr int kCurtainVerts = 2 * kCurtainCols * kCurtainRows * 6 + 3 * 6;
    constexpr int kBeamVerts = 2 * kBeamCountPerSide * 12;
    constexpr int kFlareVerts = 2 * kFlareSegments * 9;
    constexpr int kSparkVerts = kMaxSparks * 24;
    constexpr int kMaxVerts = kCurtainVerts + kBeamVerts + kFlareVerts + kSparkVerts;

    if (geom->vertexCount() < kMaxVerts) {
        geom->allocate(kMaxVerts);
    }
    auto* verts = geom->vertexDataAsColoredPoint2D();
    int vIdx = 0;

    // Stage-mode gets full euphoric punch; split Now Playing stays tastefully framed so text stays crisp.
    const float modeGain = m_stageMode ? 1.0f : 0.76f;
    const float env = std::clamp(m_kiaiMix + m_ignitionFlash * 0.55f, 0.0f, 1.25f) * modeGain;
    const float beat = m_beatPulse;
    const float downbeat = m_downbeatPulse;
    const float ign = m_ignitionFlash;

    // 3-stop concert lighting palette derived from album accent + warm osu! Kiai champagne-gold
    float priR = 1.0f, priG = 0.40f, priB = 0.72f;
    harmonicKiaiColor(m_accentColor, 0.0f, 0.08f, priR, priG, priB);

    float prismR = 0.48f, prismG = 0.84f, prismB = 1.0f;
    harmonicKiaiColor(m_accentColor, +30.0f, 0.20f, prismR, prismG, prismB);

    // Warm champagne-gold highlight blended slightly with the track accent so it harmonizes with any cover
    const float goldR = 1.0f * 0.76f + priR * 0.24f;
    const float goldG = 0.87f * 0.76f + priG * 0.24f;
    const float goldB = 0.56f * 0.76f + priB * 0.24f;

    // -------------------------------------------------------------------------
    // Layer 1: Signature osu!lazer Left & Right Rhythmic Screen-Edge Kiai Curtains
    // -------------------------------------------------------------------------
    if (env > 0.002f) {
        const float leftBounce = m_beatParity ? 1.0f : (0.76f + 0.24f * downbeat);
        const float rightBounce = m_beatParity ? (0.76f + 0.24f * downbeat) : 1.0f;
        const float baseDepth = w * (m_stageMode ? 0.19f : 0.14f) * (1.0f + 0.34f * beat + 0.26f * ign);

        // Vertical profile: gentle at top bar (0.20), lush along mid/lower flanks (0.88..1.0), warm at floor
        constexpr std::array<float, kCurtainRows + 1> yFracs{0.0f, 0.22f, 0.54f, 0.84f, 1.0f};
        constexpr std::array<float, kCurtainRows + 1> yWeights{0.22f, 0.58f, 0.90f, 1.00f, 0.85f};
        constexpr std::array<float, kCurtainCols + 1> xFracs{0.0f, 0.16f, 0.40f, 0.70f, 1.0f};
        constexpr std::array<float, kCurtainCols + 1> xWeights{1.0f, 0.54f, 0.22f, 0.06f, 0.0f};

        for (int side = 0; side < 2; ++side) {
            const bool isRight = (side == 1);
            const float bounce = isRight ? rightBounce : leftBounce;
            const float depth = baseDepth * (0.92f + 0.12f * bounce);
            const float peakI = env * (0.14f + 0.20f * beat * bounce + 0.10f * downbeat + 0.18f * ign);

            // Slight left/right harmonic hue contrast (primary accent vs +30 deg prism + warm gold beat lift)
            const float edgeR = (isRight ? prismR : priR) * (1.0f - 0.28f * beat) + goldR * (0.28f * beat);
            const float edgeG = (isRight ? prismG : priG) * (1.0f - 0.28f * beat) + goldG * (0.28f * beat);
            const float edgeB = (isRight ? prismB : priB) * (1.0f - 0.28f * beat) + goldB * (0.28f * beat);

            for (int r = 0; r < kCurtainRows; ++r) {
                const float y0 = h * yFracs[static_cast<std::size_t>(r)];
                const float y1 = h * yFracs[static_cast<std::size_t>(r + 1)];
                const float wy0 = yWeights[static_cast<std::size_t>(r)];
                const float wy1 = yWeights[static_cast<std::size_t>(r + 1)];

                for (int c = 0; c < kCurtainCols; ++c) {
                    const float d0 = depth * xFracs[static_cast<std::size_t>(c)];
                    const float d1 = depth * xFracs[static_cast<std::size_t>(c + 1)];
                    const float x0 = isRight ? (w - d0) : d0;
                    const float x1 = isRight ? (w - d1) : d1;
                    const float wx0 = xWeights[static_cast<std::size_t>(c)];
                    const float wx1 = xWeights[static_cast<std::size_t>(c + 1)];

                    const float i00 = peakI * wy0 * wx0;
                    const float i10 = peakI * wy0 * wx1;
                    const float i01 = peakI * wy1 * wx0;
                    const float i11 = peakI * wy1 * wx1;

                    emitQuad(verts, vIdx, x0, y0, edgeR, edgeG, edgeB, i00, x1, y0, edgeR, edgeG, edgeB, i10,
                             x0, y1, edgeR, edgeG, edgeB, i01, x1, y1, edgeR, edgeG, edgeB, i11);
                }
            }
        }

        // Subtle bottom-horizon stage footlight strip connecting left & right fountain corners
        const float footH = h * (0.11f + 0.045f * beat + 0.04f * ign);
        const float footI = env * (0.065f + 0.095f * beat + 0.11f * ign);
        const float yTop = h - footH;
        const float xMid = w * 0.5f;
        emitQuad(verts, vIdx, 0.0f, yTop, priR, priG, priB, 0.0f, xMid, yTop, goldR, goldG, goldB, 0.0f, 0.0f,
                 h, priR, priG, priB, footI, xMid, h, goldR, goldG, goldB, footI * 0.55f);
        emitQuad(verts, vIdx, xMid, yTop, goldR, goldG, goldB, 0.0f, w, yTop, prismR, prismG, prismB, 0.0f,
                 xMid, h, goldR, goldG, goldB, footI * 0.55f, w, h, prismR, prismG, prismB, footI);
        // Subtle top-center ambient stage shimmer on Kiai ignition only
        if (ign > 0.01f) {
            const float topH = h * 0.14f;
            const float topI = ign * 0.14f * modeGain;
            emitQuad(verts, vIdx, 0.0f, 0.0f, goldR, goldG, goldB, topI, w, 0.0f, goldR, goldG, goldB, topI,
                     0.0f, topH, priR, priG, priB, 0.0f, w, topH, prismR, prismG, prismB, 0.0f);
        }
    }

    // -------------------------------------------------------------------------
    // Layer 2: Volumetric Sweeping Concert Spotlight Beams (feathered additive cones)
    // -------------------------------------------------------------------------
    if (env > 0.002f) {
        const float diag = std::hypot(w, h);
        constexpr std::array<float, kBeamCountPerSide> baseDegs{32.0f, 52.0f, 70.0f};
        constexpr std::array<float, kBeamCountPerSide> sweepAmps{11.0f, 14.0f, 9.0f};
        constexpr std::array<float, kBeamCountPerSide> sweepSpeeds{0.58f, 0.43f, 0.72f};
        constexpr std::array<float, kBeamCountPerSide> spreadDegs{6.8f, 8.6f, 5.8f};

        for (int side = 0; side < 2; ++side) {
            const bool isRight = (side == 1);
            const float ox = isRight ? (w * 1.03f) : (-w * 0.03f);
            const float oy = h * 1.04f;
            const float sidePulse = ((side == 0) == m_beatParity) ? 1.0f : (0.68f + 0.32f * downbeat);

            for (int b = 0; b < kBeamCountPerSide; ++b) {
                const auto ub = static_cast<std::size_t>(b);
                const float phase = static_cast<float>(b * 2.1 + side * 1.45);
                const float angleDeg =
                    baseDegs[ub] + std::sin(m_timeSec * sweepSpeeds[ub] + phase) * sweepAmps[ub];
                const float rad = angleDeg * (static_cast<float>(std::numbers::pi) / 180.0f);
                const float halfSpread = spreadDegs[ub] * (static_cast<float>(std::numbers::pi) / 180.0f);

                const float dirX = (isRight ? -1.0f : 1.0f) * std::cos(rad);
                const float dirY = -std::sin(rad);
                const float len = diag * (0.72f + 0.16f * beat + 0.14f * ign) * (b == 1 ? 1.08f : 0.90f);

                const float cAngle = std::atan2(dirY, dirX);
                const float lAngle = cAngle - halfSpread;
                const float rAngle = cAngle + halfSpread;

                const float tipCX = ox + std::cos(cAngle) * len;
                const float tipCY = oy + std::sin(cAngle) * len;
                const float tipLX = ox + std::cos(lAngle) * len;
                const float tipLY = oy + std::sin(lAngle) * len;
                const float tipRX = ox + std::cos(rAngle) * len;
                const float tipRY = oy + std::sin(rAngle) * len;

                // Soft beam spine color: alternate accent, warm gold, and prism harmonic
                float br = priR, bg = priG, bb = priB;
                if (b == 1) {
                    br = goldR;
                    bg = goldG;
                    bb = goldB;
                } else if (isRight || b == 2) {
                    br = prismR;
                    bg = prismG;
                    bb = prismB;
                }

                const float beamI = env * (0.048f + 0.068f * beat * sidePulse + 0.055f * ign) *
                                    (b == 1 ? 1.15f : 0.92f);

                // Mid-beam spine point (at 28% length) makes the volumetric core feather softly near origin too
                const float midCX = ox + std::cos(cAngle) * (len * 0.24f);
                const float midCY = oy + std::sin(cAngle) * (len * 0.24f);

                // 4 feathered triangles: origin -> mid-spine -> left/right feathered wings -> 0-alpha far tip
                setAdditive(verts[vIdx++], ox, oy, br, bg, bb, beamI * 1.10f);
                setAdditive(verts[vIdx++], tipLX, tipLY, br, bg, bb, 0.0f);
                setAdditive(verts[vIdx++], midCX, midCY, br, bg, bb, beamI * 0.72f);

                setAdditive(verts[vIdx++], midCX, midCY, br, bg, bb, beamI * 0.72f);
                setAdditive(verts[vIdx++], tipLX, tipLY, br, bg, bb, 0.0f);
                setAdditive(verts[vIdx++], tipCX, tipCY, br, bg, bb, 0.0f);

                setAdditive(verts[vIdx++], ox, oy, br, bg, bb, beamI * 1.10f);
                setAdditive(verts[vIdx++], midCX, midCY, br, bg, bb, beamI * 0.72f);
                setAdditive(verts[vIdx++], tipRX, tipRY, br, bg, bb, 0.0f);

                setAdditive(verts[vIdx++], midCX, midCY, br, bg, bb, beamI * 0.72f);
                setAdditive(verts[vIdx++], tipCX, tipCY, br, bg, bb, 0.0f);
                setAdditive(verts[vIdx++], tipRX, tipRY, br, bg, bb, 0.0f);
            }
        }
    }

    // -------------------------------------------------------------------------
    // Layer 3: Corner Fountain Horizon Starburst Flares
    // -------------------------------------------------------------------------
    if (env > 0.002f) {
        const float flareR = std::min(w, h) * (0.20f + 0.14f * beat + 0.16f * ign);
        const float flareI = env * (0.12f + 0.22f * beat + 0.16f * downbeat + 0.26f * ign);
        constexpr float kHalfPi = static_cast<float>(0.5 * std::numbers::pi);
        const float stepA = kHalfPi / static_cast<float>(kFlareSegments);

        for (int side = 0; side < 2; ++side) {
            const bool isRight = (side == 1);
            const float cx = isRight ? w : 0.0f;
            const float cy = h;
            const float startA = isRight ? static_cast<float>(std::numbers::pi) : -kHalfPi;
            const float fr = isRight ? prismR : priR;
            const float fg = isRight ? prismG : priG;
            const float fb = isRight ? prismB : priB;

            for (int s = 0; s < kFlareSegments; ++s) {
                const float a0 = startA + static_cast<float>(s) * stepA;
                const float a1 = startA + static_cast<float>(s + 1) * stepA;
                const float rMid = flareR * 0.42f;

                const float m0x = cx + std::cos(a0) * rMid;
                const float m0y = cy + std::sin(a0) * rMid;
                const float m1x = cx + std::cos(a1) * rMid;
                const float m1y = cy + std::sin(a1) * rMid;
                const float o0x = cx + std::cos(a0) * flareR;
                const float o0y = cy + std::sin(a0) * flareR;
                const float o1x = cx + std::cos(a1) * flareR;
                const float o1y = cy + std::sin(a1) * flareR;

                setAdditive(verts[vIdx++], cx, cy, 1.0f, 0.96f, 0.88f, flareI);
                setAdditive(verts[vIdx++], m0x, m0y, goldR, goldG, goldB, flareI * 0.36f);
                setAdditive(verts[vIdx++], m1x, m1y, goldR, goldG, goldB, flareI * 0.36f);

                setAdditive(verts[vIdx++], m0x, m0y, goldR, goldG, goldB, flareI * 0.36f);
                setAdditive(verts[vIdx++], o0x, o0y, fr, fg, fb, 0.0f);
                setAdditive(verts[vIdx++], o1x, o1y, fr, fg, fb, 0.0f);

                setAdditive(verts[vIdx++], m0x, m0y, goldR, goldG, goldB, flareI * 0.36f);
                setAdditive(verts[vIdx++], o1x, o1y, fr, fg, fb, 0.0f);
                setAdditive(verts[vIdx++], m1x, m1y, goldR, goldG, goldB, flareI * 0.36f);
            }
        }
    }

    // -------------------------------------------------------------------------
    // Layer 4: Iconic osu!lazer Kiai Starlight & Diamond Spark Fountains
    // -------------------------------------------------------------------------
    if (m_activeSparkCount > 0) {
        const float pxScale = std::clamp(std::min(w, h) / 900.0f, 0.55f, 1.65f);
        for (const Spark& s : m_sparks) {
            if (!s.alive) {
                continue;
            }
            const float u = std::clamp(s.age / std::max(0.05f, s.life), 0.0f, 1.0f);
            // Fast radiant pop-in -> crisp plateau -> graceful sparkle fade-out
            const float fadeIn = std::min(1.0f, u * 7.5f);
            const float fadeOut = std::pow(1.0f - u, 1.35f);
            const float twinkle = 0.68f + 0.32f * std::sin(s.age * s.twinkleFreq + s.twinklePhase);
            const float intensity =
                std::clamp(s.alpha * fadeIn * fadeOut * twinkle * modeGain * (0.92f + 0.25f * beat), 0.0f,
                           0.96f);
            if (intensity < 0.008f) {
                continue;
            }

            // Pick harmonious tint per spark (primary accent / warm Kiai champagne-gold / prism harmonic)
            float sr = priR, sg = priG, sb = priB;
            if (s.tintMix < 0.38f) {
                sr = goldR;
                sg = goldG;
                sb = goldB;
            } else if (s.tintMix > 0.70f) {
                sr = prismR;
                sg = prismG;
                sb = prismB;
            }

            const float px = s.x * w;
            const float py = s.y * h;
            const float radius = s.size * pxScale * (0.72f + 0.40f * std::sin(u * static_cast<float>(std::numbers::pi)));

            if (s.isStar) {
                emitFourPointStar(verts, vIdx, px, py, radius, s.angle, sr, sg, sb, intensity);
            } else {
                const float vpx = s.vx * w;
                const float vpy = s.vy * h;
                const float speedPx = std::hypot(vpx, vpy);
                const float dirX = speedPx > 1.0f ? (vpx / speedPx) : std::cos(s.angle);
                const float dirY = speedPx > 1.0f ? (vpy / speedPx) : std::sin(s.angle);
                const float headLen = radius * 0.65f;
                const float tailLen = std::clamp(radius * 1.45f + speedPx * 0.032f, radius, radius * 4.2f);
                const float halfW = std::max(1.2f, radius * 0.26f);
                emitKineticSpark(verts, vIdx, px, py, dirX, dirY, headLen, tailLen, halfW, sr, sg, sb,
                                 intensity);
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
