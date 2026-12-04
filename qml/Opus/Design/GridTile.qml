// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick

/// A cover in a grid (DESIGN_SYSTEM §8.3): square artwork (round for artists), title (`headline`)
/// and subtitle (`callout`). Hover lifts the cover 2 px (smooth), press scales it to 0.96 (snappy).
Item {
    id: tile

    property url artwork
    property string title
    property string titleFont
    property string subtitle
    property string subtitleFont
    /// Round artwork, for artists.
    property bool round: false
    /// Show a floating Play button on hover (Albums / Artists grids).
    property bool showPlayButton: false
    property bool selected: false
    readonly property bool hovered: area.containsMouse || (showPlayButton && playArea.containsMouse)

    signal clicked()
    signal playClicked()

    implicitWidth: 180
    implicitHeight: art.height + Theme.spacing.s8 + names.implicitHeight

    activeFocusOnTab: true
    Accessible.role: Accessible.Button
    Accessible.name: tile.subtitle === "" ? tile.title : tile.title + ", " + tile.subtitle
    Accessible.onPressAction: tile.clicked()
    Keys.onReturnPressed: tile.clicked()
    Keys.onSpacePressed: tile.clicked()

    Spring {
        id: lift
        spec: Motion.smooth
        target: tile.hovered ? -2 : 0
    }
    Spring {
        id: press
        spec: Motion.snappy
        target: area.pressed ? 0.96 : 1
    }

    // Soft ambient elevation shadow on hover (DESIGN_SYSTEM §8.3)
    Rectangle {
        anchors.fill: art
        anchors.topMargin: Theme.spacing.s8
        radius: art.radius
        color: Theme.color.shadow
        opacity: tile.hovered ? 0.34 : 0.0
        scale: 0.94

        Behavior on opacity {
            NumberAnimation { duration: Motion.durationMicro; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
        }
    }

    Artwork {
        id: art
        width: tile.width
        height: tile.width
        y: lift.value
        scale: press.value
        radius: tile.round ? tile.width / 2 : Theme.radius.r12
        placeholderIcon: tile.round ? "artist" : "album"
        source: tile.artwork
    }

    // Keyboard selection / focus outline
    Rectangle {
        visible: tile.selected
        anchors.fill: art
        anchors.margins: -3
        radius: art.radius + 3
        color: "transparent"
        border.width: 2
        border.color: Theme.color.accent
    }

    FocusRing {
        anchors.fill: art
        control: tile
        controlRadius: art.radius
    }

    Column {
        id: names
        anchors.top: art.bottom
        anchors.topMargin: Theme.spacing.s8
        width: tile.width

        Label {
            width: parent.width
            horizontalAlignment: tile.round ? Text.AlignHCenter : Text.AlignLeft
            text: tile.title
            family: tile.titleFont
            textStyle: Theme.typography.headline
        }
        Label {
            width: parent.width
            visible: tile.subtitle !== ""
            horizontalAlignment: tile.round ? Text.AlignHCenter : Text.AlignLeft
            text: tile.subtitle
            family: tile.subtitleFont
            textStyle: Theme.typography.callout
            color: Theme.color.labelSecondary
        }
    }

    MouseArea {
        id: area
        anchors.fill: art
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: tile.clicked()
    }

    // Floating quick-play button on hover
    Rectangle {
        id: playFab
        visible: tile.showPlayButton
        z: 2
        width: 40
        height: 40
        radius: 20
        anchors.right: tile.round ? undefined : art.right
        anchors.bottom: tile.round ? undefined : art.bottom
        anchors.rightMargin: Theme.spacing.s12
        anchors.bottomMargin: Theme.spacing.s12
        anchors.centerIn: tile.round ? art : undefined
        color: playArea.containsMouse ? Theme.color.accentFillHover : Theme.color.accentFill
        opacity: tile.hovered ? 1.0 : 0.0
        scale: playArea.pressed ? 0.92 : (tile.hovered ? 1.0 : 0.86)

        Behavior on opacity {
            NumberAnimation { duration: Motion.durationMicro; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
        }
        Behavior on scale {
            NumberAnimation { duration: Motion.durationMicro; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
        }

        Icon {
            anchors.centerIn: parent
            anchors.horizontalCenterOffset: 1
            name: "play"
            size: 18
            color: Theme.darkPalette.labelPrimary
        }

        MouseArea {
            id: playArea
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: tile.playClicked()
        }
    }
}
