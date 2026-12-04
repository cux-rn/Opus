// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick

/// The four frosted materials, resolved for the current appearance (DESIGN_SYSTEM §5.1).
QtObject {
    id: materials
    property bool dark: false

    readonly property MaterialSpec thin: MaterialSpec {
        blur: 24
        saturation: 0.25
        tint: materials.dark ? Qt.rgba(28 / 255, 28 / 255, 30 / 255, 0.45) : Qt.rgba(1, 1, 1, 0.50)
    }
    readonly property MaterialSpec regular: MaterialSpec {
        blur: 40
        saturation: 0.35
        tint: materials.dark ? Qt.rgba(28 / 255, 28 / 255, 30 / 255, 0.60) : Qt.rgba(1, 1, 1, 0.68)
    }
    readonly property MaterialSpec thick: MaterialSpec {
        blur: 60
        saturation: 0.40
        tint: materials.dark ? Qt.rgba(24 / 255, 24 / 255, 26 / 255, 0.75) : Qt.rgba(250 / 255, 250 / 255, 252 / 255, 0.82)
    }
    readonly property MaterialSpec chrome: MaterialSpec {
        blur: 30
        saturation: 0.30
        tint: materials.dark ? Qt.rgba(22 / 255, 22 / 255, 24 / 255, 0.70) : Qt.rgba(246 / 255, 246 / 255, 248 / 255, 0.75)
    }
}
