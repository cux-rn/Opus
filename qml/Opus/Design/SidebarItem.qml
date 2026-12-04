// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick

/// A navigation row in the sidebar: accent icon, title and an optional count badge.
Item {
    id: item

    required property string iconName
    required property string title
    property bool selected: false
    property bool compact: false
    property int badge: 0

    signal clicked()

    implicitWidth: compact ? 40 : 220
    implicitHeight: compact ? 36 : 32
    activeFocusOnTab: true

    Accessible.role: Accessible.ListItem
    Accessible.name: item.title
    Accessible.selected: item.selected
    Accessible.onPressAction: item.clicked()
    Keys.onSpacePressed: item.clicked()
    Keys.onReturnPressed: item.clicked()

    Spring {
        id: press
        spec: Motion.interactive
        target: area.pressed ? 0.975 : 1.0
    }

    Item {
        anchors.fill: parent
        scale: press.value

        Rectangle {
            anchors.fill: parent
            radius: Theme.radius.r8
            color: item.selected ? Theme.color.fillPressed : area.containsMouse ? Theme.color.fillHover : "transparent"

            Behavior on color {
                ColorAnimation { duration: Motion.reduceMotion ? 0 : Motion.durationMicro; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
            }
        }

        Icon {
            id: glyph
            x: item.compact ? Math.round((parent.width - width) / 2) : Theme.spacing.s12
            anchors.verticalCenter: parent.verticalCenter
            name: item.iconName
            size: 18
            color: Theme.color.accent
        }

        Label {
            visible: !item.compact
            anchors.left: glyph.right
            anchors.leftMargin: Theme.spacing.s12
            anchors.right: count.visible ? count.left : parent.right
            anchors.rightMargin: Theme.spacing.s8
            anchors.verticalCenter: parent.verticalCenter
            text: item.title
            textStyle: item.selected ? Theme.typography.calloutStrong : Theme.typography.callout
        }

        Rectangle {
            id: count
            anchors.right: parent.right
            anchors.rightMargin: Theme.spacing.s8
            anchors.verticalCenter: parent.verticalCenter
            visible: !item.compact && item.badge > 0
            width: Math.max(20, countLabel.implicitWidth + Theme.spacing.s12)
            height: 18
            radius: height / 2
            color: Theme.color.accentFill

            Label {
                id: countLabel
                anchors.centerIn: parent
                text: item.badge
                textStyle: Theme.typography.captionStrong
                tabularNumbers: true
                color: Theme.color.onAccentFill
            }
        }
    }

    FocusRing {
        control: item
        controlRadius: Theme.radius.r8
    }

    MouseArea {
        id: area
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: item.clicked()
    }

    Tooltip {
        target: item
        text: item.compact ? item.title : ""
        hovered: area.containsMouse
        suppressed: area.pressed
        preferredSide: "right"
    }
}
