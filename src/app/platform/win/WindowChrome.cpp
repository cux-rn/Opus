// SPDX-License-Identifier: GPL-3.0-or-later
#include "../WindowChrome.h"

#include <windows.h>
#include <dwmapi.h>

#include <QtCore/QPointer>
#include <QtCore/QRect>
#include <QtCore/QTimer>
#include <QtCore/QVariant>
#include <QtGui/QWindow>

namespace opus::app::platform {

void applyWindowChrome(QWindow* window, bool dark, const QColor& caption, bool mica) {
    if (window == nullptr) {
        return;
    }
    auto* hwnd = reinterpret_cast<HWND>(window->winId());
    const BOOL useDark = dark ? TRUE : FALSE;
    // Windows 10 20H1+ and Windows 11. Failures are harmless: the default frame stays.
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &useDark, sizeof(useDark));
    // Windows 11 rounded corners & optional native DWM Mica system backdrop (Win11 22H2+, ignored on Win10).
    constexpr DWORD kDwmwaWindowCornerPreference = 33;
    constexpr DWORD kDwmwcpRound = 2;
    DwmSetWindowAttribute(hwnd, kDwmwaWindowCornerPreference, &kDwmwcpRound, sizeof(kDwmwcpRound));

    constexpr DWORD kDwmwaSystemBackdropType = 38;
    const DWORD backdrop = mica ? 2u /* DWMSBT_MAINWINDOW (Mica) */ : 1u /* DWMSBT_NONE */;
    DwmSetWindowAttribute(hwnd, kDwmwaSystemBackdropType, &backdrop, sizeof(backdrop));

    // Windows 11 caption & subtle border tinting.
    const COLORREF color = RGB(caption.red(), caption.green(), caption.blue());
    DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &color, sizeof(color));
    const COLORREF border = dark ? RGB(44, 44, 48) : RGB(222, 222, 226);
    DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &border, sizeof(border));
}

void setWindowFullScreen(QWindow* window, bool enter, bool restoreMaximized) {
    if (window == nullptr) {
        return;
    }
    auto* hwnd = reinterpret_cast<HWND>(window->winId());
    if (hwnd == nullptr) {
        if (enter) {
            window->showFullScreen();
        } else if (restoreMaximized) {
            window->showMaximized();
        } else {
            window->showNormal();
        }
        return;
    }

    auto setTransitionsDisabled = [](HWND target, bool disabled) {
        const BOOL val = disabled ? TRUE : FALSE;
        DwmSetWindowAttribute(target, DWMWA_TRANSITIONS_FORCEDISABLED, &val, sizeof(val));
    };

    if (enter) {
        // Remember the true pre-maximize normal rect so returning to Maximized later still keeps
        // the user's normal window size intact when they eventually click the Restore button.
        WINDOWPLACEMENT wp{};
        wp.length = sizeof(wp);
        if (GetWindowPlacement(hwnd, &wp) != FALSE) {
            const RECT& r = wp.rcNormalPosition;
            window->setProperty("_opusPreFsNormalRect",
                                QRect(r.left, r.top, r.right - r.left, r.bottom - r.top));
        }

        if (restoreMaximized) {
            setTransitionsDisabled(hwnd, true);
        }
        window->showFullScreen();
        if (restoreMaximized) {
            QPointer<QWindow> guard(window);
            QTimer::singleShot(80, window, [guard, setTransitionsDisabled]() {
                if (guard) {
                    setTransitionsDisabled(reinterpret_cast<HWND>(guard->winId()), false);
                }
            });
        }
        return;
    }

    if (restoreMaximized) {
        // Disable DWM window animations for this atomic state swap so Windows never plays a
        // jarring shrink-to-normal -> zoom-to-maximized bounce when exiting fullscreen.
        setTransitionsDisabled(hwnd, true);

        // First transition Qt's state to Maximized synchronously, then guarantee the native HWND
        // is zoomed in the very same call stack (before returning to the event loop / next VSync)
        // while preserving the user's saved normal-window placement.
        window->setWindowStates(Qt::WindowMaximized);
        if (IsZoomed(hwnd) == FALSE) {
            ShowWindow(hwnd, SW_SHOWMAXIMIZED);
            window->setWindowStates(Qt::WindowMaximized);
        }

        const QVariant savedVar = window->property("_opusPreFsNormalRect");
        if (savedVar.isValid()) {
            const QRect sr = savedVar.toRect();
            if (sr.width() >= 320 && sr.height() >= 240) {
                WINDOWPLACEMENT wp{};
                wp.length = sizeof(wp);
                if (GetWindowPlacement(hwnd, &wp) != FALSE) {
                    wp.showCmd = SW_SHOWMAXIMIZED;
                    wp.rcNormalPosition =
                        RECT{sr.left(), sr.top(), sr.left() + sr.width(), sr.top() + sr.height()};
                    SetWindowPlacement(hwnd, &wp);
                }
            }
        }

        QPointer<QWindow> guard(window);
        QTimer::singleShot(90, window, [guard, setTransitionsDisabled]() {
            if (guard) {
                setTransitionsDisabled(reinterpret_cast<HWND>(guard->winId()), false);
            }
        });
        return;
    }

    window->showNormal();
}

} // namespace opus::app::platform
