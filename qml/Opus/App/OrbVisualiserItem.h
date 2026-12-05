// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtCore/QVariantList>
#include <QtGui/QColor>
#include <QtQml/qqmlregistration.h>
#include <QtQuick/QQuickItem>

#include <array>

namespace opus::ui {

/// Single-draw-call GPU additive light renderer for Beat Orb — "Nova Core" Rhythm Visualiser:
/// 1. Tight Gaussian neon aura hugging the circular orb, pulsing cleanly with beat & Kiai energy.
/// 2. Dual counter-rotating precision orbital light arcs with luminous comet heads & iridescent hue
///    shift that expand and surge in velocity on every beat hit.
/// 3. 64 high-contrast sculpted dual-tone spectrum capsules driven by adaptive spectral floor
///    subtraction + power-curve contrast + on-beat kinetic burst (deep valleys -> explosive peaks).
/// 4. 64 floating detached peak-hold light caps hovering with gravity decay above every bar.
/// 5. Crisp on-beat shockwave ring and kinetic radial light shards.
/// [thread: ui / render]
class OrbVisualiserItem : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QVariantList bands READ bands WRITE setBands NOTIFY bandsChanged)
    Q_PROPERTY(double rmsLevel READ rmsLevel WRITE setRmsLevel NOTIFY rmsLevelChanged)
    Q_PROPERTY(QColor color READ color WRITE setColor NOTIFY colorChanged)
    Q_PROPERTY(double innerRadius READ innerRadius WRITE setInnerRadius NOTIFY visualChanged)
    Q_PROPERTY(double maxBarLength READ maxBarLength WRITE setMaxBarLength NOTIFY visualChanged)
    Q_PROPERTY(double intensityAlpha READ intensityAlpha WRITE setIntensityAlpha NOTIFY visualChanged)
    Q_PROPERTY(double beatGlow READ beatGlow WRITE setBeatGlow NOTIFY visualChanged)
    Q_PROPERTY(double rippleProgress READ rippleProgress WRITE setRippleProgress NOTIFY visualChanged)
    Q_PROPERTY(double rippleIntensity READ rippleIntensity WRITE setRippleIntensity NOTIFY visualChanged)
    Q_PROPERTY(bool particlesEnabled READ particlesEnabled WRITE setParticlesEnabled NOTIFY visualChanged)
    Q_PROPERTY(bool arcsEnabled READ arcsEnabled WRITE setArcsEnabled NOTIFY visualChanged)
    Q_PROPERTY(bool peaksEnabled READ peaksEnabled WRITE setPeaksEnabled NOTIFY visualChanged)
    Q_PROPERTY(bool wavesEnabled READ wavesEnabled WRITE setWavesEnabled NOTIFY visualChanged)
    Q_PROPERTY(double rotationSpeed READ rotationSpeed WRITE setRotationSpeed NOTIFY visualChanged)
    Q_PROPERTY(
        double outerRotationSpeed READ outerRotationSpeed WRITE setOuterRotationSpeed NOTIFY visualChanged)
    Q_PROPERTY(int outerRotationDirection READ outerRotationDirection WRITE setOuterRotationDirection NOTIFY
                   visualChanged)
    Q_PROPERTY(
        double innerRotationSpeed READ innerRotationSpeed WRITE setInnerRotationSpeed NOTIFY visualChanged)
    Q_PROPERTY(int innerRotationDirection READ innerRotationDirection WRITE setInnerRotationDirection NOTIFY
                   visualChanged)
    Q_PROPERTY(double colorSaturation READ colorSaturation WRITE setColorSaturation NOTIFY visualChanged)
    Q_PROPERTY(int barCount READ barCount WRITE setBarCount NOTIFY visualChanged)
    Q_PROPERTY(bool stageMode READ stageMode WRITE setStageMode NOTIFY visualChanged)
    Q_PROPERTY(bool playing READ playing WRITE setPlaying NOTIFY playingChanged)
    Q_PROPERTY(bool kiai READ kiai WRITE setKiai NOTIFY kiaiChanged)

public:
    static constexpr int kMaxBarCount = 96;
    static constexpr int kStreakCount = 28;
    static constexpr int kMaxSoundWaves = 48;

    explicit OrbVisualiserItem(QQuickItem* parent = nullptr);

    [[nodiscard]] QVariantList bands() const { return m_bands; }
    void setBands(const QVariantList& bands);

    [[nodiscard]] double rmsLevel() const { return m_rmsLevel; }
    void setRmsLevel(double rms);

    [[nodiscard]] QColor color() const { return m_color; }
    void setColor(const QColor& color);

    [[nodiscard]] double innerRadius() const { return m_innerRadius; }
    void setInnerRadius(double radius);

    [[nodiscard]] double maxBarLength() const { return m_maxBarLength; }
    void setMaxBarLength(double length);

    [[nodiscard]] double intensityAlpha() const { return m_intensityAlpha; }
    void setIntensityAlpha(double alpha);

    [[nodiscard]] double beatGlow() const { return m_beatGlow; }
    void setBeatGlow(double glow);

    [[nodiscard]] double rippleProgress() const { return m_rippleProgress; }
    void setRippleProgress(double progress);

    [[nodiscard]] double rippleIntensity() const { return m_rippleIntensity; }
    void setRippleIntensity(double intensity);

    [[nodiscard]] bool particlesEnabled() const { return m_particlesEnabled; }
    void setParticlesEnabled(bool enabled);

    [[nodiscard]] bool arcsEnabled() const { return m_arcsEnabled; }
    void setArcsEnabled(bool enabled);

    [[nodiscard]] bool peaksEnabled() const { return m_peaksEnabled; }
    void setPeaksEnabled(bool enabled);

    [[nodiscard]] bool wavesEnabled() const { return m_wavesEnabled; }
    void setWavesEnabled(bool enabled);

    [[nodiscard]] double rotationSpeed() const { return m_rotationSpeed; }
    void setRotationSpeed(double speed);

    [[nodiscard]] double outerRotationSpeed() const { return m_outerRotationSpeed; }
    void setOuterRotationSpeed(double speed);

    [[nodiscard]] int outerRotationDirection() const { return m_outerRotationDirection; }
    void setOuterRotationDirection(int direction);

    [[nodiscard]] double innerRotationSpeed() const { return m_innerRotationSpeed; }
    void setInnerRotationSpeed(double speed);

    [[nodiscard]] int innerRotationDirection() const { return m_innerRotationDirection; }
    void setInnerRotationDirection(int direction);

    [[nodiscard]] double colorSaturation() const { return m_colorSaturation; }
    void setColorSaturation(double saturation);

    [[nodiscard]] int barCount() const { return m_barCount; }
    void setBarCount(int count);

    [[nodiscard]] bool stageMode() const { return m_stageMode; }
    void setStageMode(bool stage);

    [[nodiscard]] bool playing() const { return m_playing; }
    void setPlaying(bool playing);

    [[nodiscard]] bool kiai() const { return m_kiai; }
    void setKiai(bool kiai);

    /// Advances high-contrast spectrum bars, peak-hold dots, dual orbital arcs, and kinetic shards.
    Q_INVOKABLE void step(double dtMs);

    /// Fires an immediate on-beat energy impulse into the bars, orbital arcs, and radial shards.
    Q_INVOKABLE void pulseParticles(double strength);

    /// Immediately clears dynamic motion (e.g. on Reduce Motion).
    Q_INVOKABLE void reset();

signals:
    void bandsChanged();
    void rmsLevelChanged();
    void colorChanged();
    void visualChanged();
    void playingChanged();
    void kiaiChanged();

protected:
    QSGNode* updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData* data) override;

private:
    struct Streak {
        float angle = 0.0f;
        float radiusNorm = 0.0f;
        float speed = 0.2f;
        float length = 14.0f;
        float thickness = 1.6f;
        float alpha = 0.5f;
    };

    /// Radial transient sound wave launched directly from a spiking frequency bin on the orb rim,
    /// cruising smoothly outward past the screen boundary before automatic pool recycling.
    struct SoundWave {
        bool active = false;
        float radiusPx = 0.0f;     ///< Current radial distance from orb center (px).
        float startRadius = 0.0f;  ///< Launch radius on the orb rim (px).
        float exitRadius = 900.0f; ///< Off-screen recycle radius beyond the farthest window corner (px).
        float speedPx = 420.0f;    ///< Outward cruise velocity (px/s).
        float ageSec = 0.0f;
        float angle = 0.0f;       ///< Emission angle matching the spiking spectrum bar (radians).
        float baseSweep = 0.65f;  ///< Angular width (radians), gently expands as it travels.
        float strength = 0.7f;    ///< Transient impact intensity in [0.30, 1.0].
        float hueShiftDeg = 0.0f; ///< Pitch-mapped harmonic hue shift (warm bass -> crystalline highs).
        float ripples = 3.0f;     ///< Subtle acoustic vibration cycles along the wavefront arc.
        float thickness = 3.0f;   ///< Core ribbon half-thickness (px).
    };

    void initStreaks();
    void spawnSoundWave(int bin, float pitchNorm, float strength, bool mirrorSide);

    QVariantList m_bands;
    std::array<float, 32> m_fft{};
    int m_fftCount = 0;
    double m_rmsLevel = 0.0;
    QColor m_color = QColor(255, 102, 171);
    double m_innerRadius = 120.0;
    double m_maxBarLength = 120.0;
    double m_intensityAlpha = 0.85;
    double m_beatGlow = 0.0;
    double m_rippleProgress = -1.0;
    double m_rippleIntensity = 0.0;
    bool m_particlesEnabled = true;
    bool m_arcsEnabled = true;
    bool m_peaksEnabled = true;
    bool m_wavesEnabled = true;
    double m_rotationSpeed = 1.0;
    double m_outerRotationSpeed = 1.0;
    int m_outerRotationDirection = -1;
    double m_innerRotationSpeed = 1.0;
    int m_innerRotationDirection = 1;
    double m_colorSaturation = 1.0;
    int m_barCount = 64;
    bool m_stageMode = false;
    bool m_playing = false;
    bool m_kiai = false;

    // Adaptive contrast & transient-burst state
    float m_spectralFloor = 0.25f;
    float m_prevDrumEnergy = 0.0f;
    float m_transientFlux = 0.0f;
    float m_beatBurst = 0.0f;

    // Up to 96 high-contrast spectrum bars + floating gravity peak-hold caps
    std::array<float, kMaxBarCount> m_barLevels{};
    std::array<float, kMaxBarCount> m_peakLevels{};
    std::array<float, kMaxBarCount> m_peakHoldSec{};
    std::array<float, kMaxBarCount> m_peakVelocity{};

    // Dual counter-rotating orbital arcs + spectrum rotation
    float m_ringRotation = 0.0f;
    float m_innerArcAngle = 0.0f;
    float m_outerArcAngle = 1.1f;

    // Kinetic radial light shards
    std::array<Streak, kStreakCount> m_streaks{};
    float m_streakBoost = 0.0f;

    // Melodic note-triggered radiating acoustic sound waves
    std::array<float, 32> m_prevFft{};
    std::array<float, 32> m_bandCooldown{};
    float m_waveCooldown = 0.0f;
    int m_waveCursor = 0;
    int m_waveSeq = 0;
    std::array<SoundWave, kMaxSoundWaves> m_waves{};
};

} // namespace opus::ui
