// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import Opus.Design

/// Always-on-top compact floating mini-player (Ctrl+Shift+M). Loaded lazily on demand so it adds
/// zero cost at startup. Drag anywhere on the card to reposition; click cover art to raise Opus.
Window {
    id: mini

    readonly property color accentTint: PlaybackController.hasCoverAccent
        ? PlaybackController.coverAccent : Theme.color.accent
    readonly property bool isLoved: {
        void UserLibrary.revision;
        return PlaybackController.hasTrack && UserLibrary.isLoved(PlaybackController.currentPath);
    }
    readonly property real progress: PlaybackController.duration > 0
        ? Math.max(0, Math.min(1, PlaybackController.position / PlaybackController.duration))
        : 0
    property bool pinned: true
    property bool showVolumeHint: false
    property real idleOpacity: 1.0

    width: 468
    height: 96
    flags: Qt.FramelessWindowHint | (mini.pinned ? Qt.WindowStaysOnTopHint : 0) | Qt.Tool
    transientParent: null
    color: "transparent"
    visible: AppSettings.miniPlayerOpen
    title: qsTr("Opus Mini Player")

    function isPointOnAnyScreen(px: real, py: real): bool {
        const screens = Qt.application.screens;
        if (screens && screens.length > 0) {
            for (let i = 0; i < screens.length; ++i) {
                const s = screens[i];
                if (px >= s.virtualX - 160 && px < s.virtualX + s.width - 60
                    && py >= s.virtualY - 20 && py < s.virtualY + s.height - 32) {
                    return true;
                }
            }
            return false;
        }
        const availW = Screen.desktopAvailableWidth > 0 ? Screen.desktopAvailableWidth : 1920;
        const availH = Screen.desktopAvailableHeight > 0 ? Screen.desktopAvailableHeight : 1080;
        return px >= 0 && py >= 0 && px < availW - 80 && py < availH - 40;
    }

    function positionInitial() {
        const availW = Screen.desktopAvailableWidth > 0 ? Screen.desktopAvailableWidth : 1920;
        const availH = Screen.desktopAvailableHeight > 0 ? Screen.desktopAvailableHeight : 1080;
        const savedX = AppSettings.miniPlayerX;
        const savedY = AppSettings.miniPlayerY;
        if (savedX !== -1 && savedY !== -1 && isPointOnAnyScreen(savedX, savedY)) {
            mini.x = savedX;
            mini.y = savedY;
        } else {
            mini.x = Math.max(24, availW - mini.width - 28);
            mini.y = Math.max(24, availH - mini.height - 72);
        }
    }

    function formatTime(seconds: real): string {
        if (!(seconds > 0))
            return "0:00";
        const s = Math.floor(seconds);
        const m = Math.floor(s / 60);
        const r = s % 60;
        return m + ":" + (r < 10 ? "0" : "") + r;
    }

    Component.onCompleted: {
        positionInitial();
        AppSettings.registerWindowFramePacer(mini);
        AppSettings.detachFloatingWindow(mini);
    }
    onPinnedChanged: Qt.callLater(function() { AppSettings.detachFloatingWindow(mini); })
    onXChanged: posSaveTimer.restart()
    onYChanged: posSaveTimer.restart()

    Timer {
        id: posSaveTimer
        interval: 350
        onTriggered: AppSettings.saveMiniPlayerPosition(mini.x, mini.y)
    }
    Timer {
        id: volumeHintTimer
        interval: 1400
        onTriggered: mini.showVolumeHint = false
    }

    // Soft outer card surface with subtle border and cover-accent progress strip at the bottom.
    Rectangle {
        id: card
        anchors.fill: parent
        anchors.margins: Theme.spacing.s4
        radius: Theme.radius.r16
        color: Theme.dark ? Qt.rgba(0.12, 0.12, 0.14, 0.94) : Qt.rgba(0.98, 0.98, 0.99, 0.96)
        border.width: 1
        border.color: Theme.color.glassEdge
        opacity: cardHover.hovered ? 1.0 : mini.idleOpacity
        clip: true

        Behavior on opacity {
            NumberAnimation { duration: Motion.reduceMotion ? 0 : Motion.durationShort }
        }

        HoverHandler {
            id: cardHover
        }

        // Scroll anywhere on the mini-player card to adjust volume smoothly.
        WheelHandler {
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onWheel: event => {
                const delta = event.angleDelta.y;
                if (delta === 0)
                    return;
                const step = delta > 0 ? 0.05 : -0.05;
                PlaybackController.volume = Math.max(0.0, Math.min(1.0, PlaybackController.volume + step));
                mini.showVolumeHint = true;
                volumeHintTimer.restart();
            }
        }

        // Subtle ambient cover-color wash on the left side.
        Rectangle {
            anchors.fill: parent
            radius: card.radius
            gradient: Gradient {
                orientation: Gradient.Horizontal
                GradientStop { position: 0.0; color: Qt.rgba(mini.accentTint.r, mini.accentTint.g, mini.accentTint.b, Theme.dark ? 0.18 : 0.10) }
                GradientStop { position: 0.55; color: "transparent" }
            }
        }

        // Native OS drag surface behind interactive controls.
        MouseArea {
            anchors.fill: parent
            cursorShape: Qt.SizeAllCursor
            onPressed: mini.startSystemMove()
            onDoubleClicked: AppSettings.requestRestoreMainWindow()
        }

        Item {
            id: contentBand
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: seekTrack.top
            anchors.leftMargin: Theme.spacing.s12
            anchors.rightMargin: Theme.spacing.s12
            anchors.topMargin: Theme.spacing.s8
            anchors.bottomMargin: Theme.spacing.s2

            // Cover art: click raises the main window.
            Item {
                id: miniCover
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                width: 58
                height: 58
                scale: miniCoverScale.value

                Spring {
                    id: miniCoverScale
                    spec: Motion.snappy
                    target: miniCoverArea.pressed ? 0.94 : (miniCoverArea.containsMouse ? 1.04 : 1.0)
                }

                Artwork {
                    anchors.fill: parent
                    source: PlaybackController.artwork
                    radius: Theme.radius.r10
                    crossfade: true
                }

                MouseArea {
                    id: miniCoverArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: AppSettings.requestRestoreMainWindow()
                }
            }

            // Title, artist, and elapsed / duration.
            Column {
                id: metaCol
                anchors.left: miniCover.right
                anchors.leftMargin: Theme.spacing.s12
                anchors.right: rightControlsCol.left
                anchors.rightMargin: Theme.spacing.s12
                anchors.verticalCenter: parent.verticalCenter
                spacing: 3

                Label {
                    width: parent.width
                    text: PlaybackController.hasTrack ? PlaybackController.title : qsTr("Not Playing")
                    family: PlaybackController.titleFont
                    textStyle: Theme.typography.calloutStrong
                    color: Theme.color.labelPrimary
                    elide: Text.ElideRight
                }
                Label {
                    width: parent.width
                    text: PlaybackController.hasTrack
                        ? (PlaybackController.artist !== "" ? PlaybackController.artist : PlaybackController.formatText)
                        : qsTr("Play a song in Opus")
                    family: PlaybackController.artistFont
                    textStyle: Theme.typography.caption
                    color: Theme.color.labelSecondary
                    elide: Text.ElideRight
                }
                Label {
                    width: parent.width
                    visible: mini.showVolumeHint || (PlaybackController.hasTrack && PlaybackController.duration > 0)
                    text: {
                        if (mini.showVolumeHint)
                            return qsTr("Volume %1%").arg(Math.round(PlaybackController.volume * 100));
                        const rightPart = AppSettings.showRemainingTime
                            ? ("−" + mini.formatTime(Math.max(0, PlaybackController.duration - PlaybackController.position)))
                            : mini.formatTime(PlaybackController.duration);
                        let base = mini.formatTime(PlaybackController.position) + " / " + rightPart;
                        if (Math.abs(PlaybackController.speed - 1.0) >= 0.005)
                            base += " · " + PlaybackController.speed.toFixed(2) + "×";
                        return base;
                    }
                    textStyle: Theme.typography.micro
                    tabularNumbers: true
                    color: mini.showVolumeHint ? mini.accentTint
                        : miniTimeArea.containsMouse ? Theme.color.labelSecondary : Theme.color.labelTertiary
                    elide: Text.ElideRight

                    MouseArea {
                        id: miniTimeArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: AppSettings.showRemainingTime = !AppSettings.showRemainingTime
                    }
                }
            }

            // Balanced 2-tier right control stack: top utility strip + bottom playback transport.
            Column {
                id: rightControlsCol
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                width: Math.max(utilRow.implicitWidth, transportRow.implicitWidth)
                spacing: 4

                // Top-right utility strip (opacity, pin, close — all 22 px high, strictly centered)
                Row {
                    id: utilRow
                    anchors.right: parent.right
                    height: 22
                    spacing: 4

                    Rectangle {
                        anchors.verticalCenter: parent.verticalCenter
                        width: opLbl.implicitWidth + 10
                        height: 20
                        radius: height / 2
                        scale: opChipScale.value
                        color: mini.idleOpacity < 0.99 ? Theme.color.fillSelected
                            : opArea.containsMouse ? Theme.color.fillHover : "transparent"

                        Spring {
                            id: opChipScale
                            spec: Motion.snappy
                            target: opArea.pressed ? 0.93 : 1.0
                        }
                        Behavior on color {
                            ColorAnimation {
                                duration: Motion.reduceMotion ? 0 : Motion.durationMicro
                                easing.type: Easing.BezierSpline
                                easing.bezierCurve: Motion.easeStandard
                            }
                        }

                        Label {
                            id: opLbl
                            anchors.centerIn: parent
                            text: Math.round(mini.idleOpacity * 100) + "%"
                            textStyle: Theme.typography.micro
                            tabularNumbers: true
                            color: mini.idleOpacity < 0.99 ? mini.accentTint : Theme.color.labelTertiary
                        }
                        MouseArea {
                            id: opArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                mini.idleOpacity = mini.idleOpacity > 0.9 ? 0.78
                                    : (mini.idleOpacity > 0.65 ? 0.55 : 1.0);
                            }
                        }
                    }

                    IconButton {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 22
                        height: 22
                        iconSize: 12
                        iconName: mini.pinned ? "lock" : "unlock"
                        iconColor: mini.pinned ? mini.accentTint : Theme.color.labelTertiary
                        accessibleName: mini.pinned ? qsTr("Unpin from top") : qsTr("Keep on top")
                        onClicked: mini.pinned = !mini.pinned
                    }

                    IconButton {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 22
                        height: 22
                        iconSize: 12
                        iconName: "close"
                        iconColor: Theme.color.labelTertiary
                        accessibleName: qsTr("Close Mini Player")
                        onClicked: AppSettings.miniPlayerOpen = false
                    }
                }

                // Bottom-right playback transport (Love + Prev + Accent Play/Pause + Next — strictly centered)
                Row {
                    id: transportRow
                    anchors.right: parent.right
                    height: 32
                    spacing: 4

                    LoveButton {
                        anchors.verticalCenter: parent.verticalCenter
                        readonly property string cloudPluginId: String(PluginManager.activeOnlineTrack.pluginId ?? "")
                        readonly property string cloudTrackId: String(PluginManager.activeOnlineTrack.id ?? "")
                        readonly property bool useCloudLike: PlaybackController.hasTrack
                            && cloudPluginId !== "" && cloudTrackId !== ""
                            && PluginManager.pluginSupportsCloudLike(cloudPluginId)
                        readonly property bool isEphemeralPath: {
                            const p = PlaybackController.currentPath.replace(/\\/g, "/").toLowerCase();
                            return p.startsWith("http://") || p.startsWith("https://")
                                || p.startsWith("online://") || p.indexOf("/cache/streams/") >= 0;
                        }
                        width: 28
                        height: 28
                        iconSize: 15
                        loved: useCloudLike
                            ? (PluginManager.cloudLikesVersion >= 0 && PluginManager.isCloudTrackLiked(cloudPluginId, cloudTrackId))
                            : (!isEphemeralPath && mini.isLoved)
                        iconColor: Theme.color.labelSecondary
                        enabled: PlaybackController.hasTrack && (useCloudLike || !isEphemeralPath)
                        onToggled: {
                            if (useCloudLike) {
                                PluginManager.toggleCloudTrackLike(PluginManager.activeOnlineTrack);
                            } else if (!isEphemeralPath) {
                                UserLibrary.toggleLove(PlaybackController.currentPath);
                            }
                        }
                    }

                    IconButton {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 28
                        height: 28
                        iconSize: 15
                        iconName: "previous"
                        enabled: PlaybackController.hasTrack
                        accessibleName: qsTr("Previous")
                        onClicked: PlaybackController.previous()
                    }

                    Rectangle {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 32
                        height: 32
                        radius: 16
                        color: !PlaybackController.hasTrack
                            ? Theme.color.surfaceRaised
                            : miniPlayArea.pressed
                                ? Qt.darker(mini.accentTint, 1.12)
                                : miniPlayArea.containsMouse
                                    ? Qt.lighter(mini.accentTint, 1.08)
                                    : mini.accentTint

                        Icon {
                            anchors.centerIn: parent
                            name: PlaybackController.playing ? "pause" : "play"
                            size: 16
                            color: PlaybackController.hasTrack ? Theme.color.onAccentFill : Theme.color.labelTertiary
                        }

                        MouseArea {
                            id: miniPlayArea
                            anchors.fill: parent
                            hoverEnabled: true
                            enabled: PlaybackController.hasTrack
                            cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                            onClicked: PlaybackController.togglePlay()
                        }
                    }

                    IconButton {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 28
                        height: 28
                        iconSize: 15
                        iconName: "next"
                        enabled: PlaybackController.hasTrack
                        accessibleName: qsTr("Next")
                        onClicked: PlaybackController.next()
                    }
                }
            }
        }

        // Interactive inset rounded bottom seek track (stays cleanly inside the card radius).
        Item {
            id: seekTrack
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.leftMargin: Theme.spacing.s16
            anchors.rightMargin: Theme.spacing.s16
            anchors.bottomMargin: Theme.spacing.s4
            height: 10

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                height: seekArea.containsMouse || seekArea.pressed ? 5 : 3
                radius: height / 2
                color: Theme.color.fillTrack

                Behavior on height {
                    NumberAnimation {
                        duration: Motion.reduceMotion ? 0 : Motion.durationMicro
                        easing.type: Easing.BezierSpline
                        easing.bezierCurve: Motion.easeStandard
                    }
                }

                Rectangle {
                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    radius: parent.radius
                    width: parent.width * (seekArea.pressed
                        ? Math.max(0, Math.min(1, seekArea.mouseX / Math.max(1, seekArea.width)))
                        : mini.progress)
                    color: mini.accentTint
                }
            }

            MouseArea {
                id: seekArea
                anchors.fill: parent
                hoverEnabled: true
                enabled: PlaybackController.hasTrack && PlaybackController.duration > 0
                cursorShape: Qt.PointingHandCursor
                onReleased: mouse => {
                    const ratio = Math.max(0, Math.min(1, mouse.x / Math.max(1, width)));
                    PlaybackController.seek(ratio * PlaybackController.duration);
                }
            }
        }
    }

    Shortcut {
        sequence: "Space"
        enabled: PlaybackController.hasTrack
        onActivated: PlaybackController.togglePlay()
    }
    Shortcut {
        sequence: "Ctrl+Right"
        enabled: PlaybackController.hasTrack
        onActivated: PlaybackController.next()
    }
    Shortcut {
        sequence: "Ctrl+Left"
        enabled: PlaybackController.hasTrack
        onActivated: PlaybackController.previous()
    }
    Shortcut {
        sequence: "Escape"
        onActivated: AppSettings.miniPlayerOpen = false
    }
}
