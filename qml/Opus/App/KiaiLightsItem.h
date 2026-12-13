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
/// - "side":   Calibrated osu!lazer alternating Left <-> Right Gaussian side-blooms + edge rims.
/// - "aurora": Flowing 3-layer iridescent silk-aurora curtains with beat-driven lateral wave ripples.
/// - "prism":  Cinema anamorphic horizontal lens flare + expanding chromatic acoustic resonance rings.
/// - "beams":  Soft 6-slice Gaussian-cross-section sweeping concert beams.
/// - "both":   Balanced alternating side-blooms + soft volumetric beams.
/// - "off":    Stage lighting off.
///
/// Paired independently with selectable one-shot Kiai entry bursts (`burstStyle`):
/// - "stars":  Authentic osu! twin vertical soft-bloomed 5-pointed StarFountain geyser.
/// - "nova":   Triple staggered chromatic optical shock-rings + delicate radial light sparks.
/// - "motes":  Weightless twinkling horizon fireflies rising smoothly across the stage.
/// - "off":    Entry burst off.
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
    /// Lighting style: "side" | "aurora" | "prism" | "beams" | "both" | "off"
    Q_PROPERTY(QString lightStyle READ lightStyle WRITE setLightStyle NOTIFY visualChanged)
    /// Brightness multiplier in [0.30, 1.60] (calibrated so 1.0 never clips/overexposes).
    Q_PROPERTY(double lightIntensity READ lightIntensity WRITE setLightIntensity NOTIFY visualChanged)
    /// One-shot Kiai entry burst style: "stars" | "nova" | "motes" | "off"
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
    static constexpr int kMaxStars = 128;
    static constexpr int kMaxRings = 8;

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

    /// Advances smooth Kiai envelope, beat pulses, aurora waves, rings, and entry bursts.
    Q_INVOKABLE void step(double dtMs);

    /// Immediately clears all active glow, rings, and particles.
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
    enum class ParticleVisual : std::uint8_t {
        Star = 0,  ///< Soft-bloomed 5-pointed osu! StarFountain star
        Orb = 1,   ///< Twinkling soft aurora firefly bokeh orb
        Spark = 2, ///< Crisp radial optical micro-spark for Nova entry
    };

    struct TimingSegment {
        double timeMs = 0.0;
        double beatLengthMs = 500.0;
        int meter = 4;
    };

    struct Star {
        bool alive = false;
        bool fromRight = false;
        ParticleVisual visual = ParticleVisual::Star;
        float x = 0.0f;
        float y = 0.0f;
        float vx = 0.0f;
        float vy = 0.0f;
        float gravity = 1.15f;
        float drag = 0.45f;
        float wobbleAmp = 0.0f;
        float wobbleFreq = 2.0f;
        float wobblePhase = 0.0f;
        float age = 0.0f;
        float life = 1.6f;
        float radius = 24.0f;
        float angle = 0.0f;
        float spin = 0.0f;
        float alpha = 0.85f;
    };

    struct OpticalRing {
        bool alive = false;
        float delay = 0.0f; ///< Stagger delay in seconds before ring launches
        float age = 0.0f;
        float life = 1.15f;
        float startRadiusFrac = 0.10f; ///< Relative to min(w, h)
        float endRadiusFrac = 0.95f;   ///< Relative to hypot(w, h) * 0.55
        float thickness = 28.0f;
        float intensity = 0.32f;
        float hueShift = 0.0f; ///< Subtle chromatic dispersion offset
    };

    float nextRand();
    void spawnFountainStar(bool fromRight);
    void spawnNovaBurst();
    void spawnAuroraFireflies(int count);
    void spawnResonanceRing(float delaySec, float lifeSec, float thickness, float intensity, float hueShift);
    void syncAnimating();

    bool m_active = false;
    bool m_kiai = false;
    bool m_playing = false;
    bool m_stageMode = false;
    QString m_lightStyle = QStringLiteral("side");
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

    // Smooth envelopes & aurora wave propagation clock
    float m_timeSec = 0.0f;
    float m_kiaiMix = 0.0f;
    float m_leftFlash = 0.0f;
    float m_rightFlash = 0.0f;
    float m_beatBreath = 0.0f;
    float m_entryBreath = 0.0f;
    float m_smoothEnergy = 0.0f;
    float m_auroraWaveAge = 10.0f;

    // One-shot Kiai-entry continuous StarFountain geyser timer
    float m_fountainTimeLeft = 0.0f;
    float m_fountainSpawnAcc = 0.0f;

    // Deterministic fast PRNG & fixed-capacity pools
    std::uint32_t m_rngState = 0x5A17C931u;
    std::array<Star, kMaxStars> m_stars{};
    int m_nextStarCursor = 0;
    int m_activeStarCount = 0;

    std::array<OpticalRing, kMaxRings> m_rings{};
    int m_nextRingCursor = 0;
    int m_activeRingCount = 0;
};

} // namespace opus::ui
