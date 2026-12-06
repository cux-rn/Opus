// SPDX-License-Identifier: GPL-3.0-or-later
#include "../SystemTray.h"

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cwchar>

namespace opus::app::platform {

namespace {

constexpr UINT kTrayCallbackMsg = WM_APP + 101;
constexpr UINT kTrayIconId = 1;
constexpr UINT kCmdShowHide = 1001;
constexpr UINT kCmdPlayPause = 1002;
constexpr UINT kCmdPrevious = 1003;
constexpr UINT kCmdNext = 1004;
constexpr UINT kCmdDesktopLyrics = 1005;
constexpr UINT kCmdQuit = 1006;

class WinSystemTray final : public SystemTray {
public:
    explicit WinSystemTray(SystemTrayCallbacks callbacks)
        : m_callbacks(std::move(callbacks)) {
        HINSTANCE hInst = GetModuleHandleW(nullptr);
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = &WinSystemTray::wndProc;
        wc.hInstance = hInst;
        wc.lpszClassName = L"OpusSystemTrayHost";
        RegisterClassExW(&wc);

        m_hwnd = CreateWindowExW(0, wc.lpszClassName, L"OpusTray", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                                 hInst, this);
        if (m_hwnd == nullptr) {
            return;
        }

        m_icon = LoadIconW(hInst, L"IDI_ICON1");
        if (m_icon == nullptr) {
            m_icon = LoadIconW(nullptr, IDI_APPLICATION);
        }

        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = m_hwnd;
        nid.uID = kTrayIconId;
        nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        nid.uCallbackMessage = kTrayCallbackMsg;
        nid.hIcon = m_icon;
        std::copy_n(L"Opus", 5, nid.szTip);
        m_added = Shell_NotifyIconW(NIM_ADD, &nid) != FALSE;
    }

    ~WinSystemTray() override {
        if (m_added && m_hwnd != nullptr) {
            NOTIFYICONDATAW nid{};
            nid.cbSize = sizeof(nid);
            nid.hWnd = m_hwnd;
            nid.uID = kTrayIconId;
            Shell_NotifyIconW(NIM_DELETE, &nid);
        }
        if (m_hwnd != nullptr) {
            DestroyWindow(m_hwnd);
            m_hwnd = nullptr;
        }
    }

    void setTooltip(const QString& text) override {
        if (!m_added || m_hwnd == nullptr) {
            return;
        }
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = m_hwnd;
        nid.uID = kTrayIconId;
        nid.uFlags = NIF_TIP;
        const std::wstring wide = text.toStdWString();
        const std::size_t n = std::min(wide.size(), static_cast<std::size_t>(ARRAYSIZE(nid.szTip) - 1));
        std::copy_n(wide.data(), n, nid.szTip);
        nid.szTip[n] = L'\0';
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    }

    void setLabels(const SystemTrayLabels& labels) override { m_labels = labels; }

private:
    void showContextMenu() {
        HMENU menu = CreatePopupMenu();
        if (menu == nullptr) {
            return;
        }
        auto append = [menu](UINT id, const QString& label, const wchar_t* fallback) {
            const std::wstring w = label.isEmpty() ? std::wstring(fallback) : label.toStdWString();
            AppendMenuW(menu, MF_STRING, id, w.c_str());
        };
        append(kCmdShowHide, m_labels.showWindow, L"Show Opus");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        append(kCmdPlayPause, m_labels.playPause, L"Play / Pause");
        append(kCmdPrevious, m_labels.previous, L"Previous");
        append(kCmdNext, m_labels.next, L"Next");
        append(kCmdDesktopLyrics, m_labels.desktopLyrics, L"Desktop Lyrics");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        append(kCmdQuit, m_labels.quit, L"Quit");
        SetMenuDefaultItem(menu, kCmdShowHide, FALSE);

        POINT pt{};
        GetCursorPos(&pt);
        SetForegroundWindow(m_hwnd);
        TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_LEFTALIGN, pt.x, pt.y, m_hwnd,
                         nullptr);
        PostMessageW(m_hwnd, WM_NULL, 0, 0);
        DestroyMenu(menu);
    }

    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        WinSystemTray* self = nullptr;
        if (msg == WM_NCCREATE) {
            const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            self = static_cast<WinSystemTray*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<WinSystemTray*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }

        if (self != nullptr) {
            if (msg == kTrayCallbackMsg) {
                const UINT event = LOWORD(lParam);
                if (event == WM_LBUTTONUP || event == WM_LBUTTONDBLCLK) {
                    if (self->m_callbacks.onShowHide) {
                        self->m_callbacks.onShowHide();
                    }
                    return 0;
                }
                if (event == WM_RBUTTONUP || event == WM_CONTEXTMENU) {
                    const ULONGLONG now = GetTickCount64();
                    if (now - self->m_lastContextMenuMs < 150) {
                        return 0;
                    }
                    self->m_lastContextMenuMs = now;
                    if (self->m_callbacks.onContextMenuRequested) {
                        // Claim foreground permission while Windows is dispatching the tray click
                        // so the Qt QML tray popup is never blocked by Windows foreground lock.
                        SetForegroundWindow(hwnd);
                        POINT pt{};
                        GetCursorPos(&pt);
                        self->m_callbacks.onContextMenuRequested(pt.x, pt.y);
                    } else {
                        self->showContextMenu();
                    }
                    return 0;
                }
            } else if (msg == WM_COMMAND) {
                switch (LOWORD(wParam)) {
                case kCmdShowHide:
                    if (self->m_callbacks.onShowHide) {
                        self->m_callbacks.onShowHide();
                    }
                    return 0;
                case kCmdPlayPause:
                    if (self->m_callbacks.onTogglePlay) {
                        self->m_callbacks.onTogglePlay();
                    }
                    return 0;
                case kCmdPrevious:
                    if (self->m_callbacks.onPrevious) {
                        self->m_callbacks.onPrevious();
                    }
                    return 0;
                case kCmdNext:
                    if (self->m_callbacks.onNext) {
                        self->m_callbacks.onNext();
                    }
                    return 0;
                case kCmdDesktopLyrics:
                    if (self->m_callbacks.onToggleDesktopLyrics) {
                        self->m_callbacks.onToggleDesktopLyrics();
                    }
                    return 0;
                case kCmdQuit:
                    if (self->m_callbacks.onQuit) {
                        self->m_callbacks.onQuit();
                    }
                    return 0;
                default:
                    break;
                }
            }
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    SystemTrayCallbacks m_callbacks;
    SystemTrayLabels m_labels;
    HWND m_hwnd = nullptr;
    HICON m_icon = nullptr;
    bool m_added = false;
    ULONGLONG m_lastContextMenuMs = 0;
};

} // namespace

std::unique_ptr<SystemTray> SystemTray::create(SystemTrayCallbacks callbacks) {
    return std::make_unique<WinSystemTray>(std::move(callbacks));
}

} // namespace opus::app::platform
