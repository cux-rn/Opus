// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick

/// Push button (DESIGN_SYSTEM §10). `variant` is "primary", "secondary" or "plain".
Item {
    id: control

    property string text
    property string iconName
    property string variant: "secondary"
    readonly property bool hovered: area.containsMouse
    readonly property bool pressed: area.pressed
    readonly property color foreground: variant === "primary" ? Theme.color.onAccentFill
        : variant === "plain" ? Theme.color.accent : Theme.color.labelPrimary

    signal clicked()

    implicitWidth: content.implicitWidth + 2 * Theme.spacing.s16
    implicitHeight: 32
    activeFocusOnTab: enabled
    opacity: enabled ? 1 : 0.4

    Accessible.role: Accessible.Button
    Accessible.name: control.text
    Accessible.onPressAction: control.clicked()
    Keys.onSpacePressed: control.clicked()
    Keys.onReturnPressed: control.clicked()
    Keys.onEnterPressed: control.clicked()

    function surfaceColor(): color {
        if (control.variant === "primary")
            return control.hovered ? Theme.color.accentFillHover : Theme.color.accentFill;
        if (control.variant === "plain")
            return control.hovered ? Theme.color.fillHover : "transparent";
        return control.hovered ? Theme.color.fillPressed : Theme.color.surfaceSunken;
    }

    Spring {
        id: press
        spec: Motion.snappy
        target: control.pressed ? 0.96 : 1
    }

    Rectangle {
        id: surface
        anchors.fill: parent
        radius: Theme.radius.r8
        scale: press.value
        color: control.surfaceColor()

        Behavior on color {
            ColorAnimation { duration: Motion.durationMicro; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
        }

        Row {
            id: content
            anchors.centerIn: parent
            spacing: Theme.spacing.s8

            Icon {
                anchors.verticalCenter: parent.verticalCenter
                visible: control.iconName.length > 0
                name: control.iconName
                size: 16
                color: control.foreground
            }

            Label {
                anchors.verticalCenter: parent.verticalCenter
                text: control.text
                textStyle: Theme.typography.calloutStrong
                color: control.foreground
            }
        }
    }

    FocusRing {
        control: control
        controlRadius: Theme.radius.r8
    }

    MouseArea {
        id: area
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: control.clicked()
    }
}
