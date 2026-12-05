// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick

/// Keyboard focus indicator: a 2 px accent ring, 2 px outside the control (DESIGN_SYSTEM §7.4).
/// Shown only when focus arrived from the keyboard, never after a mouse click.
Rectangle {
    id: ring

    required property Item control
    property real controlRadius: Theme.radius.r8

    anchors.fill: parent
    anchors.margins: -4
    radius: controlRadius + 4
    color: "transparent"
    border.width: 2
    border.color: Theme.color.accent
    opacity: (control.activeFocus && InputModality.keyboard) ? 1 : 0
    visible: opacity > 0.01

    Behavior on opacity {
        NumberAnimation {
            duration: Motion.reduceMotion ? 0 : Motion.durationShort
            easing.type: Easing.BezierSpline
            easing.bezierCurve: Motion.easeStandard
        }
    }
}
