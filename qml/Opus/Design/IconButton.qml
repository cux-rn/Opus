// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick

/// Round icon-only button (DESIGN_SYSTEM §10). Always give it an `accessibleName`.
Item {
    id: control

    required property string iconName
    required property string accessibleName
    /// Hover tooltip text; defaults to `accessibleName`. Set to "" to disable the tooltip.
    property string tooltipText: accessibleName
    property real iconSize: 20
    property color iconColor: Theme.color.labelPrimary
    property color hoverColor: Theme.color.fillHover
    property bool highlighted: false
    readonly property bool hovered: area.containsMouse
    readonly property bool pressed: area.pressed

    signal clicked()

    implicitWidth: 36
    implicitHeight: 36
    activeFocusOnTab: enabled
    opacity: enabled ? 1 : 0.4

    Accessible.role: Accessible.Button
    Accessible.name: control.accessibleName
    Accessible.onPressAction: control.clicked()
    Keys.onSpacePressed: control.clicked()
    Keys.onReturnPressed: control.clicked()

    Spring {
        id: press
        spec: Motion.snappy
        target: control.pressed ? 0.92 : 1
    }

    Rectangle {
        anchors.fill: parent
        radius: width / 2
        scale: press.value
        color: control.hovered ? control.hoverColor : "transparent"

        Behavior on color {
            ColorAnimation { duration: Motion.durationMicro; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
        }

        Icon {
            anchors.centerIn: parent
            name: control.iconName
            size: control.iconSize
            color: control.highlighted ? Theme.color.accent : control.iconColor

            Behavior on color {
                ColorAnimation { duration: Motion.reduceMotion ? 0 : Motion.durationMicro; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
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
        onClicked: control.clicked()
    }

    Tooltip {
        target: control
        text: control.tooltipText
        hovered: control.hovered
        suppressed: control.pressed
    }
}
