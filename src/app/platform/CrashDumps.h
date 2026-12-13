// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtCore/QString>

namespace opus::app::platform {

/// When Opus crashes, writes a minidump (`<directory>/opus-<date>-<time>.dmp`) for the bug report,
/// then lets the system's error reporting run as usual. Keeps the newest five dumps.
/// No-op on platforms without an implementation.
/// [thread: ui, once at startup]
void installCrashDumps(const QString& directory);

} // namespace opus::app::platform
