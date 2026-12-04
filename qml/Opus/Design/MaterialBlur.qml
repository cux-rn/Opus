// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Effects

/// Internal live blur pipeline loaded lazily by Material.qml after Frame 1 so startup does not
/// load QtQuick.Effects or compile MultiEffect shaders before the first window frame is presented.
Item {
    id: root

    property Item backdrop: null
    property rect captureRect: Qt.rect(0, 0, 0, 0)
    property real radius: 16
    property int blurMax: 48
    property real saturation: 0.3

    ShaderEffectSource {
        id: capture
        sourceItem: root.backdrop
        sourceRect: root.captureRect
        width: root.width
        height: root.height
        visible: false
        live: true
    }

    Item {
        id: mask
        anchors.fill: parent
        visible: false
        layer.enabled: true

        Rectangle {
            anchors.fill: parent
            radius: root.radius
        }
    }

    MultiEffect {
        anchors.fill: parent
        source: capture
        autoPaddingEnabled: false
        blurEnabled: true
        blur: 1
        blurMax: root.blurMax
        saturation: root.saturation
        maskEnabled: true
        maskSource: mask
    }
}
