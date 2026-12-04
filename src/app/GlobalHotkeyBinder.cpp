// SPDX-License-Identifier: GPL-3.0-or-later
#include "GlobalHotkeyBinder.h"

#include "AppSettings.h"
#include "PlaybackController.h"

#include <QtGui/QGuiApplication>

#include <algorithm>

#ifdef _WIN32
#include <windows.h>
#endif

namespace opus::app {

namespace {

enum HotkeyId : int {
    kPlayPause = 0x4F01,
    kNextTrack = 0x4F02,
    kPrevTrack = 0x4F03,
    kVolumeUp = 0x4F04,
    kVolumeDown = 0x4F05,
    kDesktopLyrics = 0x4F06,
};

} // namespace

GlobalHotkeyBinder::GlobalHotkeyBinder(ui::PlaybackController* playback, ui::AppSettings* settings,
                                       QObject* parent)
    : QObject(parent)
    , m_playback(playback)
    , m_settings(settings) {
    if (auto* app = QGuiApplication::instance()) {
        app->installNativeEventFilter(this);
    }
    if (m_settings) {
        connect(m_settings, &ui::AppSettings::globalHotkeysChanged, this,
                &GlobalHotkeyBinder::syncRegistration);
    }
    syncRegistration();
}

GlobalHotkeyBinder::~GlobalHotkeyBinder() {
    unregisterAll();
    if (auto* app = QGuiApplication::instance()) {
        app->removeNativeEventFilter(this);
    }
}

void GlobalHotkeyBinder::syncRegistration() {
    const bool want = m_settings && m_settings->globalHotkeys();
    if (want && !m_registered) {
        registerAll();
    } else if (!want && m_registered) {
        unregisterAll();
    }
}

void GlobalHotkeyBinder::registerAll() {
#ifdef _WIN32
    constexpr UINT kMods = MOD_CONTROL | MOD_ALT | MOD_NOREPEAT;
    RegisterHotKey(nullptr, kPlayPause, kMods, VK_SPACE);
    RegisterHotKey(nullptr, kNextTrack, kMods, VK_RIGHT);
    RegisterHotKey(nullptr, kPrevTrack, kMods, VK_LEFT);
    RegisterHotKey(nullptr, kVolumeUp, MOD_CONTROL | MOD_ALT, VK_UP);
    RegisterHotKey(nullptr, kVolumeDown, MOD_CONTROL | MOD_ALT, VK_DOWN);
    RegisterHotKey(nullptr, kDesktopLyrics, kMods, static_cast<UINT>('L'));
#endif
    m_registered = true;
}

void GlobalHotkeyBinder::unregisterAll() {
    if (!m_registered) {
        return;
    }
#ifdef _WIN32
    UnregisterHotKey(nullptr, kPlayPause);
    UnregisterHotKey(nullptr, kNextTrack);
    UnregisterHotKey(nullptr, kPrevTrack);
    UnregisterHotKey(nullptr, kVolumeUp);
    UnregisterHotKey(nullptr, kVolumeDown);
    UnregisterHotKey(nullptr, kDesktopLyrics);
#endif
    m_registered = false;
}

bool GlobalHotkeyBinder::nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result) {
    (void)result;
#ifdef _WIN32
    if (!m_registered || eventType != "windows_generic_MSG" || message == nullptr) {
        return false;
    }
    const auto* msg = static_cast<const MSG*>(message);
    if (msg->message != WM_HOTKEY) {
        return false;
    }
    switch (static_cast<int>(msg->wParam)) {
    case kPlayPause:
        if (m_playback) {
            m_playback->togglePlay();
        }
        return true;
    case kNextTrack:
        if (m_playback) {
            m_playback->next();
        }
        return true;
    case kPrevTrack:
        if (m_playback) {
            m_playback->previous();
        }
        return true;
    case kVolumeUp:
        if (m_playback) {
            m_playback->setVolume(std::min(1.0, m_playback->volume() + 0.05));
        }
        return true;
    case kVolumeDown:
        if (m_playback) {
            m_playback->setVolume(std::max(0.0, m_playback->volume() - 0.05));
        }
        return true;
    case kDesktopLyrics:
        if (m_settings) {
            m_settings->setDesktopLyricsOpen(!m_settings->desktopLyricsOpen());
        }
        return true;
    default:
        break;
    }
#else
    (void)eventType;
    (void)message;
#endif
    return false;
}

} // namespace opus::app
