// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtCore/QAbstractNativeEventFilter>
#include <QtCore/QObject>

namespace opus::ui {
class AppSettings;
class PlaybackController;
} // namespace opus::ui

namespace opus::app {

/// Registers OS-wide media playback hotkeys (Win32 RegisterHotKey, Ctrl+Alt+Space/Arrows/L)
/// so playback can be controlled while gaming or working in other apps.
/// Cleanly registers/unregisters in sync with AppSettings::globalHotkeys.
class GlobalHotkeyBinder
    : public QObject
    , public QAbstractNativeEventFilter {
    Q_OBJECT

public:
    GlobalHotkeyBinder(ui::PlaybackController* playback, ui::AppSettings* settings,
                       QObject* parent = nullptr);
    ~GlobalHotkeyBinder() override;

    bool nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result) override;

private:
    void syncRegistration();
    void registerAll();
    void unregisterAll();

    ui::PlaybackController* m_playback = nullptr;
    ui::AppSettings* m_settings = nullptr;
    bool m_registered = false;
};

} // namespace opus::app
