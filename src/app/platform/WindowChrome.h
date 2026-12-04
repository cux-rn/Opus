// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtGui/QColor>

class QWindow;

namespace opus::app::platform {

/// Makes the native title bar match the app: dark or light frame, caption tinted to `caption`,
/// and optional Windows 11 DWM Mica backdrop & rounded frame. Harmless no-op where unsupported.
/// [thread: ui]
void applyWindowChrome(QWindow* window, bool dark, const QColor& caption, bool mica = false);

/// Transitions @p window into or out of fullscreen cleanly without Windows DWM shrink-then-maximize
/// bounce when returning directly to a maximized state.
/// [thread: ui]
void setWindowFullScreen(QWindow* window, bool enter, bool restoreMaximized);

} // namespace opus::app::platform
