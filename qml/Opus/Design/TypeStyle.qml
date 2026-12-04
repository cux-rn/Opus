// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick

/// One row of the type scale (DESIGN_SYSTEM §3.2). Sizes are logical pixels at 100% scaling.
QtObject {
    property int size: 14
    property int lineHeight: 20
    property int weight: Font.Normal
    property real letterSpacing: 0
}
