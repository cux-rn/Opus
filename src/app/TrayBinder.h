// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "platform/SystemTray.h"

#include <QtCore/QObject>

#include <memory>

class QQuickWindow;

namespace opus::ui {
class AppSettings;
class LanguageManager;
class PlaybackController;
} // namespace opus::ui

namespace opus::app {

/// Connects the native system tray icon to the main window, PlaybackController, and AppSettings
/// (including optional minimize-to-tray on close).
class TrayBinder : public QObject {
    Q_OBJECT

public:
    TrayBinder(QQuickWindow* window, ui::PlaybackController* playback, ui::AppSettings* settings,
               ui::LanguageManager* language, QObject* parent = nullptr);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void updateTooltip();
    void updateLabels();

    QQuickWindow* m_window = nullptr;
    ui::PlaybackController* m_playback = nullptr;
    ui::AppSettings* m_settings = nullptr;
    std::unique_ptr<platform::SystemTray> m_tray;
    bool m_quitting = false;
};

} // namespace opus::app
