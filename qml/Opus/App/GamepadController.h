// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QTimer>

#include <array>
#include <cstdint>
#include <vector>

class QQuickWindow;

namespace opus::ui {

class AppSettings;
class PlaybackController;

enum class GamepadAction {
    PlayPause,
    Previous,
    Next,
    VolumeUp,
    VolumeDown,
    SeekForward,
    SeekBackward,
    ToggleMute,
    ToggleNowPlaying,
};

/// Native Windows XInput gamepad controller (FEATURE_MATRIX §9).
/// Dynamically loads `xinput1_4.dll` (fallback `xinput9_1_0.dll`) with zero extra build dependencies.
/// Polls at 50 ms only when a controller is connected, backs off to 500 ms when idle, and stops
/// completely when disabled in AppSettings.
/// [thread: ui]
class GamepadController : public QObject {
    Q_OBJECT

public:
    /// XInput standard button bitmasks (matches `<xinput.h>` `XINPUT_GAMEPAD_*`).
    static constexpr std::uint16_t kDpadUp = 0x0001u;
    static constexpr std::uint16_t kDpadDown = 0x0002u;
    static constexpr std::uint16_t kDpadLeft = 0x0004u;
    static constexpr std::uint16_t kDpadRight = 0x0008u;
    static constexpr std::uint16_t kStart = 0x0010u;
    static constexpr std::uint16_t kLeftShoulder = 0x0100u;
    static constexpr std::uint16_t kRightShoulder = 0x0200u;
    static constexpr std::uint16_t kButtonA = 0x1000u;
    static constexpr std::uint16_t kButtonX = 0x4000u;
    static constexpr std::uint16_t kButtonY = 0x8000u;

    GamepadController(QQuickWindow* window, PlaybackController* playback, AppSettings* settings,
                      QObject* parent = nullptr);
    ~GamepadController() override;

    /// Pure edge-triggered decoder: returns actions triggered by newly pressed buttons
    /// (`currButtons & ~prevButtons`). Unit-testable without physical hardware.
    [[nodiscard]] static std::vector<GamepadAction> decodeActions(std::uint16_t prevButtons,
                                                                  std::uint16_t currButtons);

private:
    void syncEnabled();
    void poll();
    void dispatch(GamepadAction action);

    QPointer<QQuickWindow> m_window;
    QPointer<PlaybackController> m_playback;
    QPointer<AppSettings> m_settings;
    QTimer m_timer;
    void* m_xinputModule = nullptr;
    void* m_xinputGetState = nullptr;
    std::array<std::uint16_t, 4> m_prevButtons{};
    std::array<bool, 4> m_connected{};
    double m_lastMuteVolume = 0.8;
};

} // namespace opus::ui
