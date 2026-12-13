// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtCore/QString>

namespace opus::app {

/// Writes Qt's info, warning, critical and fatal messages to `<directory>/opus.log` so a user can
/// attach it to a bug report. The previous run's log is kept as `opus.prev.log`; each run writes at
/// most 4 MB. Every message still goes to the previous handler (stderr, the debugger) as well.
/// Never called on the audio real-time thread (nothing logs there, ARCHITECTURE §3).
/// [thread: any, after QCoreApplication]
void installLogFile(const QString& directory);

} // namespace opus::app
