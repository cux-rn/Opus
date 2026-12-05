// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/sources/ChartNotesParser.h"

#include <QtCore/QVariantList>
#include <QtGui/QColor>
#include <QtQml/qqmlregistration.h>
#include <QtQuick/QQuickItem>
#include <QtQuick/QSGGeometry>

#include <array>
#include <cstdint>
#include <vector>

namespace opus::ui {

/// GPU-batched, single-draw-call translucent vertical chart-note highway for Beat Orb full-stage mode.
/// Loads `.osu` (stable + lazer), Malody `.mc`, Quaver `.qua`, and StepMania `.sm`/`.ssc` notes
/// asynchronously on a background worker thread and renders them synced to `trackPositionMs` at
/// native display refresh rate (60–240 Hz) with customizable scroll speed and translucency.
/// [thread: ui / render]
class ChartNotesItem : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT

    /// Primary audio path of the active track (triggers async chart discovery & parsing).
    Q_PROPERTY(QString audioPath READ audioPath WRITE setAudioPath NOTIFY audioPathChanged)
    /// Optional companion rhythm-game audio path (e.g. when playing lossless FLAC paired with an osu! chart).
    Q_PROPERTY(QString companionAudioPath READ companionAudioPath WRITE setCompanionAudioPath NOTIFY
                   audioPathChanged)
    /// Audio-to-companion chart sync offset in milliseconds.
    Q_PROPERTY(
        double companionOffsetMs READ companionOffsetMs WRITE setCompanionOffsetMs NOTIFY audioPathChanged)
    /// Current extrapolated playback position in milliseconds (60–240 Hz).
    Q_PROPERTY(double trackPositionMs READ trackPositionMs WRITE setTrackPositionMs NOTIFY positionChanged)
    /// Active playback speed multiplier (keeps visual scroll speed consistent across rate changes).
    Q_PROPERTY(double playbackRate READ playbackRate WRITE setPlaybackRate NOTIFY visualChanged)
    /// User-adjustable scroll speed in osu!mania units `[10, 40]` (default `22`, higher = faster).
    Q_PROPERTY(double scrollSpeed READ scrollSpeed WRITE setScrollSpeed NOTIFY visualChanged)
    /// Overall translucency multiplier in `[0.20, 0.95]` (default `0.62`).
    Q_PROPERTY(double visualOpacity READ visualOpacity WRITE setVisualOpacity NOTIFY visualChanged)
    /// Album-cover harmonic accent color.
    Q_PROPERTY(QColor accentColor READ accentColor WRITE setAccentColor NOTIFY visualChanged)
    Q_PROPERTY(bool playing READ playing WRITE setPlaying NOTIFY visualChanged)
    Q_PROPERTY(bool kiai READ kiai WRITE setKiai NOTIFY visualChanged)
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY visualChanged)

    Q_PROPERTY(bool hasNotes READ hasNotes NOTIFY chartChanged)
    Q_PROPERTY(int laneCount READ laneCount NOTIFY chartChanged)
    Q_PROPERTY(QString modeLabel READ modeLabel NOTIFY chartChanged)
    Q_PROPERTY(QString difficultyName READ difficultyName NOTIFY chartChanged)
    Q_PROPERTY(int chartCount READ chartCount NOTIFY chartChanged)
    Q_PROPERTY(int selectedChartIndex READ selectedChartIndex WRITE setSelectedChartIndex NOTIFY chartChanged)
    Q_PROPERTY(QVariantList availableCharts READ availableCharts NOTIFY chartChanged)

public:
    explicit ChartNotesItem(QQuickItem* parent = nullptr);
    ~ChartNotesItem() override = default;

    [[nodiscard]] QString audioPath() const { return m_audioPath; }
    void setAudioPath(const QString& path);

    [[nodiscard]] QString companionAudioPath() const { return m_companionAudioPath; }
    void setCompanionAudioPath(const QString& path);

    [[nodiscard]] double companionOffsetMs() const { return m_companionOffsetMs; }
    void setCompanionOffsetMs(double offsetMs);

    [[nodiscard]] double trackPositionMs() const { return m_trackPositionMs; }
    void setTrackPositionMs(double ms);

    [[nodiscard]] double playbackRate() const { return m_playbackRate; }
    void setPlaybackRate(double rate);

    [[nodiscard]] double scrollSpeed() const { return m_scrollSpeed; }
    void setScrollSpeed(double speed);

    [[nodiscard]] double visualOpacity() const { return m_visualOpacity; }
    void setVisualOpacity(double opacity);

    [[nodiscard]] QColor accentColor() const { return m_accentColor; }
    void setAccentColor(const QColor& color);

    [[nodiscard]] bool playing() const { return m_playing; }
    void setPlaying(bool playing);

    [[nodiscard]] bool kiai() const { return m_kiai; }
    void setKiai(bool kiai);

    [[nodiscard]] bool active() const { return m_active; }
    void setActive(bool active);

    [[nodiscard]] bool hasNotes() const { return !activeTimeline().empty(); }
    [[nodiscard]] int laneCount() const { return activeTimeline().laneCount; }
    [[nodiscard]] QString modeLabel() const { return QString::fromStdString(activeTimeline().modeLabel); }
    [[nodiscard]] QString difficultyName() const {
        return QString::fromStdString(activeTimeline().difficultyName);
    }
    [[nodiscard]] int chartCount() const { return static_cast<int>(m_charts.size()); }
    [[nodiscard]] int selectedChartIndex() const { return m_selectedChartIndex; }
    void setSelectedChartIndex(int index);
    [[nodiscard]] QVariantList availableCharts() const;

    /// Steps to the next (`+1`) or previous (`-1`) chart difficulty when multiple charts exist.
    Q_INVOKABLE void cycleChart(int delta = 1);

    /// Loads a synthetic 4K rhythm pattern (taps + long notes + barlines) for visual tests/previews.
    Q_INVOKABLE void loadDemoNotes(int lanes = 4);

signals:
    void audioPathChanged();
    void positionChanged();
    void visualChanged();
    void chartChanged();

protected:
    QSGNode* updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData* data) override;

private:
    void reloadChartAsync();
    [[nodiscard]] const sources::ChartNotesTimeline& activeTimeline() const;

    QString m_audioPath;
    QString m_companionAudioPath;
    double m_companionOffsetMs = 0.0;
    double m_trackPositionMs = 0.0;
    double m_playbackRate = 1.0;
    double m_scrollSpeed = 22.0;
    double m_visualOpacity = 0.62;
    QColor m_accentColor{244, 91, 154};
    bool m_playing = false;
    bool m_kiai = false;
    bool m_active = true;

    std::uint64_t m_loadGeneration = 0;
    std::vector<sources::ChartNotesTimeline> m_charts;
    int m_selectedChartIndex = 0;

    // Render-thread VSync Phase-Locked Loop (PLL) clock & persistent zero-alloc geometry buffers.
    bool m_pllInitialized = false;
    double m_pllClockMs = 0.0;
    double m_lastHostSec = 0.0;
    std::vector<QSGGeometry::ColoredPoint2D> m_verts;
    std::vector<const sources::ChartNote*> m_visibleNotes;
};

} // namespace opus::ui
