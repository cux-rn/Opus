// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtCore/QString>

#include <functional>
#include <memory>

namespace opus::app::platform {

struct SystemTrayCallbacks {
    std::function<void()> onShowHide;
    std::function<void()> onTogglePlay;
    std::function<void()> onPrevious;
    std::function<void()> onNext;
    std::function<void()> onToggleDesktopLyrics;
    std::function<void()> onQuit;
    std::function<void(int globalX, int globalY)> onContextMenuRequested;
};

struct SystemTrayLabels {
    QString showWindow;
    QString playPause;
    QString previous;
    QString next;
    QString desktopLyrics;
    QString quit;
};

/// Native OS notification-area tray icon (Win32 Shell_NotifyIconW on Windows, zero QtWidgets).
class SystemTray {
public:
    virtual ~SystemTray() = default;

    /// Updates the hover tooltip (e.g. "Opus · Title — Artist").
    virtual void setTooltip(const QString& text) = 0;
    /// Updates localized context-menu item labels.
    virtual void setLabels(const SystemTrayLabels& labels) = 0;

    [[nodiscard]] static std::unique_ptr<SystemTray> create(SystemTrayCallbacks callbacks);
};

} // namespace opus::app::platform
