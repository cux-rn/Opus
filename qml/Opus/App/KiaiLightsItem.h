// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtCore/QVariantList>
#include <QtGui/QColor>
#include <QtQml/qqmlregistration.h>
#include <QtQuick/QQuickItem>

#include <array>
#include <cstdint>
#include <vector>

namespace opus::ui {

/// Single-draw-call GPU additive Kiai Time stage lighting tailored to Opus's liquid-glass aesthetic:
/// 1. Vivid alternating Left <-> Right curved elliptical Gaussian side-blooms + luminous edge rims
///    pulsing cleanly on odd/even beats like osu!lazer Kiai flashes (zero straight cones).
/// 2. Dual lower-corner radial starburst blooms + curved bottom-horizon Kiai ignition wave +
///    subtle full-stage beat breath wash.
/// 3. Grand one-shot luminous glass-bubble fountain (hollow translucent rim + crisp specular
///    glass glint + buoyant sinusoidal wobble) erupting upward from both lower corners ONCE right
///    when entering each Kiai section.
///
/// Costs 0.00 ms when idle outside Kiai Time. Respects reduce-motion via `active`.
/// [thread: ui / render]
class KiaiLightsItem : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    Q_PROPERTY(bool kiai READ kiai WRITE setKiai NOTIFY kiaiChanged)
    Q_PROPERTY(bool playing READ playing WRITE setPlaying NOTIFY playingChanged)
    Q_PROPERTY(bool stageMode READ stageMode WRITE setStageMode NOTIFY visualChanged)
    /// Lighting style: "side" | "beams" | "both" | "off"
    Q_PROPERTY(QString lightStyle READ lightStyle WRITE setLightStyle NOTIFY visualChanged)
    /// Brightness multiplier in [0.30, 1.60] (calibrated so 1.0 never clips/overexposes).
    Q_PROPERTY(double lightIntensity READ lightIntensity WRITE setLightIntensity NOTIFY visualChanged)
    /// Enables the one-shot rising translucent glass-bubble fountain at Kiai entry.
    Q_PROPERTY(bool bubblesEnabled READ bubblesEnabled WRITE setBubblesEnabled NOTIFY visualChanged)
    Q_PROPERTY(QColor accentColor READ accentColor WRITE setAccentColor NOTIFY visualChanged)
    Q_PROPERTY(double trackPositionMs READ trackPositionMs WRITE setTrackPositionMs NOTIFY timingChanged)
    Q_PROPERTY(QVariantList timingPoints READ timingPoints WRITE setTimingPoints NOTIFY timingChanged)
    Q_PROPERTY(double playbackRate READ playbackRate WRITE setPlaybackRate NOTIFY timingChanged)
    Q_PROPERTY(double beatOffsetMs READ beatOffsetMs WRITE setBeatOffsetMs NOTIFY timingChanged)
    Q_PROPERTY(double beatIntensity READ beatIntensity WRITE setBeatIntensity NOTIFY visualChanged)
    Q_PROPERTY(double energy READ energy WRITE setEnergy NOTIFY energyChanged)
    Q_PROPERTY(bool animating READ animating NOTIFY animatingChanged)

public:
    static constexpr int kMaxBubbles = 96;

    explicit KiaiLightsItem(QQuickItem* parent = nullptr);

    [[nodiscard]] bool active() const { return m_active; }
    void setActive(bool active);

    [[nodiscard]] bool kiai() const { return m_kiai; }
    void setKiai(bool kiai);

    [[nodiscard]] bool playing() const { return m_playing; }
    void setPlaying(bool playing);

    [[nodiscard]] bool stageMode() const { return m_stageMode; }
    void setStageMode(bool stageMode);

    [[nodiscard]] QString lightStyle() const { return m_lightStyle; }
    void setLightStyle(const QString& style);

    [[nodiscard]] double lightIntensity() const { return m_lightIntensity; }
    void setLightIntensity(double intensity);

    [[nodiscard]] bool bubblesEnabled() const { return m_bubblesEnabled; }
    void setBubblesEnabled(bool enabled);

    [[nodiscard]] QColor accentColor() const { return m_accentColor; }
    void setAccentColor(const QColor& color);

    [[nodiscard]] double trackPositionMs() const { return m_trackPositionMs; }
    void setTrackPositionMs(double ms);

    [[nodiscard]] QVariantList timingPoints() const { return m_timingPoints; }
    void setTimingPoints(const QVariantList& points);

    [[nodiscard]] double playbackRate() const { return m_playbackRate; }
    void setPlaybackRate(double rate);

    [[nodiscard]] double beatOffsetMs() const { return m_beatOffsetMs; }
    void setBeatOffsetMs(double offsetMs);

    [[nodiscard]] double beatIntensity() const { return m_beatIntensity; }
    void setBeatIntensity(double intensity);

    [[nodiscard]] double energy() const { return m_energy; }
    void setEnergy(double energy);

    [[nodiscard]] bool animating() const { return m_animating; }

    /// Advances smooth Kiai envelope, alternating left/right beat flashes, and rising bubbles.
    Q_INVOKABLE void step(double dtMs);

    /// Immediately clears all active glow and bubbles (e.g. on track change or reduce-motion).
    Q_INVOKABLE void reset();

signals:
    void activeChanged();
    void kiaiChanged();
    void playingChanged();
    void visualChanged();
    void timingChanged();
    void energyChanged();
    void animatingChanged();

protected:
    QSGNode* updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData* data) override;

private:
    struct TimingSegment {
        double timeMs = 0.0;
        double beatLengthMs = 500.0;
        int meter = 4;
    };

    struct Bubble {
        bool alive = false;
        bool fromRight = false;
        float x = 0.0f;  ///< normalized [0..1] viewport X
        float y = 0.0f;  ///< normalized [0..1] viewport Y
        float vx = 0.0f; ///< normalized units / sec
        float vy = 0.0f; ///< normalized units / sec
        float buoyancy = -0.06f; ///< gentle upward lift so bubbles float gracefully instead of plummeting
        float drag = 1.1f;
        float wobbleAmp = 0.015f;
        float wobbleFreq = 3.5f;
        float wobblePhase = 0.0f;
        float age = 0.0f;
        float life = 2.0f;
        float radius = 14.0f; ///< pixels at reference scale
        float alpha = 0.80f;
    };

    float nextRand();
    void spawnEntryBubbles(bool fromRight, int count);
    void spawnEdgeBubble(bool fromRight);
    void syncAnimating();

    bool m_active = false;
    bool m_kiai = false;
    bool m_playing = false;
    bool m_stageMode = false;
    QString m_lightStyle = QStringLiteral("side");
    double m_lightIntensity = 1.0;
    bool m_bubblesEnabled = true;
    QColor m_accentColor = QColor(255, 102, 171);
    double m_trackPositionMs = 0.0;
    QVariantList m_timingPoints;
    std::vector<TimingSegment> m_parsedTiming;
    double m_playbackRate = 1.0;
    double m_beatOffsetMs = 0.0;
    double m_beatIntensity = 1.0;
    double m_energy = 0.0;
    bool m_animating = false;

    // Beat tracker synchronized to osu! [TimingPoints] or estimated beat grid
    int m_lastBeatIndex = -999999;
    double m_lastTpTimeMs = -1e12;
    bool m_nextIsRight = false;

    // Vivid alternating left/right flash, corner bloom, beat breath & entry ignition envelopes
    float m_timeSec = 0.0f;
    float m_kiaiMix = 0.0f;
    float m_leftFlash = 0.0f;
    float m_rightFlash = 0.0f;
    float m_beatBreath = 0.0f;
    float m_entryBreath = 0.0f;
    float m_smoothEnergy = 0.0f;

    // Deterministic fast PRNG & fixed-capacity optical bubble pool
    std::uint32_t m_rngState = 0x5A17C931u;
    std::array<Bubble, kMaxBubbles> m_bubbles{};
    int m_nextBubbleCursor = 0;
    int m_activeBubbleCount = 0;
};

} // namespace opus::ui
