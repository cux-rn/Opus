// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick

/// Heart toggle button with the DESIGN_SYSTEM §7.4 bouncy bounce (1 -> 1.25 -> 1, no particles).
Item {
    id: control

    property bool loved: false
    property real iconSize: 18
    property color iconColor: Theme.color.labelSecondary
    property color hoverColor: Theme.color.fillHover
    property string accessibleName: loved ? qsTr("Unlove") : qsTr("Love")
    /// Hover tooltip text; defaults to `accessibleName`. Set to "" to disable the tooltip.
    property string tooltipText: accessibleName
    readonly property bool hovered: area.containsMouse

    signal toggled()

    implicitWidth: 32
    implicitHeight: 32
    activeFocusOnTab: enabled
    opacity: enabled ? 1 : 0.4

    Accessible.role: Accessible.Button
    Accessible.name: control.accessibleName
    Accessible.checked: control.loved
    Accessible.onPressAction: control.trigger()
    Keys.onSpacePressed: control.trigger()
    Keys.onReturnPressed: control.trigger()

    function trigger() {
        if (!control.loved && !Motion.reduceMotion) {
            bounce.snap(1.25);
            bounce.target = 1.0;
        }
        control.toggled();
    }

    Spring {
        id: bounce
        spec: Motion.bouncy
        target: 1.0
    }

    Spring {
        id: pressScale
        spec: Motion.snappy
        target: area.pressed ? 0.90 : 1.0
    }

    Rectangle {
        anchors.fill: parent
        radius: width / 2
        scale: pressScale.value
        color: control.hovered ? control.hoverColor : "transparent"

        Behavior on color {
            ColorAnimation {
                duration: Motion.reduceMotion ? 0 : Motion.durationMicro
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Motion.easeStandard
            }
        }

        Icon {
            anchors.centerIn: parent
            name: control.loved ? "heartFilled" : "heart"
            size: control.iconSize
            scale: bounce.value
            color: control.loved ? Theme.color.accent : control.iconColor

            Behavior on color {
                ColorAnimation {
                    duration: Motion.reduceMotion ? 0 : Motion.durationMicro
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: Motion.easeStandard
                }
            }
        }
    }

    FocusRing {
        control: control
        controlRadius: control.width / 2
    }

    MouseArea {
        id: area
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: control.trigger()
    }

    Tooltip {
        target: control
        text: control.tooltipText
        hovered: control.hovered
        suppressed: area.pressed
    }
}
