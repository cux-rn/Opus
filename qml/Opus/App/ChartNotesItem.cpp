// SPDX-License-Identifier: GPL-3.0-or-later
#include "ChartNotesItem.h"

#include "opus/audio/PlaybackClock.h"

#include <QtCore/QMetaObject>
#include <QtCore/QPointer>
#include <QtCore/QThreadPool>
#include <QtQuick/QSGGeometry>
#include <QtQuick/QSGGeometryNode>
#include <QtQuick/QSGVertexColorMaterial>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <vector>

namespace opus::ui {

namespace {

constexpr float kJudgeLineFrac = 0.84f;
constexpr int kMaxRenderNotes = 240;
constexpr int kMaxRenderBarlines = 24;

inline void setPremul(QSGGeometry::ColoredPoint2D& v, float x, float y, float r, float g, float b, float a) {
    const float alpha = std::clamp(a, 0.0f, 1.0f);
    v.set(x, y, static_cast<std::uint8_t>(std::lround(std::clamp(r * alpha, 0.0f, 1.0f) * 255.0f)),
          static_cast<std::uint8_t>(std::lround(std::clamp(g * alpha, 0.0f, 1.0f) * 255.0f)),
          static_cast<std::uint8_t>(std::lround(std::clamp(b * alpha, 0.0f, 1.0f) * 255.0f)),
          static_cast<std::uint8_t>(std::lround(alpha * 255.0f)));
}

inline void setAdditive(QSGGeometry::ColoredPoint2D& v, float x, float y, float r, float g, float b,
                        float intensity) {
    const float k = std::clamp(intensity, 0.0f, 1.0f);
    v.set(x, y, static_cast<std::uint8_t>(std::lround(std::clamp(r * k, 0.0f, 1.0f) * 255.0f)),
          static_cast<std::uint8_t>(std::lround(std::clamp(g * k, 0.0f, 1.0f) * 255.0f)),
          static_cast<std::uint8_t>(std::lround(std::clamp(b * k, 0.0f, 1.0f) * 255.0f)), 0u);
}

inline void pushQuadPremul(std::vector<QSGGeometry::ColoredPoint2D>& verts, float x0, float y0, float x1,
                           float y1, float r, float g, float b, float aTop, float aBot) {
    QSGGeometry::ColoredPoint2D v[6];
    setPremul(v[0], x0, y0, r, g, b, aTop);
    setPremul(v[1], x1, y0, r, g, b, aTop);
    setPremul(v[2], x0, y1, r, g, b, aBot);
    setPremul(v[3], x1, y0, r, g, b, aTop);
    setPremul(v[4], x1, y1, r, g, b, aBot);
    setPremul(v[5], x0, y1, r, g, b, aBot);
    verts.insert(verts.end(), std::begin(v), std::end(v));
}

inline void pushQuadAdditive(std::vector<QSGGeometry::ColoredPoint2D>& verts, float x0, float y0, float x1,
                             float y1, float r, float g, float b, float iTop, float iBot) {
    QSGGeometry::ColoredPoint2D v[6];
    setAdditive(v[0], x0, y0, r, g, b, iTop);
    setAdditive(v[1], x1, y0, r, g, b, iTop);
    setAdditive(v[2], x0, y1, r, g, b, iBot);
    setAdditive(v[3], x1, y0, r, g, b, iTop);
    setAdditive(v[4], x1, y1, r, g, b, iBot);
    setAdditive(v[5], x0, y1, r, g, b, iBot);
    verts.insert(verts.end(), std::begin(v), std::end(v));
}

inline float smoothstep(float edge0, float edge1, float x) {
    const float t = std::clamp((x - edge0) / std::max(1e-5f, edge1 - edge0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

void harmonicAccent(const QColor& base, float hueShiftDeg, float liftWhite, float& outR, float& outG,
                    float& outB) {
    float h = 0.0f;
    float s = 0.0f;
    float l = 0.0f;
    base.getHslF(&h, &s, &l);
    if (h < 0.0f) {
        h = 0.92f;
        s = 0.72f;
        l = 0.62f;
    }
    h = std::fmod(h + hueShiftDeg / 360.0f + 1.0f, 1.0f);
    s = std::clamp(std::max(s, 0.56f), 0.25f, 0.96f);
    l = std::clamp(l, 0.54f, 0.72f);
    const QColor c = QColor::fromHslF(h, s, l).toRgb();
    outR = static_cast<float>(c.redF()) * (1.0f - liftWhite) + liftWhite;
    outG = static_cast<float>(c.greenF()) * (1.0f - liftWhite) + liftWhite;
    outB = static_cast<float>(c.blueF()) * (1.0f - liftWhite) + liftWhite;
}

/// Computes elegant osu!mania / Arcaea-inspired harmonic lane color from the album cover accent.
void laneColor(int col, int laneCount, bool isTaiko, std::uint8_t noteKind, const QColor& accent, float& r,
               float& g, float& b) {
    if (isTaiko) {
        if (noteKind == 1) {
            r = 0.34f;
            g = 0.84f;
            b = 1.0f; // Crisp cyan Kat
        } else if (noteKind == 2) {
            r = 1.0f;
            g = 0.84f;
            b = 0.34f; // Warm golden drumroll/spinner
        } else {
            r = 1.0f;
            g = 0.42f;
            b = 0.55f; // Warm coral Don
        }
        return;
    }

    if (noteKind == 2) {
        harmonicAccent(accent, 42.0f, 0.25f, r, g, b);
        return;
    }

    // Odd-lane center key (e.g. 5K lane 2, 7K lane 3, 9K lane 4): radiant complementary prism highlight.
    if ((laneCount % 2) == 1 && col == laneCount / 2) {
        harmonicAccent(accent, 44.0f, 0.14f, r, g, b);
        return;
    }

    // Symmetric mirrored outer/inner coloring: outer keys frosted pearl-tint, inner keys vivid cover accent.
    const int sym = std::min(col, laneCount - 1 - col);
    if ((sym % 2) == 0) {
        // Frosted pearl-white with a subtle hint of the album cover hue.
        harmonicAccent(accent, -10.0f, 0.74f, r, g, b);
    } else {
        // Vivid harmonic album accent.
        harmonicAccent(accent, 0.0f, 0.10f, r, g, b);
    }
}

/// Smooth vertical mist mask: softly fades notes in at the top edge and dissolves cleanly below the judge
/// bar.
inline float verticalMist(float yFrac) {
    const float topFade = smoothstep(0.0f, 0.19f, yFrac);
    const float bottomFade = 1.0f - smoothstep(kJudgeLineFrac + 0.015f, 0.985f, yFrac);
    return topFade * bottomFade;
}

} // namespace

ChartNotesItem::ChartNotesItem(QQuickItem* parent)
    : QQuickItem(parent) {
    setFlag(ItemHasContents, true);
}

void ChartNotesItem::setAudioPath(const QString& path) {
    if (m_audioPath == path) {
        return;
    }
    m_audioPath = path;
    emit audioPathChanged();
    reloadChartAsync();
}

void ChartNotesItem::setCompanionAudioPath(const QString& path) {
    if (m_companionAudioPath == path) {
        return;
    }
    m_companionAudioPath = path;
    emit audioPathChanged();
    reloadChartAsync();
}

void ChartNotesItem::setCompanionOffsetMs(double offsetMs) {
    if (std::abs(m_companionOffsetMs - offsetMs) < 0.05) {
        return;
    }
    m_companionOffsetMs = offsetMs;
    emit audioPathChanged();
    update();
}

void ChartNotesItem::setTrackPositionMs(double ms) {
    const bool changed = std::abs(m_trackPositionMs - ms) >= 0.05;
    if (changed) {
        m_trackPositionMs = ms;
        emit positionChanged();
    }
    // Always schedule a repaint while playing so the render-thread QPC PLL keeps gliding smoothly
    // even if a WASAPI jitter frame temporarily holds `ms` constant.
    if (m_active && hasNotes() && (changed || m_playing)) {
        update();
    }
}

void ChartNotesItem::setPlaybackRate(double rate) {
    const double clamped = std::clamp(rate, 0.25, 3.0);
    if (std::abs(m_playbackRate - clamped) < 0.001) {
        return;
    }
    m_playbackRate = clamped;
    emit visualChanged();
    update();
}

void ChartNotesItem::setScrollSpeed(double speed) {
    const double clamped = std::clamp(speed, 10.0, 40.0);
    if (std::abs(m_scrollSpeed - clamped) < 0.01) {
        return;
    }
    m_scrollSpeed = clamped;
    emit visualChanged();
    update();
}

void ChartNotesItem::setVisualOpacity(double opacity) {
    const double clamped = std::clamp(opacity, 0.20, 0.95);
    if (std::abs(m_visualOpacity - clamped) < 0.005) {
        return;
    }
    m_visualOpacity = clamped;
    emit visualChanged();
    update();
}

void ChartNotesItem::setAccentColor(const QColor& color) {
    if (m_accentColor == color) {
        return;
    }
    m_accentColor = color;
    emit visualChanged();
    update();
}

void ChartNotesItem::setPlaying(bool playing) {
    if (m_playing == playing) {
        return;
    }
    m_playing = playing;
    emit visualChanged();
    update();
}

void ChartNotesItem::setKiai(bool kiai) {
    if (m_kiai == kiai) {
        return;
    }
    m_kiai = kiai;
    emit visualChanged();
    update();
}

void ChartNotesItem::setActive(bool active) {
    if (m_active == active) {
        return;
    }
    m_active = active;
    emit visualChanged();
    if (m_active) {
        update();
    }
}

const sources::ChartNotesTimeline& ChartNotesItem::activeTimeline() const {
    static const sources::ChartNotesTimeline kEmpty{};
    if (m_charts.empty()) {
        return kEmpty;
    }
    const int idx = std::clamp(m_selectedChartIndex, 0, static_cast<int>(m_charts.size()) - 1);
    return m_charts[static_cast<std::size_t>(idx)];
}

void ChartNotesItem::setSelectedChartIndex(int index) {
    if (m_charts.empty()) {
        return;
    }
    const int clamped = std::clamp(index, 0, static_cast<int>(m_charts.size()) - 1);
    if (clamped == m_selectedChartIndex) {
        return;
    }
    m_selectedChartIndex = clamped;
    emit chartChanged();
    update();
}

void ChartNotesItem::cycleChart(int delta) {
    const int count = static_cast<int>(m_charts.size());
    if (count <= 1) {
        return;
    }
    const int next = ((m_selectedChartIndex + delta) % count + count) % count;
    setSelectedChartIndex(next);
}

QVariantList ChartNotesItem::availableCharts() const {
    QVariantList out;
    out.reserve(static_cast<qsizetype>(m_charts.size()));
    for (std::size_t i = 0; i < m_charts.size(); ++i) {
        const auto& tl = m_charts[i];
        const QString mode = QString::fromStdString(tl.modeLabel);
        const QString diff = QString::fromStdString(tl.difficultyName);
        const QString label = !diff.isEmpty() ? (mode + QStringLiteral(" · ") + diff) : mode;
        out.append(QVariantMap{
            {QStringLiteral("index"), static_cast<int>(i)},
            {QStringLiteral("modeLabel"), mode},
            {QStringLiteral("difficultyName"), diff},
            {QStringLiteral("laneCount"), tl.laneCount},
            {QStringLiteral("noteCount"), static_cast<int>(tl.notes.size())},
            {QStringLiteral("label"), label},
        });
    }
    return out;
}

void ChartNotesItem::reloadChartAsync() {
    const std::uint64_t gen = ++m_loadGeneration;
    if (!m_charts.empty()) {
        m_charts.clear();
        m_selectedChartIndex = 0;
        emit chartChanged();
        update();
    }

    const QString primary = m_audioPath.trimmed();
    const QString companion = m_companionAudioPath.trimmed();
    if (primary.isEmpty() && companion.isEmpty()) {
        return;
    }

    const std::filesystem::path primaryPath(primary.toStdWString());
    const std::filesystem::path companionPath(companion.toStdWString());
    const QPointer<ChartNotesItem> self(this);

    QThreadPool::globalInstance()->start([self, gen, primaryPath, companionPath] {
        std::vector<sources::ChartNotesTimeline> charts;
        if (!primaryPath.empty()) {
            charts = sources::findAllChartNotesForAudio(primaryPath);
        }
        if (charts.empty() && !companionPath.empty()) {
            charts = sources::findAllChartNotesForAudio(companionPath);
        }
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self.data(),
            [self, gen, charts = std::move(charts)]() mutable {
                if (!self || gen != self->m_loadGeneration) {
                    return;
                }
                self->m_charts = std::move(charts);
                self->m_selectedChartIndex = 0;
                emit self->chartChanged();
                self->update();
            },
            Qt::QueuedConnection);
    });
}

void ChartNotesItem::loadDemoNotes(int lanes) {
    ++m_loadGeneration;
    sources::ChartNotesTimeline demo;
    demo.laneCount = std::clamp(lanes, 4, 7);
    demo.modeLabel = std::to_string(demo.laneCount) + "K";
    demo.difficultyName = "Preview";
    for (int i = 0; i < 64; ++i) {
        const double t = 400.0 + static_cast<double>(i) * 140.0;
        const int col = (i * 3 + (i / 4)) % demo.laneCount;
        sources::ChartNote n;
        n.timeMs = t;
        n.column = static_cast<std::uint8_t>(col);
        n.endTimeMs = (i % 5 == 0) ? (t + 360.0) : t;
        demo.notes.push_back(n);
        if (i % 4 == 0) {
            sources::ChartNote chord;
            chord.timeMs = t;
            chord.endTimeMs = t;
            chord.column = static_cast<std::uint8_t>((col + 2) % demo.laneCount);
            demo.notes.push_back(chord);
        }
    }
    for (int m = 0; m < 16; ++m) {
        demo.barlineTimesMs.push_back(400.0 + static_cast<double>(m) * 560.0);
    }
    m_charts.clear();
    m_charts.push_back(std::move(demo));
    m_selectedChartIndex = 0;
    emit chartChanged();
    update();
}

QSGNode* ChartNotesItem::updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData* /*data*/) {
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

    const sources::ChartNotesTimeline& tl = activeTimeline();
    const float w = static_cast<float>(width());
    const float h = static_cast<float>(height());
    if (!m_active || tl.empty() || w < 32.0f || h < 80.0f) {
        m_pllInitialized = false;
        QSGGeometry* geom = node->geometry();
        if (geom->vertexCount() != 0) {
            geom->allocate(0);
            node->markDirty(QSGNode::DirtyGeometry);
        }
        return node;
    }

    const int lanes = std::clamp(tl.laneCount, 1, 9);
    const float masterAlpha = static_cast<float>(std::clamp(m_visualOpacity, 0.20, 0.95));
    const float judgeY = h * kJudgeLineFrac;
    const float laneW = w / static_cast<float>(lanes);

    // Intuitive osu!mania scroll speed: speed 10 -> ~1372 ms approach, 22 -> ~624 ms, 40 -> ~343 ms.
    // Multiply by playbackRate so real-time visual scroll velocity stays steady at 0.8x / 1.2x rates!
    const double rate = std::clamp(m_playbackRate, 0.25, 3.0);
    const double approachMs = (13720.0 / std::clamp(m_scrollSpeed, 10.0, 40.0)) * rate;
    const double pxPerMs = static_cast<double>(judgeY) / std::max(120.0, approachMs);

    // Render-thread QPC Phase-Locked Loop (PLL) clock: advances at silky constant velocity between
    // VSync frames and gently absorbs +/-2-15 ms WASAPI buffer jitter without freezes or jumps, while
    // snapping immediately on seeks, pauses, or track switches (> 60 ms).
    const double rawNowMs = m_trackPositionMs - m_companionOffsetMs;
    const double hostNowSec = audio::PlaybackClock::monotonicHostSeconds();
    if (!m_playing || !m_pllInitialized) {
        m_pllClockMs = rawNowMs;
        m_lastHostSec = hostNowSec;
        m_pllInitialized = true;
    } else {
        const double dtSec = std::clamp(hostNowSec - m_lastHostSec, 0.0, 0.050);
        m_lastHostSec = hostNowSec;
        m_pllClockMs += dtSec * 1000.0 * rate;
        const double errMs = rawNowMs - m_pllClockMs;
        if (std::abs(errMs) > 60.0) {
            m_pllClockMs = rawNowMs;
        } else {
            m_pllClockMs += errMs * std::min(1.0, dtSec * 6.0);
        }
    }
    const double nowMs = m_pllClockMs;
    const double pastGraceMs = (static_cast<double>(h - judgeY) / pxPerMs) + 40.0;

    float accR = 0.96f;
    float accG = 0.36f;
    float accB = 0.60f;
    harmonicAccent(m_accentColor, 0.0f, 0.08f, accR, accG, accB);

    // Precompute lane & special note colors once per frame (zero per-note QColor conversions).
    struct Rgb {
        float r = 1.0f;
        float g = 1.0f;
        float b = 1.0f;
    };
    std::array<std::array<Rgb, 3>, 9> palette{};
    for (int c = 0; c < lanes; ++c) {
        for (int k = 0; k < 3; ++k) {
            laneColor(c, lanes, tl.isTaiko, static_cast<std::uint8_t>(k), m_accentColor,
                      palette[static_cast<std::size_t>(c)][static_cast<std::size_t>(k)].r,
                      palette[static_cast<std::size_t>(c)][static_cast<std::size_t>(k)].g,
                      palette[static_cast<std::size_t>(c)][static_cast<std::size_t>(k)].b);
        }
    }

    auto& verts = m_verts;
    verts.clear();
    if (verts.capacity() < 3072) {
        verts.reserve(3072);
    }

    // -------------------------------------------------------------------------
    // Layer 1: Sleek Frosted Translucent Glass Playfield + Top/Bottom Vignette
    // -------------------------------------------------------------------------
    {
        const float bgA = 0.34f * masterAlpha;
        const float yTopFade = h * 0.14f;
        const float yBotFade = h * 0.96f;
        // Soft top-to-body-to-bottom vertical glass strip (zero hard box edges!)
        pushQuadPremul(verts, 0.0f, 0.0f, w, yTopFade, 0.04f, 0.05f, 0.10f, 0.0f, bgA);
        pushQuadPremul(verts, 0.0f, yTopFade, w, judgeY + 14.0f, 0.04f, 0.05f, 0.10f, bgA, bgA * 1.15f);
        pushQuadPremul(verts, 0.0f, judgeY + 14.0f, w, yBotFade, 0.04f, 0.05f, 0.10f, bgA * 1.15f, 0.0f);

        // Delicate left & right glowing border rails
        const float railA = (m_kiai ? 0.38f : 0.24f) * masterAlpha;
        pushQuadAdditive(verts, 0.0f, yTopFade * 0.5f, 1.5f, judgeY + 10.0f, accR, accG, accB, 0.0f, railA);
        pushQuadAdditive(verts, 0.0f, judgeY + 10.0f, 1.5f, yBotFade, accR, accG, accB, railA, 0.0f);
        pushQuadAdditive(verts, w - 1.5f, yTopFade * 0.5f, w, judgeY + 10.0f, accR, accG, accB, 0.0f, railA);
        pushQuadAdditive(verts, w - 1.5f, judgeY + 10.0f, w, yBotFade, accR, accG, accB, railA, 0.0f);

        // Subtle interior lane divider hairlines
        const float divA = 0.11f * masterAlpha;
        for (int c = 1; c < lanes; ++c) {
            const float lx = static_cast<float>(c) * laneW;
            pushQuadPremul(verts, lx - 0.5f, yTopFade * 0.6f, lx + 0.5f, judgeY + 6.0f, 1.0f, 1.0f, 1.0f,
                           0.0f, divA);
            pushQuadPremul(verts, lx - 0.5f, judgeY + 6.0f, lx + 0.5f, yBotFade, 1.0f, 1.0f, 1.0f, divA,
                           0.0f);
        }
    }

    // -------------------------------------------------------------------------
    // Layer 2: Scrolling Measure Barlines (delicate rhythmic tempo grid)
    // -------------------------------------------------------------------------
    if (!tl.barlineTimesMs.empty()) {
        const auto itStart =
            std::lower_bound(tl.barlineTimesMs.begin(), tl.barlineTimesMs.end(), nowMs - pastGraceMs);
        int drawnBars = 0;
        for (auto it = itStart; it != tl.barlineTimesMs.end() && drawnBars < kMaxRenderBarlines; ++it) {
            const double dt = *it - nowMs;
            if (dt > approachMs + 40.0) {
                break;
            }
            const float y = judgeY - static_cast<float>(dt * pxPerMs);
            const float mist = verticalMist(y / h);
            if (mist <= 0.01f) {
                continue;
            }
            const float a = 0.14f * mist * masterAlpha;
            pushQuadPremul(verts, 2.0f, y - 0.6f, w - 2.0f, y + 0.6f, 1.0f, 1.0f, 1.0f, a, a);
            ++drawnBars;
        }
    }

    // Compute per-column live hit-flash intensity from notes currently hitting or holding at the judgement
    // line.
    std::array<float, 9> colFlash{};
    std::array<bool, 9> colHolding{};

    // Find visible note window via binary search (start slightly earlier for Long Notes whose tails extend
    // past nowMs).
    const double searchStartMs = nowMs - 60000.0;
    const auto itFirst = std::lower_bound(tl.notes.begin(), tl.notes.end(), searchStartMs,
                                          [](const sources::ChartNote& n, double t) { return n.timeMs < t; });

    // Collect visible notes once so we draw LN ribbons beneath crisp note heads.
    auto& visibleNotes = m_visibleNotes;
    visibleNotes.clear();
    if (visibleNotes.capacity() < 128) {
        visibleNotes.reserve(128);
    }
    for (auto it = itFirst; it != tl.notes.end(); ++it) {
        const sources::ChartNote& n = *it;
        if (n.timeMs > nowMs + approachMs + 40.0) {
            break;
        }
        const double tailMs = std::max(n.timeMs, n.endTimeMs);
        if (tailMs < nowMs - pastGraceMs) {
            continue;
        }
        const int col = std::clamp<int>(n.column, 0, lanes - 1);
        if (m_playing) {
            if (n.endTimeMs > n.timeMs + 10.0 && nowMs >= n.timeMs - 12.0 && nowMs <= n.endTimeMs + 35.0) {
                colHolding[static_cast<std::size_t>(col)] = true;
                colFlash[static_cast<std::size_t>(col)] = 1.0f;
            } else {
                const double sinceHit = nowMs - n.timeMs;
                if (sinceHit >= -12.0 && sinceHit <= 160.0) {
                    const float f = sinceHit < 0.0 ? 1.0f : static_cast<float>(std::exp(-sinceHit / 58.0));
                    colFlash[static_cast<std::size_t>(col)] =
                        std::max(colFlash[static_cast<std::size_t>(col)], f);
                }
            }
        }
        if (static_cast<int>(visibleNotes.size()) < kMaxRenderNotes) {
            visibleNotes.push_back(&n);
        }
    }

    // -------------------------------------------------------------------------
    // Layer 3: Live Column Hit-Glow Flares (neon beam rising softly on each hit/hold!)
    // -------------------------------------------------------------------------
    for (int c = 0; c < lanes; ++c) {
        const float flash = colFlash[static_cast<std::size_t>(c)];
        if (flash <= 0.02f) {
            continue;
        }
        const Rgb& cRgb = palette[static_cast<std::size_t>(c)]
                                 [static_cast<std::size_t>((tl.isTaiko && (c == 0 || c == 3)) ? 1 : 0)];
        const float cr = cRgb.r;
        const float cg = cRgb.g;
        const float cb = cRgb.b;
        const float x0 = static_cast<float>(c) * laneW + 1.5f;
        const float x1 = static_cast<float>(c + 1) * laneW - 1.5f;
        const float beamH = h * (colHolding[static_cast<std::size_t>(c)] ? 0.30f : 0.24f);
        const float peakI = (0.34f + (m_kiai ? 0.10f : 0.0f)) * flash * masterAlpha;
        pushQuadAdditive(verts, x0, judgeY - beamH, x1, judgeY, cr, cg, cb, 0.0f, peakI);
        pushQuadAdditive(verts, x0, judgeY, x1, std::min(h, judgeY + 22.0f), cr, cg, cb, peakI * 0.72f, 0.0f);
    }

    // -------------------------------------------------------------------------
    // Layer 4: Long Note / Slider Translucent Luminous Ribbons
    // -------------------------------------------------------------------------
    const float notePad = std::clamp(laneW * 0.11f, 2.5f, 6.0f);
    const float noteH = std::clamp(laneW * 0.27f, 8.0f, 13.5f);

    for (const sources::ChartNote* np : visibleNotes) {
        const sources::ChartNote& n = *np;
        if (n.endTimeMs <= n.timeMs + 15.0) {
            continue;
        }
        const int col = std::clamp<int>(n.column, 0, lanes - 1);
        const std::size_t kindIdx = static_cast<std::size_t>(std::clamp<int>(n.kind, 0, 2));
        const Rgb& cRgb = palette[static_cast<std::size_t>(col)][kindIdx];
        const float cr = cRgb.r;
        const float cg = cRgb.g;
        const float cb = cRgb.b;

        const float yHeadRaw = judgeY - static_cast<float>((n.timeMs - nowMs) * pxPerMs);
        const float yTailRaw = judgeY - static_cast<float>((n.endTimeMs - nowMs) * pxPerMs);
        // Clamp actively held head cleanly at the judgement line so the ribbon drains smoothly!
        const float yBot = std::min(judgeY, yHeadRaw);
        const float yTop = std::max(0.0f, yTailRaw);
        if (yBot <= yTop + 1.0f) {
            continue;
        }

        const float mistTop = verticalMist(yTop / h);
        const float mistBot = verticalMist(yBot / h);
        const float bodyInset = notePad + std::max(2.0f, (laneW - 2.0f * notePad) * 0.14f);
        const float x0 = static_cast<float>(col) * laneW + bodyInset;
        const float x1 = static_cast<float>(col + 1) * laneW - bodyInset;

        // Soft translucent ribbon body
        const float aTop = 0.40f * mistTop * masterAlpha;
        const float aBot = 0.56f * mistBot * masterAlpha;
        pushQuadPremul(verts, x0, yTop, x1, yBot, cr, cg, cb, aTop, aBot);

        // Luminous inner core filament
        const float mid = 0.5f * (x0 + x1);
        const float coreHW = std::max(1.5f, (x1 - x0) * 0.18f);
        pushQuadAdditive(verts, mid - coreHW, yTop, mid + coreHW, yBot, 1.0f, 1.0f, 1.0f,
                         0.22f * mistTop * masterAlpha, 0.34f * mistBot * masterAlpha);

        // Crisp rounded-feel tail cap
        if (yTailRaw >= 0.0f && yTailRaw <= judgeY) {
            const float capA = 0.72f * mistTop * masterAlpha;
            pushQuadPremul(verts, x0 - 1.0f, yTailRaw - 2.5f, x1 + 1.0f, yTailRaw + 2.5f, cr, cg, cb, capA,
                           capA);
        }
    }

    // -------------------------------------------------------------------------
    // Layer 5: Crisp Translucent Neon Tap Notes & Long Note Heads
    // -------------------------------------------------------------------------
    for (const sources::ChartNote* np : visibleNotes) {
        const sources::ChartNote& n = *np;
        const int col = std::clamp<int>(n.column, 0, lanes - 1);
        const float yCenter = judgeY - static_cast<float>((n.timeMs - nowMs) * pxPerMs);
        if (yCenter < -noteH || yCenter > h + noteH) {
            continue;
        }
        // Once a Long Note is actively held past the judgement line, hide its consumed head cleanly.
        if (n.endTimeMs > n.timeMs + 15.0 && yCenter > judgeY + 2.0f) {
            continue;
        }

        const float mist = verticalMist(yCenter / h);
        if (mist <= 0.01f) {
            continue;
        }

        const std::size_t kindIdx = static_cast<std::size_t>(std::clamp<int>(n.kind, 0, 2));
        const Rgb& cRgb = palette[static_cast<std::size_t>(col)][kindIdx];
        const float cr = cRgb.r;
        const float cg = cRgb.g;
        const float cb = cRgb.b;

        const float x0 = static_cast<float>(col) * laneW + notePad;
        const float x1 = static_cast<float>(col + 1) * laneW - notePad;
        const float y0 = yCenter - noteH * 0.5f;
        const float y1 = yCenter + noteH * 0.5f;

        // Subtle outer neon bloom halo
        const float glowPad = 4.0f;
        const float glowI = (0.28f + (m_kiai ? 0.08f : 0.0f)) * mist * masterAlpha;
        pushQuadAdditive(verts, x0 - glowPad * 0.5f, y0 - glowPad, x1 + glowPad * 0.5f, yCenter, cr, cg, cb,
                         0.0f, glowI);
        pushQuadAdditive(verts, x0 - glowPad * 0.5f, yCenter, x1 + glowPad * 0.5f, y1 + glowPad, cr, cg, cb,
                         glowI, 0.0f);

        // Frosted vibrant note capsule body
        const float bodyA = 0.88f * mist * masterAlpha;
        pushQuadPremul(verts, x0, y0, x1, y1, cr, cg, cb, bodyA, bodyA * 0.82f);

        // Crisp pearlescent top specular bevel (gives that clean Apple-glass / Argon polish!)
        const float specI = 0.52f * mist * masterAlpha;
        pushQuadAdditive(verts, x0 + 2.0f, y0, x1 - 2.0f, y0 + std::max(2.0f, noteH * 0.28f), 1.0f, 1.0f,
                         1.0f, specI, 0.0f);
    }

    // -------------------------------------------------------------------------
    // Layer 6: Luminous Judgement Bar + Sleek Per-Column Receptors
    // -------------------------------------------------------------------------
    {
        const float barGlow = (m_kiai ? 0.48f : 0.34f) * masterAlpha;
        pushQuadAdditive(verts, 0.0f, judgeY - 8.0f, w, judgeY, accR, accG, accB, 0.0f, barGlow);
        pushQuadAdditive(verts, 0.0f, judgeY, w, judgeY + 10.0f, accR, accG, accB, barGlow * 0.85f, 0.0f);
        // Razor-crisp bright judgement line core
        const float coreA = 0.78f * masterAlpha;
        pushQuadPremul(verts, 1.0f, judgeY - 1.2f, w - 1.0f, judgeY + 1.2f, 1.0f, 1.0f, 1.0f, coreA, coreA);

        // Per-column receptor pads with live hit illumination
        for (int c = 0; c < lanes; ++c) {
            const float flash = colFlash[static_cast<std::size_t>(c)];
            float cr = 1.0f;
            float cg = 1.0f;
            float cb = 1.0f;
            laneColor(c, lanes, tl.isTaiko, (tl.isTaiko && (c == 0 || c == 3)) ? 1 : 0, m_accentColor, cr, cg,
                      cb);
            const float x0 = static_cast<float>(c) * laneW + notePad;
            const float x1 = static_cast<float>(c + 1) * laneW - notePad;
            const float padA = (0.16f + 0.56f * flash) * masterAlpha;
            pushQuadPremul(verts, x0, judgeY - 3.5f, x1, judgeY + 3.5f, cr, cg, cb, padA, padA);
            if (flash > 0.05f) {
                pushQuadAdditive(verts, x0 - 2.0f, judgeY - 5.0f, x1 + 2.0f, judgeY + 5.0f, 1.0f, 1.0f, 1.0f,
                                 0.55f * flash * masterAlpha, 0.55f * flash * masterAlpha);
            }
        }
    }

    QSGGeometry* geom = node->geometry();
    const int totalVerts = static_cast<int>(verts.size());
    int cap = geom->vertexCount();
    if (totalVerts > cap) {
        // Bucket-grow in 1024-vertex chunks so the GPU vertex buffer is never reallocated mid-song.
        cap = ((totalVerts + 1023) / 1024) * 1024;
        geom->allocate(cap);
    }
    auto* dst = geom->vertexDataAsColoredPoint2D();
    if (totalVerts > 0) {
        std::copy(verts.begin(), verts.end(), dst);
    }
    if (cap > totalVerts) {
        QSGGeometry::ColoredPoint2D zero{};
        zero.set(0.0f, 0.0f, 0u, 0u, 0u, 0u);
        std::fill(dst + totalVerts, dst + cap, zero);
    }
    node->markDirty(QSGNode::DirtyGeometry);
    return node;
}

} // namespace opus::ui
