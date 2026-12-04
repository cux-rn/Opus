// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtCore/QObject>
#include <QtCore/QString>

#include <atomic>

class QQuickWindow;

namespace opus::app {

struct StartupOptions {
    /// When set, a screenshot of the window is saved here after `captureDelayMs`, then the app quits.
    QString capturePath;
    int captureDelayMs = 1200;
    /// When set, startup timings are written here as JSON.
    QString reportPath;
    /// Milestones measured in main(), in ms since process creation (see platform::ProcessTime).
    double mainEnteredMs = -1.0;
    double appCreatedMs = -1.0;
    double fontsLoadedMs = -1.0;
    double languageReadyMs = -1.0;
    double qmlLoadedMs = -1.0;
};

/// Measures cold start (process creation to first presented frame) against the budget in
/// ARCHITECTURE §8, and implements --capture / --report for automated checks.
/// [thread: ui]
class StartupProbe : public QObject {
    Q_OBJECT

public:
    StartupProbe(QQuickWindow* window, StartupOptions options, QObject* parent = nullptr);

private:
    void onFirstFrame(double firstFrameMs);
    void writeReport() const;
    void capture();

    QQuickWindow* m_window;
    StartupOptions m_options;
    std::atomic_bool m_seenFirstFrame{false};
    double m_firstFrameMs = -1.0;
};

} // namespace opus::app
