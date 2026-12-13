// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import Opus.Design

/// Compact Apple Music-style modal popover for adding/removing the currently playing song
/// across user playlists, with 1-click check toggles and inline "+ New Playlist" creation.
Item {
    id: root

    property bool open: false
    property string trackPath: ""
    property string trackTitle: ""
    property string trackArtist: ""
    property color accentColor: Theme.color.accent
    /// Set true when shown over the dark Now Playing / immersive stage surface.
    property bool darkSurface: false

    signal closed()

    readonly property var pal: darkSurface ? Theme.darkPalette : Theme.color

    visible: opacity > 0.01
    opacity: open ? 1.0 : 0.0
    enabled: open

    Behavior on opacity {
        NumberAnimation {
            duration: Motion.reduceMotion ? 0 : (root.open ? Motion.durationShort : Motion.durationMicro)
            easing.type: Easing.BezierSpline
            easing.bezierCurve: root.open ? Motion.easeStandard : Motion.easeExit
        }
    }

    onOpenChanged: {
        if (!open) {
            newPlaylistInput.text = "";
            newPlaylistInput.focus = false;
        }
    }

    Spring {
        id: popSpring
        spec: Motion.snappy
        target: root.open ? 1 : 0
    }

    // Dimmed click-outside dismiss scrim
    Rectangle {
        anchors.fill: parent
        color: Qt.rgba(0, 0, 0, root.darkSurface ? 0.36 : 0.28)

        MouseArea {
            anchors.fill: parent
            onClicked: root.closed()
        }
    }

    Rectangle {
        id: card
        anchors.centerIn: parent
        width: Math.min(380, Math.max(280, root.width - 2 * Theme.spacing.s24))
        height: Math.min(460, contentCol.implicitHeight + 2 * Theme.spacing.s16)
        radius: Theme.radius.r16
        color: root.pal.surfaceRaised
        border.width: 1
        border.color: root.pal.separator
        transformOrigin: Item.Center
        scale: Motion.reduceMotion ? 1.0 : (0.94 + popSpring.value * 0.06)
        transform: Translate { y: Motion.reduceMotion ? 0 : (1.0 - popSpring.value) * 10 }

        // Swallow clicks inside the card
        MouseArea {
            anchors.fill: parent
        }

        Column {
            id: contentCol
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: Theme.spacing.s16
            spacing: Theme.spacing.s12

            // Header: title + active track summary + close button
            Item {
                width: parent.width
                height: headerTextCol.implicitHeight

                Column {
                    id: headerTextCol
                    anchors.left: parent.left
                    anchors.right: closeBtn.left
                    anchors.rightMargin: Theme.spacing.s8
                    spacing: 2

                    Label {
                        width: parent.width
                        text: qsTr("Add to Playlist")
                        textStyle: Theme.typography.headline
                        color: root.pal.labelPrimary
                    }

                    Label {
                        visible: root.trackTitle !== ""
                        width: parent.width
                        text: root.trackArtist !== ""
                            ? (root.trackTitle + " — " + root.trackArtist)
                            : root.trackTitle
                        textStyle: Theme.typography.caption
                        color: root.pal.labelSecondary
                        elide: Text.ElideRight
                    }
                }

                IconButton {
                    id: closeBtn
                    anchors.right: parent.right
                    anchors.top: parent.top
                    width: 26
                    height: 26
                    iconSize: 14
                    iconName: "close"
                    iconColor: root.pal.labelSecondary
                    hoverColor: root.pal.fillHover
                    accessibleName: qsTr("Close")
                    onClicked: root.closed()
                }
            }

            Rectangle {
                width: parent.width
                height: 1
                color: root.pal.separator
            }

            // Empty playlist hint
            Label {
                visible: UserLibrary.playlists.length === 0
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                topPadding: Theme.spacing.s12
                bottomPadding: Theme.spacing.s12
                text: qsTr("No playlists yet. Create one below.")
                textStyle: Theme.typography.caption
                color: root.pal.labelTertiary
            }

            // Scrollable list of user playlists with 1-click toggle checkmarks
            Flickable {
                visible: UserLibrary.playlists.length > 0
                width: parent.width
                height: Math.min(240, playlistListCol.implicitHeight)
                contentWidth: width
                contentHeight: playlistListCol.implicitHeight
                flickableDirection: Flickable.VerticalFlick
                clip: true

                Column {
                    id: playlistListCol
                    width: parent.width
                    spacing: Theme.spacing.s4

                    Repeater {
                        model: UserLibrary.playlists

                        delegate: Rectangle {
                            id: plRow
                            required property var modelData
                            readonly property string plId: String(modelData.id ?? "")
                            readonly property string plName: String(modelData.name ?? "")
                            readonly property int plCount: Number(modelData.count ?? 0)
                            readonly property bool contained: root.trackPath !== ""
                                && UserLibrary.revision >= 0
                                && UserLibrary.playlistContainsTrack(plId, root.trackPath)

                            width: playlistListCol.width
                            height: 38
                            radius: Theme.radius.r8
                            color: contained
                                ? Qt.rgba(root.accentColor.r, root.accentColor.g, root.accentColor.b, 0.16)
                                : plRowArea.containsMouse ? root.pal.fillHover : "transparent"

                            Row {
                                anchors.left: parent.left
                                anchors.leftMargin: Theme.spacing.s8
                                anchors.right: plBadge.left
                                anchors.rightMargin: Theme.spacing.s8
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s8

                                Icon {
                                    anchors.verticalCenter: parent.verticalCenter
                                    name: "playlist"
                                    size: 16
                                    color: plRow.contained ? root.accentColor : root.pal.labelSecondary
                                }

                                Label {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: Math.max(40, parent.width - 24 - plCountLbl.implicitWidth - Theme.spacing.s8)
                                    text: plRow.plName
                                    textStyle: plRow.contained ? Theme.typography.headline : Theme.typography.body
                                    color: plRow.contained ? root.accentColor : root.pal.labelPrimary
                                    elide: Text.ElideRight
                                }

                                Label {
                                    id: plCountLbl
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: String(plRow.plCount)
                                    textStyle: Theme.typography.caption
                                    tabularNumbers: true
                                    color: root.pal.labelTertiary
                                }
                            }

                            Rectangle {
                                id: plBadge
                                anchors.right: parent.right
                                anchors.rightMargin: Theme.spacing.s8
                                anchors.verticalCenter: parent.verticalCenter
                                width: plBadgeRow.implicitWidth + 14
                                height: 22
                                radius: 11
                                color: plRow.contained
                                    ? Qt.rgba(root.accentColor.r, root.accentColor.g, root.accentColor.b, 0.24)
                                    : root.pal.surfaceSunken

                                // Icons, not "✓"/"+" characters: the CJK faces lack "✓" (DESIGN_SYSTEM §3.1).
                                Row {
                                    id: plBadgeRow
                                    anchors.centerIn: parent
                                    spacing: Theme.spacing.s4

                                    Icon {
                                        anchors.verticalCenter: parent.verticalCenter
                                        name: plRow.contained ? "check" : "plus"
                                        size: 12
                                        color: plRow.contained ? root.accentColor : root.pal.labelSecondary
                                    }
                                    Label {
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: plRow.contained ? qsTr("Added") : qsTr("Add")
                                        textStyle: Theme.typography.captionStrong
                                        color: plRow.contained ? root.accentColor : root.pal.labelSecondary
                                    }
                                }
                            }

                            MouseArea {
                                id: plRowArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    if (root.trackPath === "")
                                        return;
                                    if (plRow.contained) {
                                        UserLibrary.removeTrackFromPlaylist(plRow.plId, root.trackPath);
                                    } else {
                                        UserLibrary.addTrackToPlaylist(plRow.plId, root.trackPath);
                                    }
                                }
                            }
                        }
                    }
                }
            }

            Rectangle {
                width: parent.width
                height: 1
                color: root.pal.separator
            }

            // Inline "+ New Playlist" creator (creates playlist and immediately adds this song!)
            Row {
                width: parent.width
                spacing: Theme.spacing.s8

                Rectangle {
                    width: parent.width - createPlBtn.width - Theme.spacing.s8
                    height: 32
                    radius: Theme.radius.r8
                    color: root.pal.surfaceSunken
                    border.width: newPlaylistInput.activeFocus ? 1 : 0
                    border.color: root.accentColor

                    TextInput {
                        id: newPlaylistInput
                        anchors.fill: parent
                        anchors.leftMargin: Theme.spacing.s12
                        anchors.rightMargin: Theme.spacing.s12
                        verticalAlignment: TextInput.AlignVCenter
                        font.family: Theme.fontFamily
                        font.pixelSize: 13
                        color: root.pal.labelPrimary
                        selectionColor: root.accentColor
                        clip: true

                        Label {
                            anchors.fill: parent
                            verticalAlignment: Text.AlignVCenter
                            visible: newPlaylistInput.text === "" && !newPlaylistInput.activeFocus
                            text: qsTr("New playlist name…")
                            textStyle: Theme.typography.caption
                            color: root.pal.labelTertiary
                        }

                        onAccepted: createPlBtn.commitCreate()
                    }
                }

                Rectangle {
                    id: createPlBtn
                    readonly property bool canCreate: newPlaylistInput.text.trim() !== "" && root.trackPath !== ""
                    width: Math.max(76, createPlLbl.implicitWidth + 20)
                    height: 32
                    radius: Theme.radius.r8
                    opacity: canCreate ? 1.0 : 0.45
                    color: canCreate
                        ? (createPlArea.containsMouse
                            ? Qt.rgba(root.accentColor.r, root.accentColor.g, root.accentColor.b, 0.32)
                            : Qt.rgba(root.accentColor.r, root.accentColor.g, root.accentColor.b, 0.22))
                        : root.pal.surfaceSunken

                    function commitCreate(): void {
                        const nm = newPlaylistInput.text.trim();
                        if (nm === "" || root.trackPath === "")
                            return;
                        UserLibrary.createPlaylist(nm, [root.trackPath]);
                        newPlaylistInput.text = "";
                    }

                    Label {
                        id: createPlLbl
                        anchors.centerIn: parent
                        text: qsTr("Create")
                        textStyle: Theme.typography.captionStrong
                        color: createPlBtn.canCreate ? root.accentColor : root.pal.labelSecondary
                    }

                    MouseArea {
                        id: createPlArea
                        anchors.fill: parent
                        enabled: createPlBtn.canCreate
                        hoverEnabled: true
                        cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                        onClicked: createPlBtn.commitCreate()
                    }
                }
            }
        }
    }
}
