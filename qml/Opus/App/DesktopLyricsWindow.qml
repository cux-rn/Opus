// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Effects
import Opus.Design

/// Always-on-top, frameless translucent desktop floating lyrics bar synced to LyricsModel &
/// PlaybackController. Renders razor-crisp typography with soft optical shadow (no jagged 1px
/// outline), smooth line-switch glide, auto-fitting karaoke word sweep, clean Romaji / translation /
/// next-line preview hierarchy, and a frosted hover transport capsule. Lock enables native Windows
/// WS_EX_TRANSPARENT click-through so it never intercepts clicks over games or other apps.
Window {
    id: win

    property real smoothPosition: PlaybackController.position
    property bool fontSizeToastVisible: false
    property real lineReveal: 1.0
    property real lineSlideY: 0.0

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

    onActiveIndexChanged: {
        if (!win.visible || Motion.reduceMotion) {
            win.lineReveal = 1.0;
            win.lineSlideY = 0.0;
            return;
        }
        lineTransitionAnim.restart();
    }

    readonly property real activeLineDurSec: {
        const s0 = activeLine.startSeconds ? Number(activeLine.startSeconds) : 0.0;
        let s1 = activeLine.endSeconds ? Number(activeLine.endSeconds) : 0.0;
        if (s1 <= s0 + 0.05 && nextLine.startSeconds)
            s1 = Number(nextLine.startSeconds);
        const raw = s1 > s0 + 0.05 ? (s1 - s0) : 3.0;
        return Math.max(0.2, raw / Math.max(0.25, PlaybackController.speed));
    }
    readonly property bool rapidLinePace: activeLineDurSec < 0.65

    ParallelAnimation {
        id: lineTransitionAnim
        NumberAnimation {
            target: win
            property: "lineReveal"
            from: win.rapidLinePace ? 0.65 : 0.45
            to: 1.0
            duration: win.rapidLinePace ? 100 : Motion.durationShort
            easing.type: Easing.BezierSpline
            easing.bezierCurve: Motion.easeStandard
        }
        NumberAnimation {
            target: win
            property: "lineSlideY"
            from: win.rapidLinePace ? 3.5 : 6.0
            to: 0.0
            duration: win.rapidLinePace ? 100 : Motion.durationShort
            easing.type: Easing.BezierSpline
            easing.bezierCurve: Motion.easeStandard
        }
    }

    readonly property var activeLine: (LyricsModel.count > 0 && activeIndex >= 0)
        ? LyricsModel.lineAt(activeIndex) : ({})
    readonly property var nextLine: {
        if (!LyricsModel.hasLyrics || !LyricsModel.synced || LyricsModel.count <= 0)
            return ({});
        const start = Math.max(0, activeIndex + 1);
        const cap = Math.min(LyricsModel.count, start + 4);
        for (let i = start; i < cap; ++i) {
            const cand = LyricsModel.lineAt(i);
            if (cand && cand.isInterlude !== true && cand.text && String(cand.text).trim().length > 0)
                return cand;
        }
        return ({});
    }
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
    readonly property string romajiText: (!isInterlude && AppSettings.showRomajiLyrics && activeLine.romaji)
        ? String(activeLine.romaji).trim() : ""
    readonly property string translationText: (!isInterlude && AppSettings.showLyricsTranslation && activeLine.translation)
        ? String(activeLine.translation).trim() : ""
    readonly property string nextPreviewText: (translationText === "" && nextLine.text)
        ? String(nextLine.text).trim() : ""
    readonly property string subText: translationText !== "" ? translationText : nextPreviewText
    readonly property bool subIsNextPreview: translationText === "" && nextPreviewText !== ""
    readonly property string subFont: {
        if (!subIsNextPreview && activeLine.translationFont && activeLine.translationFont.length > 0)
            return activeLine.translationFont;
        if (subIsNextPreview && nextLine.textFont && nextLine.textFont.length > 0)
            return nextLine.textFont;
        return Fonts.familyFor(subText);
    }
    readonly property color accentTint: PlaybackController.hasCoverAccent
        ? Qt.lighter(PlaybackController.coverAccent, 1.18) : Theme.darkPalette.accent
    readonly property bool controlsShown: !AppSettings.desktopLyricsLocked && hoverHandler.hovered

    readonly property int baseWinHeight: Math.max(148, Math.round(AppSettings.desktopLyricsFontSize * 3.85 + (romajiText !== "" ? 28 : 0) + 52))
    width: Math.min(1040, Math.max(520, (Screen.desktopAvailableWidth > 0 ? Screen.desktopAvailableWidth : 1920) - 48))
    height: Math.max(baseWinHeight, lyricStack.implicitHeight + 64)
    flags: Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.Tool
    transientParent: null
    color: "transparent"
    visible: AppSettings.desktopLyricsOpen
    title: qsTr("Desktop Lyrics")

    function isPointOnAnyScreen(px: real, py: real): bool {
        const screens = Qt.application.screens;
        if (screens && screens.length > 0) {
            for (let i = 0; i < screens.length; ++i) {
                const s = screens[i];
                if (px >= s.virtualX - 240 && px < s.virtualX + s.width - 80
                    && py >= s.virtualY - 24 && py < s.virtualY + s.height - 40) {
                    return true;
                }
            }
            return false;
        }
        const availW = Screen.desktopAvailableWidth > 0 ? Screen.desktopAvailableWidth : 1920;
        const availH = Screen.desktopAvailableHeight > 0 ? Screen.desktopAvailableHeight : 1080;
        return px >= 0 && py >= 0 && px < availW - 80 && py < availH - 40;
    }

    function snapBottomCenter() {
        const availW = Screen.desktopAvailableWidth > 0 ? Screen.desktopAvailableWidth : 1920;
        const availH = Screen.desktopAvailableHeight > 0 ? Screen.desktopAvailableHeight : 1080;
        win.x = Math.round((availW - win.width) / 2);
        win.y = Math.max(40, availH - win.height - 56);
        AppSettings.saveDesktopLyricsPosition(win.x, win.y);
    }

    function positionInitial() {
        const availW = Screen.desktopAvailableWidth > 0 ? Screen.desktopAvailableWidth : 1920;
        const availH = Screen.desktopAvailableHeight > 0 ? Screen.desktopAvailableHeight : 1080;
        const savedX = AppSettings.desktopLyricsX;
        const savedY = AppSettings.desktopLyricsY;
        if (savedX !== -1 && savedY !== -1 && isPointOnAnyScreen(savedX, savedY)) {
            win.x = savedX;
            win.y = savedY;
        } else {
            win.x = Math.round((availW - win.width) / 2);
            win.y = Math.max(40, availH - win.height - 56);
        }
    }

    function bumpFontSize(delta: int): void {
        AppSettings.desktopLyricsFontSize = AppSettings.desktopLyricsFontSize + delta;
        win.fontSizeToastVisible = true;
        fontSizeToastTimer.restart();
    }

    Component.onCompleted: {
        positionInitial();
        AppSettings.registerWindowFramePacer(win);
        AppSettings.detachFloatingWindow(win);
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

    Timer {
        id: fontSizeToastTimer
        interval: 900
        onTriggered: win.fontSizeToastVisible = false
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
                win.bumpFontSize(delta > 0 ? 2 : -2);
                event.accepted = true;
            }
        }

        // Frosted liquid-glass hover capsule (fully transparent when idle so lyrics float cleanly).
        Rectangle {
            anchors.fill: parent
            radius: Theme.radius.r20
            gradient: Gradient {
                GradientStop { position: 0.0; color: Qt.rgba(18 / 255, 20 / 255, 28 / 255, 0.88) }
                GradientStop { position: 1.0; color: Qt.rgba(12 / 255, 13 / 255, 20 / 255, 0.82) }
            }
            border.width: 1
            border.color: Qt.rgba(win.accentTint.r, win.accentTint.g, win.accentTint.b, 0.34)
            opacity: win.controlsShown ? 1.0 : 0.0

            Behavior on opacity {
                NumberAnimation { duration: Motion.durationShort; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
            }

            // Subtle top specular highlight hairline
            Rectangle {
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: Theme.radius.r20
                anchors.rightMargin: Theme.radius.r20
                height: 1
                color: Qt.rgba(1, 1, 1, 0.14)
            }
        }

        // Native drag anywhere on the lyric canvas when unlocked.
        MouseArea {
            anchors.fill: parent
            enabled: !AppSettings.desktopLyricsLocked
            cursorShape: Qt.SizeAllCursor
            onPressed: win.startSystemMove()
        }

        // Hover toolbar: mini cover + song caption on left, transport + font + center + lock + close on right.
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

            Row {
                anchors.left: parent.left
                anchors.right: actionRow.left
                anchors.rightMargin: Theme.spacing.s12
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.spacing.s8

                Artwork {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 22
                    height: 22
                    radius: 6
                    visible: PlaybackController.hasTrack
                    source: PlaybackController.artwork
                }

                Label {
                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.max(40, parent.width - (PlaybackController.hasTrack ? 30 : 0))
                    text: PlaybackController.hasTrack
                        ? (PlaybackController.artist !== ""
                            ? PlaybackController.title + " · " + PlaybackController.artist
                            : PlaybackController.title)
                        : qsTr("Desktop Lyrics")
                    family: PlaybackController.hasTrack ? PlaybackController.titleFont : ""
                    textStyle: Theme.typography.captionStrong
                    color: Theme.darkPalette.labelSecondary
                }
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
                        onClicked: win.bumpFontSize(-2)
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
                        onClicked: win.bumpFontSize(2)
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
                    accessibleName: qsTr("Lock Desktop Lyrics (Ctrl+Shift+L to unlock)")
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

        // Floating font-size pill feedback while scrolling or clicking A-/A+
        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: parent.top
            anchors.topMargin: Theme.spacing.s8
            width: fontSizePillText.implicitWidth + Theme.spacing.s16
            height: 24
            radius: 12
            color: Qt.rgba(16 / 255, 18 / 255, 26 / 255, 0.90)
            border.width: 1
            border.color: Qt.rgba(win.accentTint.r, win.accentTint.g, win.accentTint.b, 0.45)
            opacity: win.fontSizeToastVisible ? 1.0 : 0.0
            visible: opacity > 0.01
            z: 5

            Behavior on opacity {
                NumberAnimation { duration: Motion.durationMicro }
            }

            Label {
                id: fontSizePillText
                anchors.centerIn: parent
                text: AppSettings.desktopLyricsFontSize + " px"
                textStyle: Theme.typography.captionStrong
                tabularNumbers: true
                color: "#FFFFFF"
            }
        }

        // Centered lyric display with soft optical shadow (clean over both white & dark desktops)
        Item {
            id: lyricStage
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.leftMargin: Theme.spacing.s24
            anchors.rightMargin: Theme.spacing.s24
            anchors.verticalCenter: parent.verticalCenter
            anchors.verticalCenterOffset: win.controlsShown ? Theme.spacing.s12 : 0
            height: lyricStack.implicitHeight + 24

            Behavior on anchors.verticalCenterOffset {
                NumberAnimation { duration: Motion.durationShort; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
            }

            Column {
                id: lyricStack
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.spacing.s4
                opacity: win.lineReveal
                transform: Translate { y: win.lineSlideY }

                // Soft multi-pass optical drop shadow instead of jagged 1px Text.Outline
                layer.enabled: true
                layer.smooth: true
                layer.effect: MultiEffect {
                    shadowEnabled: true
                    shadowColor: Qt.rgba(0, 0, 0, 0.88)
                    shadowBlur: 0.48
                    shadowHorizontalOffset: 0
                    shadowVerticalOffset: 2
                    shadowScale: 1.0
                }

                // Interlude breathing dots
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
                            readonly property real dotWeight: Math.max(0.0, Math.min(1.0, progress * 3 - index))

                            width: 10
                            height: 10
                            radius: 5
                            color: dotWeight > 0.5 ? win.accentTint : "#FFFFFF"
                            opacity: 0.32 + 0.68 * dotWeight
                            scale: 0.85 + 0.25 * dotWeight
                        }
                    }
                }

                // Optional Romaji sing-along strip cleanly positioned above the primary lyric line
                Text {
                    width: parent.width
                    visible: win.romajiText.length > 0
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    maximumLineCount: 2
                    elide: Text.ElideRight
                    text: win.romajiText
                    font.family: Theme.fontFamily
                    font.pixelSize: Math.max(12, Math.round(AppSettings.desktopLyricsFontSize * 0.46))
                    font.weight: Font.Medium
                    font.letterSpacing: 0.4
                    textFormat: Text.PlainText
                    color: Qt.rgba(0.92, 0.95, 1.0, 0.84)
                }

                // Per-word karaoke sweep line (auto-scales down smoothly so long lines never clip!)
                Item {
                    width: parent.width
                    height: Math.round(karaokeRow.implicitHeight * karaokeRow.scale)
                    visible: win.hasWords

                    Row {
                        id: karaokeRow
                        anchors.centerIn: parent
                        transformOrigin: Item.Center
                        scale: implicitWidth > parent.width && implicitWidth > 0
                            ? Math.max(0.32, parent.width / implicitWidth)
                            : 1.0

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
                                    font.letterSpacing: -0.3
                                    textFormat: Text.PlainText
                                    color: Qt.rgba(1, 1, 1, 0.56)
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
                                        font.letterSpacing: -0.3
                                        textFormat: Text.PlainText
                                        color: "#FFFFFF"
                                    }
                                }
                            }
                        }
                    }
                }

                // Standard synced / fallback primary line (auto-fits & wraps cleanly so long lines never overflow)
                Text {
                    width: parent.width
                    visible: !win.isInterlude && !win.hasWords
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    maximumLineCount: 2
                    elide: Text.ElideRight
                    fontSizeMode: Text.HorizontalFit
                    minimumPixelSize: Math.max(15, Math.round(AppSettings.desktopLyricsFontSize * 0.62))
                    text: win.primaryText
                    font.family: win.primaryFont
                    font.pixelSize: AppSettings.desktopLyricsFontSize
                    font.weight: Font.Bold
                    font.letterSpacing: -0.3
                    lineHeight: 1.18
                    textFormat: Text.PlainText
                    color: "#FFFFFF"
                }

                // Translation line OR subtle dual-line next-lyric preview
                Text {
                    width: parent.width
                    visible: !win.isInterlude && win.subText.length > 0
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    maximumLineCount: 2
                    elide: Text.ElideRight
                    fontSizeMode: Text.HorizontalFit
                    minimumPixelSize: 12
                    text: win.subText
                    font.family: win.subFont
                    font.pixelSize: Math.max(13, Math.round(AppSettings.desktopLyricsFontSize * (win.subIsNextPreview ? 0.56 : 0.60)))
                    font.weight: Font.Medium
                    lineHeight: 1.2
                    textFormat: Text.PlainText
                    color: win.subIsNextPreview
                        ? Qt.rgba(0.88, 0.92, 1.0, 0.56)
                        : Qt.rgba(1.0, 1.0, 1.0, 0.86)
                }
            }
        }
    }
}
