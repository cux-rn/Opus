// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Effects
import QtQuick.Window
import Opus.Design

/// Styled Opus system-tray popup menu replacing the legacy Win32 native grey context menu.
/// Matches the active dark/light theme and cover accent, with embedded playback transport,
/// volume slider, quick window/lyrics toggles, and clean quit.
Window {
    id: win

    property bool mainWindowVisible: true
    property real savedMuteVolume: 0.8
    property bool openGraceActive: false

    signal showMainWindowRequested()
    signal hideMainWindowRequested()
    signal openSettingsRequested()
    signal quitAppRequested()

    readonly property int cardWidth: 284
    readonly property int shadowPad: 12

    width: cardWidth + 2 * shadowPad
    height: cardCol.implicitHeight + 2 * Theme.spacing.s12 + 2 * shadowPad
    flags: Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.Tool
    transientParent: null
    color: "transparent"
    visible: false

    Component.onCompleted: {
        AppSettings.registerWindowFramePacer(win);
        AppSettings.detachFloatingWindow(win);
    }

    Timer {
        id: reassertFocusTimer
        interval: 60
        repeat: false
        onTriggered: {
            if (win.visible && !win.active) {
                AppSettings.activatePopupWindow(win);
                cardFocus.forceActiveFocus();
            }
        }
    }

    Timer {
        id: openGraceTimer
        interval: 260
        repeat: false
        onTriggered: win.openGraceActive = false
    }

    function openAt(gx: int, gy: int): void {
        const screens = Qt.application.screens;
        let sx = 0;
        let sy = 0;
        let sw = Screen.desktopAvailableWidth > 0 ? Screen.desktopAvailableWidth : 1920;
        let sh = Screen.desktopAvailableHeight > 0 ? Screen.desktopAvailableHeight : 1040;
        if (screens && screens.length > 0) {
            for (let i = 0; i < screens.length; ++i) {
                const s = screens[i];
                if (gx >= s.virtualX && gx < s.virtualX + s.width
                    && gy >= s.virtualY && gy < s.virtualY + s.height) {
                    sx = s.virtualX;
                    sy = s.virtualY;
                    sw = s.desktopAvailableWidth > 0 ? s.desktopAvailableWidth : s.width;
                    sh = s.desktopAvailableHeight > 0 ? s.desktopAvailableHeight : s.height;
                    break;
                }
            }
        }
        const w = win.cardWidth + 2 * win.shadowPad;
        const h = Math.max(280, Math.round(cardCol.implicitHeight + 2 * Theme.spacing.s12 + 2 * win.shadowPad));
        let px = Math.round(gx - w * 0.5);
        let py = Math.round(gy - h + win.shadowPad - 6);
        if (py < sy + 4)
            py = Math.round(gy - win.shadowPad + 8);
        px = Math.max(sx + 4, Math.min(sx + sw - w - 4, px));
        py = Math.max(sy + 4, Math.min(sy + sh - h - 4, py));
        win.openGraceActive = true;
        openGraceTimer.restart();
        reassertFocusTimer.restart();
        win.x = px;
        win.y = py;
        win.visible = true;
        AppSettings.activatePopupWindow(win);
        cardFocus.forceActiveFocus();
        Qt.callLater(function() {
            if (win.visible) {
                AppSettings.activatePopupWindow(win);
                cardFocus.forceActiveFocus();
            }
        });
    }

    function dismiss(): void {
        reassertFocusTimer.stop();
        openGraceTimer.stop();
        win.openGraceActive = false;
        win.visible = false;
    }

    onActiveChanged: {
        if (!active && visible && !win.openGraceActive)
            win.visible = false;
    }

    Item {
        id: cardFocus
        anchors.fill: parent
        focus: true
        Keys.onEscapePressed: win.dismiss()

        Rectangle {
            id: menuCard
            anchors.fill: parent
            anchors.margins: win.shadowPad
            radius: Theme.radius.r16
            color: Theme.color.surfaceRaised
            border.width: 1
            border.color: Theme.color.glassEdge

            layer.enabled: true
            layer.smooth: true
            layer.effect: MultiEffect {
                shadowEnabled: true
                shadowColor: Qt.rgba(0, 0, 0, Theme.dark ? 0.52 : 0.22)
                shadowBlur: 0.45
                shadowHorizontalOffset: 0
                shadowVerticalOffset: 4
                shadowScale: 1.0
            }

            Column {
                id: cardCol
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: Theme.spacing.s12
                spacing: Theme.spacing.s8

                // Now Playing hero strip + transport + volume
                Rectangle {
                    width: parent.width
                    height: npCol.implicitHeight + 2 * Theme.spacing.s12
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: npCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: Theme.spacing.s12
                        spacing: Theme.spacing.s12

                        // Track identity row
                        Item {
                            width: parent.width
                            height: 44

                            Artwork {
                                id: trayArt
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                width: 44
                                height: 44
                                radius: Theme.radius.r8
                                source: PlaybackController.hasTrack ? PlaybackController.artwork : ""
                            }

                            Column {
                                anchors.left: trayArt.right
                                anchors.leftMargin: Theme.spacing.s12
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: 2

                                Label {
                                    width: parent.width
                                    text: PlaybackController.hasTrack
                                        ? PlaybackController.title
                                        : qsTr("Opus")
                                    textStyle: Theme.typography.body
                                    elide: Text.ElideRight
                                }

                                Label {
                                    width: parent.width
                                    text: {
                                        if (!PlaybackController.hasTrack)
                                            return qsTr("Ready to play");
                                        const parts = [];
                                        if (PlaybackController.artist !== "")
                                            parts.push(PlaybackController.artist);
                                        if (PlaybackController.sourcePlatform !== "")
                                            parts.push(PlaybackController.sourcePlatform);
                                        return parts.length > 0 ? parts.join(" · ") : qsTr("Playing");
                                    }
                                    textStyle: Theme.typography.caption
                                    color: Theme.color.labelSecondary
                                    elide: Text.ElideRight
                                }
                            }
                        }

                        // Playback transport buttons
                        Row {
                            anchors.horizontalCenter: parent.horizontalCenter
                            spacing: Theme.spacing.s16

                            IconButton {
                                anchors.verticalCenter: parent.verticalCenter
                                width: 32
                                height: 32
                                iconSize: 16
                                iconName: "previous"
                                iconColor: PlaybackController.hasTrack ? Theme.color.labelPrimary : Theme.color.labelTertiary
                                enabled: PlaybackController.hasTrack
                                accessibleName: qsTr("Previous")
                                onClicked: PlaybackController.previous()
                            }

                            Rectangle {
                                width: 38
                                height: 38
                                radius: 19
                                color: !PlaybackController.hasTrack
                                    ? Theme.color.surfaceRaised
                                    : trayPlayArea.pressed
                                        ? Qt.darker(Theme.color.accent, 1.12)
                                        : trayPlayArea.containsMouse
                                            ? Qt.lighter(Theme.color.accent, 1.08)
                                            : Theme.color.accent

                                Icon {
                                    anchors.centerIn: parent
                                    name: PlaybackController.playing ? "pause" : "play"
                                    size: 18
                                    color: PlaybackController.hasTrack ? Theme.color.onAccentFill : Theme.color.labelTertiary
                                }

                                MouseArea {
                                    id: trayPlayArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    enabled: PlaybackController.hasTrack
                                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                    onClicked: PlaybackController.togglePlay()
                                }
                            }

                            IconButton {
                                anchors.verticalCenter: parent.verticalCenter
                                width: 32
                                height: 32
                                iconSize: 16
                                iconName: "next"
                                iconColor: PlaybackController.hasTrack ? Theme.color.labelPrimary : Theme.color.labelTertiary
                                enabled: PlaybackController.hasTrack
                                accessibleName: qsTr("Next")
                                onClicked: PlaybackController.next()
                            }
                        }

                        // Compact volume bar
                        Item {
                            width: parent.width
                            height: 24

                            IconButton {
                                id: trayVolBtn
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                width: 24
                                height: 24
                                iconSize: 14
                                iconName: "volume"
                                iconColor: PlaybackController.volume <= 0.001
                                    ? Theme.color.labelTertiary : Theme.color.labelSecondary
                                accessibleName: qsTr("Toggle Mute")
                                onClicked: {
                                    if (PlaybackController.volume > 0.001) {
                                        win.savedMuteVolume = PlaybackController.volume;
                                        PlaybackController.volume = 0.0;
                                    } else {
                                        PlaybackController.volume = Math.max(0.15, win.savedMuteVolume);
                                    }
                                }
                            }

                            Item {
                                id: volTrack
                                anchors.left: trayVolBtn.right
                                anchors.leftMargin: Theme.spacing.s8
                                anchors.right: trayVolPct.left
                                anchors.rightMargin: Theme.spacing.s8
                                anchors.verticalCenter: parent.verticalCenter
                                height: 20

                                Rectangle {
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    height: 4
                                    radius: 2
                                    color: Theme.color.fillHover

                                    Rectangle {
                                        width: parent.width * Math.max(0, Math.min(1, PlaybackController.volume))
                                        height: parent.height
                                        radius: 2
                                        color: Theme.color.accent
                                    }
                                }

                                Rectangle {
                                    x: Math.max(0, Math.min(parent.width - width,
                                        parent.width * Math.max(0, Math.min(1, PlaybackController.volume)) - width / 2))
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 12
                                    height: 12
                                    radius: 6
                                    color: Theme.color.labelPrimary
                                    border.width: 2
                                    border.color: Theme.color.accent
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    function applyX(mx: real): void {
                                        PlaybackController.volume = Math.max(0.0, Math.min(1.0, mx / Math.max(1, width)));
                                    }
                                    onPressed: mouse => applyX(mouse.x)
                                    onPositionChanged: mouse => { if (pressed) applyX(mouse.x); }
                                }
                            }

                            Label {
                                id: trayVolPct
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                width: 34
                                horizontalAlignment: Text.AlignRight
                                text: Math.round(PlaybackController.volume * 100) + "%"
                                textStyle: Theme.typography.micro
                                tabularNumbers: true
                                color: Theme.color.labelSecondary
                            }
                        }
                    }
                }

                // Menu items
                Column {
                    width: parent.width
                    spacing: 2

                    // Show / Hide main window
                    Rectangle {
                        width: parent.width
                        height: 36
                        radius: Theme.radius.r8
                        color: showWinArea.containsMouse ? Theme.color.fillHover : "transparent"

                        Icon {
                            id: showWinIcon
                            anchors.left: parent.left
                            anchors.leftMargin: Theme.spacing.s12
                            anchors.verticalCenter: parent.verticalCenter
                            name: win.mainWindowVisible ? "exitFullscreen" : "fullscreen"
                            size: 16
                            color: Theme.color.labelSecondary
                        }

                        Label {
                            anchors.left: showWinIcon.right
                            anchors.leftMargin: Theme.spacing.s12
                            anchors.right: parent.right
                            anchors.rightMargin: Theme.spacing.s12
                            anchors.verticalCenter: parent.verticalCenter
                            text: win.mainWindowVisible ? qsTr("Hide to Tray") : qsTr("Show Opus")
                            textStyle: Theme.typography.callout
                        }

                        MouseArea {
                            id: showWinArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                win.dismiss();
                                if (win.mainWindowVisible)
                                    win.hideMainWindowRequested();
                                else
                                    win.showMainWindowRequested();
                            }
                        }
                    }

                    // Desktop Lyrics toggle
                    Rectangle {
                        width: parent.width
                        height: 36
                        radius: Theme.radius.r8
                        color: lrcRowArea.containsMouse ? Theme.color.fillHover : "transparent"

                        Icon {
                            id: lrcRowIcon
                            anchors.left: parent.left
                            anchors.leftMargin: Theme.spacing.s12
                            anchors.verticalCenter: parent.verticalCenter
                            name: "desktopLyrics"
                            size: 16
                            color: AppSettings.desktopLyricsOpen ? Theme.color.accent : Theme.color.labelSecondary
                        }

                        Label {
                            anchors.left: lrcRowIcon.right
                            anchors.leftMargin: Theme.spacing.s12
                            anchors.right: lrcPill.left
                            anchors.rightMargin: Theme.spacing.s8
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("Desktop Lyrics")
                            textStyle: Theme.typography.callout
                        }

                        Rectangle {
                            id: lrcPill
                            anchors.right: parent.right
                            anchors.rightMargin: Theme.spacing.s12
                            anchors.verticalCenter: parent.verticalCenter
                            width: 30
                            height: 16
                            radius: 8
                            color: AppSettings.desktopLyricsOpen ? Theme.color.accent : Theme.color.surfaceSunken
                            border.width: 1
                            border.color: AppSettings.desktopLyricsOpen ? Theme.color.accent : Theme.color.separator

                            Rectangle {
                                width: 10
                                height: 10
                                radius: 5
                                anchors.verticalCenter: parent.verticalCenter
                                x: AppSettings.desktopLyricsOpen ? (parent.width - width - 3) : 3
                                color: AppSettings.desktopLyricsOpen ? Theme.color.onAccentFill : Theme.color.labelTertiary
                            }
                        }

                        MouseArea {
                            id: lrcRowArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: AppSettings.desktopLyricsOpen = !AppSettings.desktopLyricsOpen
                        }
                    }

                    // Mini Player toggle
                    Rectangle {
                        width: parent.width
                        height: 36
                        radius: Theme.radius.r8
                        color: miniRowArea.containsMouse ? Theme.color.fillHover : "transparent"

                        Icon {
                            id: miniRowIcon
                            anchors.left: parent.left
                            anchors.leftMargin: Theme.spacing.s12
                            anchors.verticalCenter: parent.verticalCenter
                            name: "album"
                            size: 16
                            color: AppSettings.miniPlayerOpen ? Theme.color.accent : Theme.color.labelSecondary
                        }

                        Label {
                            anchors.left: miniRowIcon.right
                            anchors.leftMargin: Theme.spacing.s12
                            anchors.right: miniPill.left
                            anchors.rightMargin: Theme.spacing.s8
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("Mini Player")
                            textStyle: Theme.typography.callout
                        }

                        Rectangle {
                            id: miniPill
                            anchors.right: parent.right
                            anchors.rightMargin: Theme.spacing.s12
                            anchors.verticalCenter: parent.verticalCenter
                            width: 30
                            height: 16
                            radius: 8
                            color: AppSettings.miniPlayerOpen ? Theme.color.accent : Theme.color.surfaceSunken
                            border.width: 1
                            border.color: AppSettings.miniPlayerOpen ? Theme.color.accent : Theme.color.separator

                            Rectangle {
                                width: 10
                                height: 10
                                radius: 5
                                anchors.verticalCenter: parent.verticalCenter
                                x: AppSettings.miniPlayerOpen ? (parent.width - width - 3) : 3
                                color: AppSettings.miniPlayerOpen ? Theme.color.onAccentFill : Theme.color.labelTertiary
                            }
                        }

                        MouseArea {
                            id: miniRowArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                AppSettings.miniPlayerOpen = !AppSettings.miniPlayerOpen;
                                win.dismiss();
                            }
                        }
                    }

                    // Open Settings
                    Rectangle {
                        width: parent.width
                        height: 36
                        radius: Theme.radius.r8
                        color: setRowArea.containsMouse ? Theme.color.fillHover : "transparent"

                        Icon {
                            id: setRowIcon
                            anchors.left: parent.left
                            anchors.leftMargin: Theme.spacing.s12
                            anchors.verticalCenter: parent.verticalCenter
                            name: "settings"
                            size: 16
                            color: Theme.color.labelSecondary
                        }

                        Label {
                            anchors.left: setRowIcon.right
                            anchors.leftMargin: Theme.spacing.s12
                            anchors.right: parent.right
                            anchors.rightMargin: Theme.spacing.s12
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("Settings")
                            textStyle: Theme.typography.callout
                        }

                        MouseArea {
                            id: setRowArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                win.dismiss();
                                win.openSettingsRequested();
                            }
                        }
                    }
                }

                // Divider
                Rectangle {
                    width: parent.width
                    height: 1
                    color: Theme.color.separator
                }

                // Quit Opus
                Rectangle {
                    width: parent.width
                    height: 36
                    radius: Theme.radius.r8
                    color: quitRowArea.containsMouse
                        ? Qt.rgba(Theme.color.danger.r, Theme.color.danger.g, Theme.color.danger.b, 0.14)
                        : "transparent"

                    Icon {
                        id: quitRowIcon
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s12
                        anchors.verticalCenter: parent.verticalCenter
                        name: "power"
                        size: 16
                        color: quitRowArea.containsMouse ? Theme.color.danger : Theme.color.labelSecondary
                    }

                    Label {
                        anchors.left: quitRowIcon.right
                        anchors.leftMargin: Theme.spacing.s12
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s12
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Quit Opus")
                        textStyle: Theme.typography.callout
                        color: quitRowArea.containsMouse ? Theme.color.danger : Theme.color.labelPrimary
                    }

                    MouseArea {
                        id: quitRowArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            win.dismiss();
                            PluginManager.saveOnlineSession();
                            AppSettings.quitApplication();
                        }
                    }
                }
            }
        }
    }
}
