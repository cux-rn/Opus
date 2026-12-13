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

/// Single-draw-call GPU additive Kiai Time stage lighting with selectable optical presets:
/// - "both":  (Default) Balanced alternating Gaussian side-blooms + soft sweeping concert beams.
/// - "side":  Calibrated osu!lazer alternating Left <-> Right Gaussian side-blooms + edge rims.
/// - "beams": Soft 6-slice Gaussian-cross-section sweeping concert beams.
/// - "halo":  Stage Spotlight — overhead cathedral Gaussian key-light + crossing floor uplights.
/// - "quad":  Quad Chase — 4-corner radial Gaussian domes chasing clockwise in lockstep with beats.
/// - "off":   Stage lighting off.
///
/// Paired independently with one-shot Kiai entry star bursts (`burstStyle`):
/// - "stars":     (Default) Authentic osu! twin vertical soft-bloomed 5-pointed StarFountain geyser.
/// - "arc":       Grand twin inward-arching concert star cannons launching from the lower corners.
/// - "quadstars": 4 staggered vertical StarFountain columns framing the stage.
/// - "off":       Entry burst off.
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
    /// Lighting style: "both" | "side" | "beams" | "halo" | "quad" | "off"
    Q_PROPERTY(QString lightStyle READ lightStyle WRITE setLightStyle NOTIFY visualChanged)
    /// Brightness multiplier in [0.30, 1.60] (calibrated so 1.0 never clips/overexposes).
    Q_PROPERTY(double lightIntensity READ lightIntensity WRITE setLightIntensity NOTIFY visualChanged)
    /// One-shot Kiai entry burst style: "stars" | "arc" | "quadstars" | "off"
    Q_PROPERTY(QString burstStyle READ burstStyle WRITE setBurstStyle NOTIFY visualChanged)
    Q_PROPERTY(QColor accentColor READ accentColor WRITE setAccentColor NOTIFY visualChanged)
    Q_PROPERTY(double trackPositionMs READ trackPositionMs WRITE setTrackPositionMs NOTIFY timingChanged)
    Q_PROPERTY(QVariantList timingPoints READ timingPoints WRITE setTimingPoints NOTIFY timingChanged)
    Q_PROPERTY(double playbackRate READ playbackRate WRITE setPlaybackRate NOTIFY timingChanged)
    Q_PROPERTY(double beatOffsetMs READ beatOffsetMs WRITE setBeatOffsetMs NOTIFY timingChanged)
    Q_PROPERTY(double beatIntensity READ beatIntensity WRITE setBeatIntensity NOTIFY visualChanged)
    Q_PROPERTY(double energy READ energy WRITE setEnergy NOTIFY energyChanged)
    Q_PROPERTY(bool animating READ animating NOTIFY animatingChanged)

public:
    static constexpr int kMaxStars = 160;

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

    [[nodiscard]] QString burstStyle() const { return m_burstStyle; }
    void setBurstStyle(const QString& style);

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

    /// Advances smooth Kiai envelope, beat pulses, corner chase, and entry bursts.
    Q_INVOKABLE void step(double dtMs);

    /// Immediately clears all active glow and particles.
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

    struct Star {
        bool alive = false;
        bool fromRight = false;
        float x = 0.0f;
        float y = 0.0f;
        float vx = 0.0f;
        float vy = 0.0f;
        float gravity = 1.15f;
        float drag = 0.45f;
        float age = 0.0f;
        float life = 1.6f;
        float radius = 24.0f;
        float angle = 0.0f;
        float spin = 0.0f;
        float alpha = 0.85f;
    };

    float nextRand();
    void triggerEntryBurst(bool preview);
    void spawnVerticalStar(float anchorX, bool fromRight, float speedScale, float sizeScale);
    void spawnArcStar(bool fromRight);
    void syncAnimating();

    bool m_active = false;
    bool m_kiai = false;
    bool m_playing = false;
    bool m_stageMode = false;
    QString m_lightStyle = QStringLiteral("both");
    double m_lightIntensity = 1.0;
    QString m_burstStyle = QStringLiteral("stars");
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
    int m_quadStep = 0;

    // Smooth envelopes & 4-corner beat chase (TL, TR, BR, BL)
    float m_timeSec = 0.0f;
    float m_kiaiMix = 0.0f;
    float m_leftFlash = 0.0f;
    float m_rightFlash = 0.0f;
    float m_beatBreath = 0.0f;
    float m_entryBreath = 0.0f;
    float m_smoothEnergy = 0.0f;
    std::array<float, 4> m_quadCornerFlashes{0.0f, 0.0f, 0.0f, 0.0f};

    // One-shot Kiai-entry continuous star fountain timers
    float m_fountainTimeLeft = 0.0f;
    float m_fountainElapsed = 0.0f;
    float m_fountainSpawnAcc = 0.0f;
    float m_fountainInnerAcc = 0.0f;

    // Deterministic fast PRNG & fixed-capacity star pool
    std::uint32_t m_rngState = 0x5A17C931u;
    std::array<Star, kMaxStars> m_stars{};
    int m_nextStarCursor = 0;
    int m_activeStarCount = 0;
};

} // namespace opus::ui
