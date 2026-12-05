// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import Opus.Design

/// Always-on-top, frameless translucent desktop floating lyrics bar synced to LyricsModel &
/// PlaybackController. Hover reveals a subtle dark glass transport & sizing bar; Lock enables
/// native Windows WS_EX_TRANSPARENT click-through so it never intercepts mouse clicks over games
/// or other windows.
Window {
    id: win

    property real smoothPosition: PlaybackController.position
    readonly property real lyricPosition: win.smoothPosition + LyricsModel.offsetMs / 1000.0
    readonly property int activeIndex: LyricsModel.hasLyrics && LyricsModel.synced && LyricsModel.count > 0
        ? LyricsModel.lineIndexAt(win.smoothPosition) : -1

    // Drive desktop karaoke sweep and line changes at native display refresh rate (60-240 Hz).
    FrameAnimation {
        id: desktopLyricClock
        running: win.visible && PlaybackController.playing && LyricsModel.hasLyrics && LyricsModel.synced
        onTriggered: win.smoothPosition = PlaybackController.extrapolatedPosition()
    }

    Connections {
        target: PlaybackController
        function onPositionChanged(): void {
            if (!desktopLyricClock.running)
                win.smoothPosition = PlaybackController.position;
        }
        function onStateChanged(): void {
            win.smoothPosition = PlaybackController.playing
                ? PlaybackController.extrapolatedPosition()
                : PlaybackController.position;
        }
        function onTrackChanged(): void {
            win.smoothPosition = PlaybackController.position;
        }
    }
    readonly property var activeLine: (LyricsModel.count > 0 && activeIndex >= 0)
        ? LyricsModel.lineAt(activeIndex) : ({})
    readonly property bool isInterlude: activeLine.isInterlude === true
    readonly property var lineWords: activeLine.words ? activeLine.words : []
    readonly property bool hasWords: !isInterlude && lineWords.length > 0
    readonly property string primaryText: {
        if (activeLine.text && activeLine.text.length > 0)
            return activeLine.text;
        if (PlaybackController.hasTrack) {
            return PlaybackController.artist !== ""
                ? PlaybackController.title + " — " + PlaybackController.artist
                : PlaybackController.title;
        }
        return qsTr("Opus · Waiting for music");
    }
    readonly property string primaryFont: {
        if (activeLine.textFont && activeLine.textFont.length > 0)
            return activeLine.textFont;
        return Fonts.familyFor(primaryText);
    }
    readonly property string subText: {
        const roma = AppSettings.showRomajiLyrics && activeLine.romaji ? String(activeLine.romaji) : "";
        const tr = activeLine.translation ? String(activeLine.translation) : "";
        if (roma !== "" && tr !== "")
            return roma + "  ·  " + tr;
        return roma !== "" ? roma : tr;
    }
    readonly property string subFont: {
        if (activeLine.translationFont && activeLine.translationFont.length > 0)
            return activeLine.translationFont;
        return Fonts.familyFor(subText);
    }
    readonly property color accentTint: PlaybackController.hasCoverAccent
        ? PlaybackController.coverAccent : Theme.darkPalette.accent
    readonly property bool controlsShown: !AppSettings.desktopLyricsLocked && hoverHandler.hovered

    width: 780
    height: Math.max(122, AppSettings.desktopLyricsFontSize * 3.4 + 44)
    flags: Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.Tool
    color: "transparent"
    visible: AppSettings.desktopLyricsOpen
    title: qsTr("Desktop Lyrics")

    function snapBottomCenter() {
        const availW = Screen.desktopAvailableWidth > 0 ? Screen.desktopAvailableWidth : 1920;
        const availH = Screen.desktopAvailableHeight > 0 ? Screen.desktopAvailableHeight : 1080;
        win.x = Math.round((availW - win.width) / 2);
        win.y = Math.max(40, availH - win.height - 64);
        AppSettings.saveDesktopLyricsPosition(win.x, win.y);
    }

    function positionInitial() {
        const availW = Screen.desktopAvailableWidth > 0 ? Screen.desktopAvailableWidth : 1920;
        const availH = Screen.desktopAvailableHeight > 0 ? Screen.desktopAvailableHeight : 1080;
        const savedX = AppSettings.desktopLyricsX;
        const savedY = AppSettings.desktopLyricsY;
        if (savedX >= 0 && savedY >= 0 && savedX < availW - 80 && savedY < availH - 40) {
            win.x = savedX;
            win.y = savedY;
        } else {
            win.x = Math.round((availW - win.width) / 2);
            win.y = Math.max(40, availH - win.height - 64);
        }
    }

    Component.onCompleted: {
        positionInitial();
        AppSettings.setWindowClickThrough(win, AppSettings.desktopLyricsLocked);
    }

    onVisibleChanged: {
        if (visible) {
            AppSettings.setWindowClickThrough(win, AppSettings.desktopLyricsLocked);
        }
    }

    onXChanged: posSaveTimer.restart()
    onYChanged: posSaveTimer.restart()

    Connections {
        target: AppSettings
        function onDesktopLyricsChanged() {
            AppSettings.setWindowClickThrough(win, AppSettings.desktopLyricsLocked);
        }
    }

    Timer {
        id: posSaveTimer
        interval: 350
        onTriggered: {
            if (win.visible)
                AppSettings.saveDesktopLyricsPosition(win.x, win.y);
        }
    }

    Item {
        id: canvas
        anchors.fill: parent

        HoverHandler {
            id: hoverHandler
            enabled: !AppSettings.desktopLyricsLocked
        }

        // Scroll anywhere over unlocked desktop lyrics to resize font smoothly (±2 px).
        WheelHandler {
            enabled: !AppSettings.desktopLyricsLocked
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onWheel: event => {
                const delta = event.angleDelta.y;
                if (delta === 0)
                    return;
                AppSettings.desktopLyricsFontSize = AppSettings.desktopLyricsFontSize + (delta > 0 ? 2 : -2);
                event.accepted = true;
            }
        }

        // Translucent dark glass backing fades in only when hovered (unlocked) so idle lyrics float cleanly.
        Rectangle {
            anchors.fill: parent
            radius: Theme.radius.r20
            color: Qt.rgba(
                Theme.darkPalette.surfaceRaised.r,
                Theme.darkPalette.surfaceRaised.g,
                Theme.darkPalette.surfaceRaised.b,
                0.88)
            border.width: 1
            border.color: Theme.darkPalette.separator
            opacity: win.controlsShown ? 1.0 : 0.0

            Behavior on opacity {
                NumberAnimation { duration: Motion.durationShort; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
            }
        }

        // Native drag anywhere on the lyric canvas when unlocked.
        MouseArea {
            anchors.fill: parent
            enabled: !AppSettings.desktopLyricsLocked
            cursorShape: Qt.SizeAllCursor
            onPressed: win.startSystemMove()
        }

        // Hover toolbar: song caption on the left, transport + font size + lock + close on the right.
        Item {
            id: toolbar
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.topMargin: Theme.spacing.s8
            anchors.leftMargin: Theme.spacing.s16
            anchors.rightMargin: Theme.spacing.s12
            height: 30
            opacity: win.controlsShown ? 1.0 : 0.0
            visible: opacity > 0.01

            Behavior on opacity {
                NumberAnimation { duration: Motion.durationShort; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
            }

            Label {
                anchors.left: parent.left
                anchors.right: actionRow.left
                anchors.rightMargin: Theme.spacing.s12
                anchors.verticalCenter: parent.verticalCenter
                text: PlaybackController.hasTrack ? PlaybackController.title : qsTr("Desktop Lyrics")
                family: PlaybackController.hasTrack ? PlaybackController.titleFont : ""
                textStyle: Theme.typography.captionStrong
                color: Theme.darkPalette.labelSecondary
            }

            Row {
                id: actionRow
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.spacing.s2

                IconButton {
                    width: 28
                    height: 28
                    iconSize: 15
                    iconName: "previous"
                    iconColor: Theme.darkPalette.labelPrimary
                    hoverColor: Theme.darkPalette.fillHover
                    enabled: PlaybackController.hasTrack
                    accessibleName: qsTr("Previous")
                    onClicked: PlaybackController.previous()
                }
                IconButton {
                    width: 28
                    height: 28
                    iconSize: 16
                    iconName: PlaybackController.playing ? "pause" : "play"
                    iconColor: Theme.darkPalette.labelPrimary
                    hoverColor: Theme.darkPalette.fillHover
                    enabled: PlaybackController.hasTrack
                    accessibleName: PlaybackController.playing ? qsTr("Pause") : qsTr("Play")
                    onClicked: PlaybackController.togglePlay()
                }
                IconButton {
                    width: 28
                    height: 28
                    iconSize: 15
                    iconName: "next"
                    iconColor: Theme.darkPalette.labelPrimary
                    hoverColor: Theme.darkPalette.fillHover
                    enabled: PlaybackController.hasTrack
                    accessibleName: qsTr("Next")
                    onClicked: PlaybackController.next()
                }

                // Font size step down / up
                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 28
                    height: 24
                    radius: Theme.radius.r8
                    color: decFontArea.containsMouse ? Theme.darkPalette.fillHover : "transparent"

                    Label {
                        anchors.centerIn: parent
                        text: "A−"
                        textStyle: Theme.typography.captionStrong
                        color: Theme.darkPalette.labelSecondary
                    }
                    MouseArea {
                        id: decFontArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: AppSettings.desktopLyricsFontSize = AppSettings.desktopLyricsFontSize - 2
                    }
                }
                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 28
                    height: 24
                    radius: Theme.radius.r8
                    color: incFontArea.containsMouse ? Theme.darkPalette.fillHover : "transparent"

                    Label {
                        anchors.centerIn: parent
                        text: "A+"
                        textStyle: Theme.typography.captionStrong
                        color: Theme.darkPalette.labelSecondary
                    }
                    MouseArea {
                        id: incFontArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: AppSettings.desktopLyricsFontSize = AppSettings.desktopLyricsFontSize + 2
                    }
                }
                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: centerLbl.implicitWidth + Theme.spacing.s12
                    height: 24
                    radius: Theme.radius.r8
                    color: centerPosArea.containsMouse ? Theme.darkPalette.fillHover : "transparent"

                    Label {
                        id: centerLbl
                        anchors.centerIn: parent
                        text: qsTr("Center")
                        textStyle: Theme.typography.caption
                        color: Theme.darkPalette.labelSecondary
                    }
                    MouseArea {
                        id: centerPosArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: win.snapBottomCenter()
                    }
                }

                IconButton {
                    width: 28
                    height: 28
                    iconSize: 15
                    iconName: "lock"
                    iconColor: Theme.darkPalette.labelSecondary
                    hoverColor: Theme.darkPalette.fillHover
                    accessibleName: qsTr("Lock Desktop Lyrics (Click-Through)")
                    onClicked: AppSettings.desktopLyricsLocked = true
                }
                IconButton {
                    width: 28
                    height: 28
                    iconSize: 15
                    iconName: "close"
                    iconColor: Theme.darkPalette.labelSecondary
                    hoverColor: Theme.darkPalette.fillHover
                    accessibleName: qsTr("Close Desktop Lyrics")
                    onClicked: AppSettings.desktopLyricsOpen = false
                }
            }
        }

        // Centered lyric display
        Column {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.leftMargin: Theme.spacing.s20
            anchors.rightMargin: Theme.spacing.s20
            anchors.verticalCenter: parent.verticalCenter
            anchors.verticalCenterOffset: win.controlsShown ? Theme.spacing.s12 : 0
            spacing: Theme.spacing.s4

            Behavior on anchors.verticalCenterOffset {
                NumberAnimation { duration: Motion.durationShort; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
            }

            // Interlude dots
            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                visible: win.isInterlude
                spacing: Theme.spacing.s12

                Repeater {
                    model: 3

                    delegate: Rectangle {
                        required property int index
                        readonly property real startS: win.activeLine.startSeconds ? win.activeLine.startSeconds : 0
                        readonly property real endS: win.activeLine.endSeconds ? win.activeLine.endSeconds : 1
                        readonly property real progress: Math.max(0.0, Math.min(1.0, (win.lyricPosition - startS) / Math.max(0.1, endS - startS)))

                        width: 10
                        height: 10
                        radius: 5
                        color: Theme.darkPalette.labelPrimary
                        border.width: 1
                        border.color: Qt.rgba(0, 0, 0, 0.55)
                        opacity: 0.35 + 0.65 * Math.max(0.0, Math.min(1.0, progress * 3 - index))
                    }
                }
            }

            // Per-word karaoke sweep line when enhanced LRC is available
            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                visible: win.hasWords

                Repeater {
                    model: win.hasWords ? win.lineWords : []

                    delegate: Item {
                        id: kWord
                        required property var modelData
                        readonly property real startS: kWord.modelData.startSeconds
                        readonly property real endS: kWord.modelData.endSeconds
                        readonly property real sweep: {
                            if (win.lyricPosition <= startS)
                                return 0.0;
                            if (endS > startS)
                                return Math.min(1.0, (win.lyricPosition - startS) / (endS - startS));
                            return 1.0;
                        }

                        width: baseWord.implicitWidth
                        height: baseWord.implicitHeight

                        Text {
                            id: baseWord
                            text: kWord.modelData.text
                            font.family: win.primaryFont
                            font.pixelSize: AppSettings.desktopLyricsFontSize
                            font.weight: Font.Bold
                            textFormat: Text.PlainText
                            color: Qt.rgba(1, 1, 1, 0.55)
                            style: Text.Outline
                            styleColor: Qt.rgba(0, 0, 0, 0.72)
                        }

                        Item {
                            clip: true
                            width: baseWord.implicitWidth * kWord.sweep
                            height: baseWord.implicitHeight

                            Text {
                                text: kWord.modelData.text
                                font.family: win.primaryFont
                                font.pixelSize: AppSettings.desktopLyricsFontSize
                                font.weight: Font.Bold
                                textFormat: Text.PlainText
                                color: win.accentTint
                                style: Text.Outline
                                styleColor: Qt.rgba(0, 0, 0, 0.78)
                            }
                        }
                    }
                }
            }

            // Standard synced / fallback line
            Text {
                width: parent.width
                visible: !win.isInterlude && !win.hasWords
                horizontalAlignment: Text.AlignHCenter
                elide: Text.ElideRight
                text: win.primaryText
                font.family: win.primaryFont
                font.pixelSize: AppSettings.desktopLyricsFontSize
                font.weight: Font.Bold
                textFormat: Text.PlainText
                color: Theme.darkPalette.labelPrimary
                style: Text.Outline
                styleColor: Qt.rgba(0, 0, 0, 0.78)
            }

            // Optional translation line
            Text {
                width: parent.width
                visible: !win.isInterlude && win.subText.length > 0
                horizontalAlignment: Text.AlignHCenter
                elide: Text.ElideRight
                text: win.subText
                font.family: win.subFont
                font.pixelSize: Math.max(14, Math.round(AppSettings.desktopLyricsFontSize * 0.62))
                font.weight: Font.Medium
                textFormat: Text.PlainText
                color: Theme.darkPalette.labelPrimary
                opacity: 0.88
                style: Text.Outline
                styleColor: Qt.rgba(0, 0, 0, 0.72)
            }
        }
    }
}
