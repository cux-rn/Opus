// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick

/// Single-line search input with a leading magnifier and a placeholder.
Rectangle {
    id: field

    property alias text: input.text
    property string placeholder

    signal accepted()

    implicitWidth: 220
    implicitHeight: 32
    radius: Theme.radius.r8
    color: Theme.color.surfaceSunken
    border.width: input.activeFocus ? 2 : 0
    border.color: Theme.color.accent

    Accessible.role: Accessible.EditableText
    Accessible.name: field.placeholder

    Icon {
        id: glass
        anchors.left: parent.left
        anchors.leftMargin: Theme.spacing.s12
        anchors.verticalCenter: parent.verticalCenter
        name: "search"
        size: 16
        color: Theme.color.labelSecondary
    }

    TextInput {
        id: input
        anchors.left: glass.right
        anchors.leftMargin: Theme.spacing.s8
        anchors.right: parent.right
        anchors.rightMargin: Theme.spacing.s8
        anchors.verticalCenter: parent.verticalCenter
        color: Theme.color.labelPrimary
        selectionColor: Theme.color.fillSelected
        selectedTextColor: Theme.color.labelPrimary
        font.family: Theme.fontFamily
        font.pixelSize: Theme.typography.callout.size
        clip: true
        activeFocusOnTab: true
        onAccepted: field.accepted()
    }

    Label {
        anchors.fill: input
        verticalAlignment: Text.AlignVCenter
        visible: input.text.length === 0
        text: field.placeholder
        textStyle: Theme.typography.callout
        color: Theme.color.labelSecondary
    }
}
