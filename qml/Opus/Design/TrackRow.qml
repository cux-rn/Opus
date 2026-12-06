// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick

/// A song in a list (DESIGN_SYSTEM §8.3): artwork, title over artist, a detail column (album, or
/// source and mapper), a versions badge and the duration. Hover and selection tint an inset,
/// rounded background; the row never scales. The song playing now shows in the accent colour.
Item {
    id: row

    property url artwork
    property string title
    property string titleFont
    property string artist
    property string artistFont
    property string detail
    property string detailFont
    /// Speed versions folded into this song (shown as a badge when above 0).
    property int versions: 0
    property real duration: 0
    property bool current: false
    property bool selected: false
    property bool loved: false
    /// Show hover Love and Add-to-Queue actions (enabled on library pages, hidden in compact Up Next).
    property bool showActions: false
    /// Compact 40 px density mode (DESIGN_SYSTEM §8.3).
    property bool compact: false
    /// Show a subtle drag-to-reorder grip on the leading edge (user playlists).
    property bool reorderable: false
    /// True while this row is actively lifted in a drag-and-drop reorder.
    property bool dragging: false
    /// Brief accent highlight pulse after "Locate currently playing track" scrolls to this row.
    property bool locatedFlash: false
    readonly property bool hovered: area.containsMouse || (reorderable && gripArea.containsMouse)
        || (showActions && (loveButton.hovered || moreButton.hovered))

    signal clicked()
    signal activated()
    signal loveToggled()
    signal menuRequested(real x, real y)
    signal reorderStarted(real sceneY)
    signal reorderMoved(real sceneY)
    signal reorderFinished()

    implicitHeight: row.compact ? 40 : 52
    opacity: row.dragging ? 0.32 : 1.0

    Behavior on opacity {
        NumberAnimation { duration: Motion.durationMicro; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
    }

    Accessible.role: Accessible.ListItem
    Accessible.name: row.artist === "" ? row.title : row.title + ", " + row.artist
    Accessible.selected: row.selected
    Accessible.onPressAction: row.activated()

    function formatTime(seconds: real): string {
        const s = Math.floor(seconds);
        const m = Math.floor(s / 60);
        const rest = s % 60;
        return m + ":" + (rest < 10 ? "0" : "") + rest;
    }

    Rectangle {
        anchors.fill: parent
        anchors.leftMargin: Theme.spacing.s4
        anchors.rightMargin: Theme.spacing.s4
        radius: Theme.radius.r10
        color: row.locatedFlash
            ? Qt.rgba(Theme.color.accent.r, Theme.color.accent.g, Theme.color.accent.b, 0.22)
            : area.pressed ? Theme.color.fillPressed
            : row.selected ? Theme.color.fillSelected
            : row.hovered ? Theme.color.fillHover : "transparent"
        border.width: row.locatedFlash ? 1.5 : 0
        border.color: row.locatedFlash ? Theme.color.accent : "transparent"

        Behavior on color {
            ColorAnimation { duration: Motion.durationShort; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
        }
    }

    MouseArea {
        id: area
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        hoverEnabled: true
        onClicked: mouse => {
            if (mouse.button === Qt.RightButton && row.showActions) {
                row.clicked();
                row.menuRequested(mouse.x, mouse.y);
            } else {
                row.clicked();
            }
        }
        onDoubleClicked: mouse => {
            if (mouse.button === Qt.LeftButton)
                row.activated();
        }
    }

    Item {
        id: gripHandle
        visible: row.reorderable
        x: Theme.spacing.s8
        anchors.verticalCenter: parent.verticalCenter
        width: 20
        height: parent.height

        Icon {
            anchors.centerIn: parent
            name: "grip"
            size: 14
            color: gripArea.pressed ? Theme.color.accent
                : (gripArea.containsMouse || row.hovered) ? Theme.color.labelSecondary : Theme.color.labelTertiary
        }

        MouseArea {
            id: gripArea
            anchors.fill: parent
            hoverEnabled: true
            preventStealing: true
            cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
            onPressed: mouse => {
                const pt = gripArea.mapToItem(null, mouse.x, mouse.y);
                row.reorderStarted(pt.y);
            }
            onPositionChanged: mouse => {
                if (pressed) {
                    const pt = gripArea.mapToItem(null, mouse.x, mouse.y);
                    row.reorderMoved(pt.y);
                }
            }
            onReleased: row.reorderFinished()
            onCanceled: row.reorderFinished()
        }
    }

    Artwork {
        id: art
        x: row.reorderable ? Theme.spacing.s32 : Theme.spacing.s12
        anchors.verticalCenter: parent.verticalCenter
        width: row.compact ? 28 : 36
        height: row.compact ? 28 : 36
        source: row.artwork
    }

    Column {
        id: names
        anchors.left: art.right
        anchors.leftMargin: Theme.spacing.s12
        anchors.verticalCenter: parent.verticalCenter
        // With a detail column the names get 58 % of the room; without one (Up Next), all of it.
        width: Math.max(0, (row.width - art.x - art.width - trailing.width - 3 * Theme.spacing.s12) * (row.detail === "" ? 1 : 0.58))

        Label {
            width: parent.width
            text: (row.compact && row.artist !== "") ? (row.title + " · " + row.artist) : row.title
            family: row.titleFont
            textStyle: row.compact ? Theme.typography.callout : Theme.typography.body
            color: row.current ? Theme.color.accent : Theme.color.labelPrimary
        }
        Label {
            width: parent.width
            visible: !row.compact && row.artist !== ""
            text: row.artist
            family: row.artistFont
            textStyle: Theme.typography.callout
            color: Theme.color.labelSecondary
        }
    }

    Label {
        anchors.left: names.right
        anchors.leftMargin: Theme.spacing.s12
        anchors.right: trailing.left
        anchors.rightMargin: Theme.spacing.s12
        anchors.verticalCenter: parent.verticalCenter
        text: row.detail
        family: row.detailFont
        textStyle: Theme.typography.callout
        color: Theme.color.labelSecondary
    }

    Row {
        id: trailing
        anchors.right: parent.right
        anchors.rightMargin: Theme.spacing.s16
        anchors.verticalCenter: parent.verticalCenter
        spacing: Theme.spacing.s12

        Rectangle {
            anchors.verticalCenter: parent.verticalCenter
            visible: row.versions > 0
            width: badge.implicitWidth + 2 * Theme.spacing.s8
            height: badge.implicitHeight + Theme.spacing.s4
            radius: Theme.radius.r4
            color: Theme.color.surfaceSunken

            Label {
                id: badge
                anchors.centerIn: parent
                //: Badge on a song row: this many speed versions (DT/NC packs) are folded into it
                text: qsTr("+%n speed", "", row.versions)
                textStyle: Theme.typography.caption
                tabularNumbers: true
                color: Theme.color.labelSecondary
            }
        }

        LoveButton {
            id: loveButton
            anchors.verticalCenter: parent.verticalCenter
            visible: row.showActions
            opacity: (row.loved || row.hovered) ? 1.0 : 0.0
            enabled: opacity > 0.5
            loved: row.loved
            onToggled: row.loveToggled()

            Behavior on opacity {
                NumberAnimation {
                    duration: Motion.reduceMotion ? 0 : Motion.durationMicro
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: Motion.easeStandard
                }
            }
        }

        IconButton {
            id: moreButton
            anchors.verticalCenter: parent.verticalCenter
            width: 32
            height: 32
            iconSize: 16
            visible: row.showActions
            opacity: row.hovered ? 1.0 : 0.0
            enabled: opacity > 0.5
            iconName: "more"
            iconColor: Theme.color.labelSecondary
            accessibleName: qsTr("More actions")
            onClicked: {
                const pt = moreButton.mapToItem(row, moreButton.width / 2, moreButton.height);
                row.menuRequested(pt.x, pt.y);
            }

            Behavior on opacity {
                NumberAnimation {
                    duration: Motion.reduceMotion ? 0 : Motion.durationMicro
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: Motion.easeStandard
                }
            }
        }

        Item {
            anchors.verticalCenter: parent.verticalCenter
            width: 44
            height: 20

            Icon {
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                visible: row.current
                name: "volume"
                size: 16
                color: Theme.color.accent
            }
            Label {
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                visible: !row.current && row.duration > 0
                text: row.formatTime(row.duration)
                textStyle: Theme.typography.caption
                tabularNumbers: true
                color: Theme.color.labelSecondary
            }
        }
    }
}
