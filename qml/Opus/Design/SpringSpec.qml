// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick

/// A spring preset: response time in seconds and damping ratio (DESIGN_SYSTEM §7.2).
QtObject {
    property real response: 0.45
    property real dampingRatio: 1.0
}
