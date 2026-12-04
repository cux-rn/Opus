// SPDX-License-Identifier: GPL-3.0-or-later
#include "GamepadController.h"

#include "AppSettings.h"
#include "PlaybackController.h"

#include <QtQuick/QQuickWindow>

#include <algorithm>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace opus::ui {

namespace {

constexpr int kActivePollMs = 50;
constexpr int kIdlePollMs = 500;

#ifdef _WIN32
struct XInputGamepadData {
    std::uint16_t wButtons;
    std::uint8_t bLeftTrigger;
    std::uint8_t bRightTrigger;
    std::int16_t sThumbLX;
    std::int16_t sThumbLY;
    std::int16_t sThumbRX;
    std::int16_t sThumbRY;
};

struct XInputStateData {
    std::uint32_t dwPacketNumber;
    XInputGamepadData gamepad;
};

using XInputGetStateFn = DWORD(WINAPI*)(DWORD dwUserIndex, XInputStateData* pState);
#endif

} // namespace

GamepadController::GamepadController(QQuickWindow* window, PlaybackController* playback,
                                     AppSettings* settings, QObject* parent)
    : QObject(parent)
    , m_window(window)
    , m_playback(playback)
    , m_settings(settings) {
#ifdef _WIN32
    HMODULE mod = LoadLibraryW(L"xinput1_4.dll");
    if (mod == nullptr) {
        mod = LoadLibraryW(L"xinput9_1_0.dll");
    }
    if (mod != nullptr) {
        m_xinputModule = mod;
        m_xinputGetState = reinterpret_cast<void*>(GetProcAddress(mod, "XInputGetState"));
    }
#endif
    connect(&m_timer, &QTimer::timeout, this, &GamepadController::poll);
    if (m_settings) {
        connect(m_settings, &AppSettings::gamepadControlChanged, this, &GamepadController::syncEnabled);
    }
    syncEnabled();
}

GamepadController::~GamepadController() {
    m_timer.stop();
#ifdef _WIN32
    if (m_xinputModule != nullptr) {
        FreeLibrary(static_cast<HMODULE>(m_xinputModule));
        m_xinputModule = nullptr;
        m_xinputGetState = nullptr;
    }
#endif
}

std::vector<GamepadAction> GamepadController::decodeActions(std::uint16_t prevButtons,
                                                            std::uint16_t currButtons) {
    const std::uint16_t pressed = static_cast<std::uint16_t>(currButtons & ~prevButtons);
    std::vector<GamepadAction> actions;
    if (pressed == 0u) {
        return actions;
    }
    if ((pressed & (kButtonA | kStart)) != 0u) {
        actions.push_back(GamepadAction::PlayPause);
    }
    if ((pressed & kLeftShoulder) != 0u) {
        actions.push_back(GamepadAction::Previous);
    }
    if ((pressed & kRightShoulder) != 0u) {
        actions.push_back(GamepadAction::Next);
    }
    if ((pressed & kDpadUp) != 0u) {
        actions.push_back(GamepadAction::VolumeUp);
    }
    if ((pressed & kDpadDown) != 0u) {
        actions.push_back(GamepadAction::VolumeDown);
    }
    if ((pressed & kDpadRight) != 0u) {
        actions.push_back(GamepadAction::SeekForward);
    }
    if ((pressed & kDpadLeft) != 0u) {
        actions.push_back(GamepadAction::SeekBackward);
    }
    if ((pressed & kButtonX) != 0u) {
        actions.push_back(GamepadAction::ToggleMute);
    }
    if ((pressed & kButtonY) != 0u) {
        actions.push_back(GamepadAction::ToggleNowPlaying);
    }
    return actions;
}

void GamepadController::syncEnabled() {
    const bool enabled =
        (m_settings == nullptr || m_settings->gamepadControl()) && m_xinputGetState != nullptr;
    if (!enabled) {
        m_timer.stop();
        m_prevButtons.fill(0u);
        m_connected.fill(false);
        return;
    }
    m_timer.start(kIdlePollMs);
}

void GamepadController::poll() {
#ifdef _WIN32
    auto fn = reinterpret_cast<XInputGetStateFn>(m_xinputGetState);
    if (fn == nullptr) {
        return;
    }
    bool anyConnected = false;
    for (DWORD i = 0; i < 4; ++i) {
        XInputStateData state{};
        const DWORD rc = fn(i, &state);
        if (rc == ERROR_SUCCESS) {
            anyConnected = true;
            const std::uint16_t buttons = state.gamepad.wButtons;
            if (m_connected[i]) {
                for (const GamepadAction action : decodeActions(m_prevButtons[i], buttons)) {
                    dispatch(action);
                }
            }
            m_prevButtons[i] = buttons;
            m_connected[i] = true;
        } else {
            m_prevButtons[i] = 0u;
            m_connected[i] = false;
        }
    }
    const int wantedMs = anyConnected ? kActivePollMs : kIdlePollMs;
    if (m_timer.interval() != wantedMs) {
        m_timer.setInterval(wantedMs);
    }
#endif
}

void GamepadController::dispatch(GamepadAction action) {
    if (!m_playback) {
        return;
    }
    switch (action) {
    case GamepadAction::PlayPause:
        if (m_playback->hasTrack()) {
            m_playback->togglePlay();
        }
        break;
    case GamepadAction::Previous:
        if (m_playback->hasTrack()) {
            m_playback->previous();
        }
        break;
    case GamepadAction::Next:
        if (m_playback->hasTrack()) {
            m_playback->next();
        }
        break;
    case GamepadAction::VolumeUp:
        m_playback->setVolume(std::min(1.0, m_playback->volume() + 0.05));
        break;
    case GamepadAction::VolumeDown:
        m_playback->setVolume(std::max(0.0, m_playback->volume() - 0.05));
        break;
    case GamepadAction::SeekForward:
        if (m_playback->hasTrack() && m_playback->duration() > 0.0) {
            m_playback->seek(std::min(m_playback->duration(), m_playback->position() + 5.0));
        }
        break;
    case GamepadAction::SeekBackward:
        if (m_playback->hasTrack() && m_playback->duration() > 0.0) {
            m_playback->seek(std::max(0.0, m_playback->position() - 5.0));
        }
        break;
    case GamepadAction::ToggleMute:
        if (m_playback->volume() > 0.0) {
            m_lastMuteVolume = m_playback->volume();
            m_playback->setVolume(0.0);
        } else {
            m_playback->setVolume(m_lastMuteVolume > 0.0 ? m_lastMuteVolume : 0.8);
        }
        break;
    case GamepadAction::ToggleNowPlaying:
        if (m_window && m_playback->hasTrack()) {
            const bool cur = m_window->property("nowPlayingOpen").toBool();
            m_window->setProperty("nowPlayingOpen", !cur);
        }
        break;
    }
}

} // namespace opus::ui
