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

/// Single-draw-call GPU additive stage lighting for osu! Kiai Time climax sections:
/// 1. Rhythmic left/right screen-edge Kiai glow curtains + subtle stage footlight wash that snap
///    bright on every beat with alternating concert-stage depth and zero center-lyric washout.
/// 2. Soft volumetric diagonal spotlight beams sweeping smoothly from the lower stage corners.
/// 3. Corner horizon starburst flares that ignite on Kiai entry and every downbeat.
/// 4. Iconic osu!-inspired Kiai Starlight & Diamond Spark Fountains erupting in parabolic arcs
///    from both lower corners with twinkle, spin, and velocity-stretched tails.
///
/// Emits zero vertices and sets `animating = false` when outside Kiai Time (after exit tails fade),
/// costing 0.00 ms when idle. Respects reduce-motion via `active`.
/// [thread: ui / render]
class KiaiLightsItem : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    Q_PROPERTY(bool kiai READ kiai WRITE setKiai NOTIFY kiaiChanged)
    Q_PROPERTY(bool playing READ playing WRITE setPlaying NOTIFY playingChanged)
    Q_PROPERTY(bool stageMode READ stageMode WRITE setStageMode NOTIFY visualChanged)
    Q_PROPERTY(QColor accentColor READ accentColor WRITE setAccentColor NOTIFY visualChanged)
    Q_PROPERTY(double trackPositionMs READ trackPositionMs WRITE setTrackPositionMs NOTIFY timingChanged)
    Q_PROPERTY(QVariantList timingPoints READ timingPoints WRITE setTimingPoints NOTIFY timingChanged)
    Q_PROPERTY(double playbackRate READ playbackRate WRITE setPlaybackRate NOTIFY timingChanged)
    Q_PROPERTY(double beatOffsetMs READ beatOffsetMs WRITE setBeatOffsetMs NOTIFY timingChanged)
    Q_PROPERTY(double beatIntensity READ beatIntensity WRITE setBeatIntensity NOTIFY visualChanged)
    Q_PROPERTY(double energy READ energy WRITE setEnergy NOTIFY energyChanged)
    Q_PROPERTY(bool animating READ animating NOTIFY animatingChanged)

public:
    static constexpr int kMaxSparks = 160;

    explicit KiaiLightsItem(QQuickItem* parent = nullptr);

    [[nodiscard]] bool active() const { return m_active; }
    void setActive(bool active);

    [[nodiscard]] bool kiai() const { return m_kiai; }
    void setKiai(bool kiai);

    [[nodiscard]] bool playing() const { return m_playing; }
    void setPlaying(bool playing);

    [[nodiscard]] bool stageMode() const { return m_stageMode; }
    void setStageMode(bool stageMode);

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

    /// Advances Kiai envelope, beat pulses, sweeping beams, and corner starlight fountains.
    Q_INVOKABLE void step(double dtMs);

    /// Immediately clears all active particles and glow (e.g. on track change or reduce-motion).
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

    struct Spark {
        bool alive = false;
        bool isStar = true; ///< true = 4-point osu! starlight, false = kinetic diamond streak
        float x = 0.0f;     ///< normalized [0..1] viewport X
        float y = 0.0f;     ///< normalized [0..1] viewport Y
        float vx = 0.0f;    ///< normalized units / sec
        float vy = 0.0f;    ///< normalized units / sec
        float age = 0.0f;
        float life = 1.0f;
        float size = 8.0f; ///< pixels at 1080p reference scale
        float angle = 0.0f;
        float spin = 0.0f;
        float twinkleFreq = 8.0f;
        float twinklePhase = 0.0f;
        float tintMix = 0.0f; ///< 0 = primary accent, 0.5 = warm champagne gold, 1 = prism harmonic
        float alpha = 0.85f;
    };

    float nextRand();
    void spawnFountainBurst(int countPerSide, float power, bool includeAmbientSide);
    void spawnOneSpark(bool fromRight, float power, bool ambientSide);
    void syncAnimating();

    bool m_active = false;
    bool m_kiai = false;
    bool m_playing = false;
    bool m_stageMode = false;
    QColor m_accentColor = QColor(255, 102, 171);
    double m_trackPositionMs = 0.0;
    QVariantList m_timingPoints;
    std::vector<TimingSegment> m_parsedTiming;
    double m_playbackRate = 1.0;
    double m_beatOffsetMs = 0.0;
    double m_beatIntensity = 1.0;
    double m_energy = 0.0;
    bool m_animating = false;

    // Beat tracker (synchronized to osu! [TimingPoints] or estimated grid)
    int m_lastBeatIndex = -999999;
    double m_lastTpTimeMs = -1e12;
    bool m_beatParity = false;

    // Smooth Kiai lighting envelopes
    float m_timeSec = 0.0f;
    float m_kiaiMix = 0.0f;
    float m_ignitionFlash = 0.0f;
    float m_beatPulse = 0.0f;
    float m_downbeatPulse = 0.0f;
    float m_smoothEnergy = 0.0f;
    float m_ambientSpawnAcc = 0.0f;

    // Deterministic fast PRNG & fixed-capacity spark pool (zero heap alloc during playback)
    std::uint32_t m_rngState = 0x5A17C931u;
    std::array<Spark, kMaxSparks> m_sparks{};
    int m_nextSparkCursor = 0;
    int m_activeSparkCount = 0;
};

} // namespace opus::ui
