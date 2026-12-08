// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Effects
import Opus.Design

/// Always-on-top, frameless translucent desktop floating lyrics bar synced to LyricsModel &
/// PlaybackController. Features dual-layer outgoing/incoming fluid crossfade transitions,
/// staggered translation entrance, micro-lift karaoke word sweep with accent glow, breathing
/// wave interlude dots, and a frosted hover capsule that never jerks the lyric baseline.
Window {
    id: win

    property real smoothPosition: PlaybackController.position
    property bool fontSizeToastVisible: false

    // Incoming active line motion state
    property real inOpacity: 1.0
    property real inSlideY: 0.0
    property real inScale: 1.0
    property real inBlur: 0.0
    property real subOpacity: 1.0
    property real subSlideY: 0.0

    // Outgoing ghost line snapshot for smooth crossfade-out while the new line glides in
    property string outPrimaryText: ""
    property string outPrimaryFont: Theme.fontFamily
    property string outSubText: ""
    property string outSubFont: Theme.fontFamily
    property bool outSubIsNext: false
    property string outRomajiText: ""
    property real outStartOpacity: 0.92
    property real outOpacity: 0.0
    property real outSlideY: 0.0
    property real outScale: 1.0
    property real outBlur: 0.0
    property int lastCommittedIndex: -999
    property string lastCommittedPrimary: ""
    property string lastCommittedPrimaryFont: Theme.fontFamily
    property string lastCommittedSub: ""
    property string lastCommittedSubFont: Theme.fontFamily
    property bool lastCommittedSubIsNext: false
    property string lastCommittedRomaji: ""

    readonly property real lyricPosition: win.smoothPosition + LyricsModel.offsetMs / 1000.0
    readonly property int activeIndex: LyricsModel.hasLyrics && LyricsModel.synced && LyricsModel.count > 0
        ? LyricsModel.lineIndexAt(win.smoothPosition) : -1

    // Drive desktop karaoke sweep, interlude breathing, and line changes at native display refresh rate.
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
            win.lastCommittedIndex = -999;
            lineTransitionAnim.stop();
            win.outOpacity = 0.0;
            win.outBlur = 0.0;
            win.outPrimaryText = "";
            win.inOpacity = 1.0;
            win.inSlideY = 0.0;
            win.inScale = 1.0;
            win.inBlur = 0.0;
            win.subOpacity = 1.0;
            win.subSlideY = 0.0;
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
    readonly property real activeLineStartSec: activeLine.startSeconds ? Number(activeLine.startSeconds) : 0.0
    readonly property real activeLineDurSec: {
        const s0 = activeLineStartSec;
        let s1 = activeLine.endSeconds ? Number(activeLine.endSeconds) : 0.0;
        if (s1 <= s0 + 0.05 && nextLine.startSeconds)
            s1 = Number(nextLine.startSeconds);
        const raw = s1 > s0 + 0.05 ? (s1 - s0) : 3.0;
        return Math.max(0.2, raw / Math.max(0.25, PlaybackController.speed));
    }
    readonly property real activeLineProgress: {
        if (!LyricsModel.hasLyrics || !LyricsModel.synced || activeIndex < 0)
            return 0.0;
        const s0 = activeLineStartSec;
        let s1 = activeLine.endSeconds ? Number(activeLine.endSeconds) : 0.0;
        if (s1 <= s0 + 0.05 && nextLine.startSeconds)
            s1 = Number(nextLine.startSeconds);
        const span = Math.max(0.25, s1 > s0 + 0.05 ? (s1 - s0) : 3.0);
        return Math.max(0.0, Math.min(1.0, (win.lyricPosition - s0) / span));
    }
    // Continuous adaptive pace scalar (1.0 on normal lines >= 1.75s, smoothly scales down to 0.42 on fast rap)
    readonly property real paceScale: Math.max(0.42, Math.min(1.0, (activeLineDurSec - 0.30) / 1.45))
    readonly property int outFadeMs: Math.round(440 * paceScale)
    readonly property int outMoveMs: Math.round(480 * paceScale)
    readonly property int inDelayMs: Math.round(55 * paceScale)
    readonly property int inFadeMs: Math.round(460 * paceScale)
    readonly property int inMoveMs: Math.round(560 * paceScale)
    readonly property int subDelayMs: Math.round(125 * paceScale)
    readonly property int subFadeMs: Math.round(440 * paceScale)
    readonly property int subMoveMs: Math.round(520 * paceScale)
    readonly property real slideDist: Math.round(26 * (0.65 + 0.35 * paceScale))
    readonly property real subSlideDist: Math.round(16 * (0.65 + 0.35 * paceScale))

    onActiveIndexChanged: {
        const prevIdx = win.lastCommittedIndex;
        const prevPrimary = win.lastCommittedPrimary;
        const prevPrimaryFont = win.lastCommittedPrimaryFont;
        const prevSub = win.lastCommittedSub;
        const prevSubFont = win.lastCommittedSubFont;
        const prevSubIsNext = win.lastCommittedSubIsNext;
        const prevRomaji = win.lastCommittedRomaji;
        const prevVisibleOp = Math.min(0.96, Math.max(0.0, win.inOpacity));

        win.lastCommittedIndex = win.activeIndex;
        win.lastCommittedPrimary = win.isInterlude ? "" : win.primaryText;
        win.lastCommittedPrimaryFont = win.primaryFont;
        win.lastCommittedSub = win.isInterlude ? "" : win.subText;
        win.lastCommittedSubFont = win.subFont;
        win.lastCommittedSubIsNext = win.subIsNextPreview;
        win.lastCommittedRomaji = win.romajiText;

        if (!win.visible || Motion.reduceMotion) {
            lineTransitionAnim.stop();
            win.outOpacity = 0.0;
            win.outBlur = 0.0;
            win.inOpacity = 1.0;
            win.inSlideY = 0.0;
            win.inScale = 1.0;
            win.inBlur = 0.0;
            win.subOpacity = 1.0;
            win.subSlideY = 0.0;
            return;
        }

        if (prevIdx !== -999 && prevPrimary !== "" && prevVisibleOp > 0.05) {
            win.outPrimaryText = prevPrimary;
            win.outPrimaryFont = prevPrimaryFont;
            win.outSubText = prevSub;
            win.outSubFont = prevSubFont;
            win.outSubIsNext = prevSubIsNext;
            win.outRomajiText = prevRomaji;
            win.outStartOpacity = prevVisibleOp;
            win.outOpacity = prevVisibleOp;
            win.outSlideY = 0.0;
            win.outScale = 1.0;
            win.outBlur = 0.0;
        } else {
            win.outPrimaryText = "";
            win.outStartOpacity = 0.0;
            win.outOpacity = 0.0;
            win.outBlur = 0.0;
        }

        // Prime incoming state synchronously before animation ticks to eliminate any 1-frame snap/flash.
        win.inOpacity = 0.0;
        win.inSlideY = win.slideDist;
        win.inScale = 0.955;
        win.inBlur = 0.34;
        win.subOpacity = 0.0;
        win.subSlideY = win.subSlideDist;
        lineTransitionAnim.restart();
    }

    ParallelAnimation {
        id: lineTransitionAnim

        // Outgoing ghost drifts upward, softens into shallow depth-of-field blur, and melts away
        ParallelAnimation {
            NumberAnimation {
                target: win
                property: "outOpacity"
                from: win.outStartOpacity
                to: 0.0
                duration: win.outFadeMs
                easing.type: Easing.InOutSine
            }
            NumberAnimation {
                target: win
                property: "outSlideY"
                from: 0.0
                to: -win.slideDist * 0.92
                duration: win.outMoveMs
                easing.type: Easing.BezierSpline
                easing.bezierCurve: [0.34, 0.0, 0.24, 1.0, 1.0, 1.0]
            }
            NumberAnimation {
                target: win
                property: "outScale"
                from: 1.0
                to: 0.945
                duration: win.outMoveMs
                easing.type: Easing.InOutSine
            }
            NumberAnimation {
                target: win
                property: "outBlur"
                from: 0.0
                to: 0.42
                duration: win.outFadeMs
                easing.type: Easing.InOutSine
            }
        }

        // Incoming active line breathes in softly after a brief lift-off lead, pulling smoothly into crisp focus
        SequentialAnimation {
            PauseAnimation { duration: win.inDelayMs }
            ParallelAnimation {
                NumberAnimation {
                    target: win
                    property: "inOpacity"
                    from: 0.0
                    to: 1.0
                    duration: win.inFadeMs
                    easing.type: Easing.InOutSine
                }
                NumberAnimation {
                    target: win
                    property: "inSlideY"
                    from: win.slideDist
                    to: 0.0
                    duration: win.inMoveMs
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: [0.26, 0.08, 0.22, 1.0, 1.0, 1.0]
                }
                NumberAnimation {
                    target: win
                    property: "inScale"
                    from: 0.955
                    to: 1.0
                    duration: win.inMoveMs
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: [0.26, 0.08, 0.22, 1.0, 1.0, 1.0]
                }
                NumberAnimation {
                    target: win
                    property: "inBlur"
                    from: 0.34
                    to: 0.0
                    duration: win.inFadeMs
                    easing.type: Easing.OutCubic
                }
            }
        }

        // Staggered translation / next-line preview glides gently in beneath the hero line
        SequentialAnimation {
            PauseAnimation { duration: win.subDelayMs }
            ParallelAnimation {
                NumberAnimation {
                    target: win
                    property: "subOpacity"
                    from: 0.0
                    to: 1.0
                    duration: win.subFadeMs
                    easing.type: Easing.InOutSine
                }
                NumberAnimation {
                    target: win
                    property: "subSlideY"
                    from: win.subSlideDist
                    to: 0.0
                    duration: win.subMoveMs
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: [0.26, 0.08, 0.22, 1.0, 1.0, 1.0]
                }
            }
        }
    }

    readonly property color accentTint: PlaybackController.hasCoverAccent
        ? Qt.lighter(PlaybackController.coverAccent, 1.20) : Theme.darkPalette.accent
    readonly property bool controlsShown: !AppSettings.desktopLyricsLocked && hoverHandler.hovered

    // Keep window height stable across 1-line and 2-line lyrics so verticalCenter never jolts on line switch.
    readonly property int baseWinHeight: Math.max(180, Math.round(AppSettings.desktopLyricsFontSize * 4.5 + (romajiText !== "" ? 30 : 0) + 74))
    width: Math.min(1040, Math.max(520, (Screen.desktopAvailableWidth > 0 ? Screen.desktopAvailableWidth : 1920) - 48))
    height: baseWinHeight
    flags: Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.Tool
    transientParent: null
    color: "transparent"
    visible: AppSettings.desktopLyricsOpen
    title: qsTr("Desktop Lyrics")

    function isPointOnAnyScreen(px: real, py: real): bool {
        return AppSettings.isPointOnAnyScreen(Math.round(px + 120), Math.round(py + 24));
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
        win.lastCommittedIndex = win.activeIndex;
        win.lastCommittedPrimary = win.isInterlude ? "" : win.primaryText;
        win.lastCommittedPrimaryFont = win.primaryFont;
        win.lastCommittedSub = win.isInterlude ? "" : win.subText;
        win.lastCommittedSubFont = win.subFont;
        win.lastCommittedSubIsNext = win.subIsNextPreview;
        win.lastCommittedRomaji = win.romajiText;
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
                GradientStop { position: 0.0; color: Qt.rgba(16 / 255, 18 / 255, 26 / 255, 0.86) }
                GradientStop { position: 1.0; color: Qt.rgba(10 / 255, 12 / 255, 18 / 255, 0.80) }
            }
            border.width: 1
            border.color: Qt.rgba(win.accentTint.r, win.accentTint.g, win.accentTint.b, 0.36)
            opacity: win.controlsShown ? 1.0 : 0.0
            scale: win.controlsShown ? 1.0 : 0.985

            Behavior on opacity {
                NumberAnimation { duration: Motion.reduceMotion ? 0 : 200; easing.type: Easing.OutCubic }
            }
            Behavior on scale {
                NumberAnimation { duration: Motion.reduceMotion ? 0 : 220; easing.type: Easing.OutCubic }
            }

            // Subtle ambient cover tint wash across top edge
            Rectangle {
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                height: 44
                radius: Theme.radius.r20
                gradient: Gradient {
                    GradientStop { position: 0.0; color: Qt.rgba(win.accentTint.r, win.accentTint.g, win.accentTint.b, 0.14) }
                    GradientStop { position: 1.0; color: "transparent" }
                }
            }

            // Subtle top specular highlight hairline
            Rectangle {
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: Theme.radius.r20
                anchors.rightMargin: Theme.radius.r20
                height: 1
                color: Qt.rgba(1, 1, 1, 0.16)
            }
        }

        // Native drag anywhere on the lyric canvas when unlocked.
        MouseArea {
            anchors.fill: parent
            enabled: !AppSettings.desktopLyricsLocked
            cursorShape: Qt.SizeAllCursor
            onPressed: win.startSystemMove()
        }

        // Hover toolbar: glides gently into the reserved top slot without moving the lyrics below.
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
            transform: Translate {
                y: win.controlsShown ? 0 : -6
                Behavior on y {
                    NumberAnimation { duration: Motion.reduceMotion ? 0 : 200; easing.type: Easing.OutCubic }
                }
            }

            Behavior on opacity {
                NumberAnimation { duration: Motion.reduceMotion ? 0 : 180; easing.type: Easing.OutCubic }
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
                    elide: Text.ElideRight
                }
            }

            Row {
                id: actionRow
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.spacing.s2

                IconButton {
                    anchors.verticalCenter: parent.verticalCenter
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
                    anchors.verticalCenter: parent.verticalCenter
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
                    anchors.verticalCenter: parent.verticalCenter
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
                    anchors.verticalCenter: parent.verticalCenter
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
                    anchors.verticalCenter: parent.verticalCenter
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

        // Rock-steady centered lyric stage (reserved top clearance so hovering toolbar never jerks lyrics)
        Item {
            id: lyricStage
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.leftMargin: Theme.spacing.s24
            anchors.rightMargin: Theme.spacing.s24
            anchors.top: toolbar.bottom
            anchors.bottom: parent.bottom
            anchors.topMargin: 2
            anchors.bottomMargin: Theme.spacing.s8

            // Outgoing ghost lyric layer: floats upward & fades smoothly while the next line arrives
            Column {
                id: outgoingStack
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.spacing.s4
                visible: win.outOpacity > 0.01 && win.outPrimaryText !== ""
                opacity: win.outOpacity
                scale: win.outScale
                transformOrigin: Item.Center
                transform: Translate { y: win.outSlideY }

                layer.enabled: visible
                layer.smooth: true
                layer.effect: MultiEffect {
                    blurEnabled: !Motion.reduceMotion
                    blurMax: 16
                    blur: win.outBlur
                    shadowEnabled: true
                    shadowColor: Qt.rgba(0, 0, 0, 0.82)
                    shadowBlur: 0.45
                    shadowHorizontalOffset: 0
                    shadowVerticalOffset: 2
                    shadowScale: 1.0
                }

                Text {
                    width: parent.width
                    visible: win.outRomajiText.length > 0
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    maximumLineCount: 2
                    elide: Text.ElideRight
                    text: win.outRomajiText
                    font.family: Theme.fontFamily
                    font.pixelSize: Math.max(12, Math.round(AppSettings.desktopLyricsFontSize * 0.46))
                    font.weight: Font.Medium
                    font.letterSpacing: 0.4
                    textFormat: Text.PlainText
                    color: Qt.rgba(0.92, 0.95, 1.0, 0.78)
                }

                Text {
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    maximumLineCount: 2
                    elide: Text.ElideRight
                    fontSizeMode: Text.HorizontalFit
                    minimumPixelSize: Math.max(15, Math.round(AppSettings.desktopLyricsFontSize * 0.62))
                    text: win.outPrimaryText
                    font.family: win.outPrimaryFont
                    font.pixelSize: AppSettings.desktopLyricsFontSize
                    font.weight: Font.Bold
                    font.letterSpacing: -0.3
                    lineHeight: 1.18
                    textFormat: Text.PlainText
                    color: "#FFFFFF"
                }

                Text {
                    width: parent.width
                    visible: win.outSubText.length > 0
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    maximumLineCount: 2
                    elide: Text.ElideRight
                    fontSizeMode: Text.HorizontalFit
                    minimumPixelSize: 12
                    text: win.outSubText
                    font.family: win.outSubFont
                    font.pixelSize: Math.max(13, Math.round(AppSettings.desktopLyricsFontSize * (win.outSubIsNext ? 0.56 : 0.60)))
                    font.weight: Font.Medium
                    lineHeight: 1.2
                    textFormat: Text.PlainText
                    color: win.outSubIsNext
                        ? Qt.rgba(0.88, 0.92, 1.0, 0.52)
                        : Qt.rgba(1.0, 1.0, 1.0, 0.80)
                }
            }

            // Active incoming lyric layer with soft optical shadow
            Column {
                id: lyricStack
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.spacing.s4
                opacity: win.inOpacity
                scale: win.inScale
                transformOrigin: Item.Center
                transform: Translate { y: win.inSlideY }

                // Soft multi-pass optical drop shadow + cinema focus-pull blur
                layer.enabled: true
                layer.smooth: true
                layer.effect: MultiEffect {
                    blurEnabled: !Motion.reduceMotion
                    blurMax: 16
                    blur: win.inBlur
                    shadowEnabled: true
                    shadowColor: Qt.rgba(0, 0, 0, 0.88)
                    shadowBlur: 0.48
                    shadowHorizontalOffset: 0
                    shadowVerticalOffset: 2
                    shadowScale: 1.0
                }

                // Organic breathing-wave interlude capsules
                Row {
                    anchors.horizontalCenter: parent.horizontalCenter
                    visible: win.isInterlude
                    spacing: Theme.spacing.s12

                    Repeater {
                        model: 3

                        delegate: Rectangle {
                            id: interludeDot
                            required property int index
                            readonly property real startS: win.activeLine.startSeconds ? win.activeLine.startSeconds : 0
                            readonly property real endS: win.activeLine.endSeconds ? win.activeLine.endSeconds : 1
                            readonly property real progress: Math.max(0.0, Math.min(1.0, (win.lyricPosition - startS) / Math.max(0.1, endS - startS)))
                            readonly property real dotWeight: Math.max(0.0, Math.min(1.0, progress * 3 - index))
                            readonly property real wave: Motion.reduceMotion ? 0.5
                                : (0.5 + 0.5 * Math.sin(win.smoothPosition * 3.1 - index * 0.95))

                            width: 10 + 4 * wave * (0.4 + 0.6 * dotWeight)
                            height: 10
                            radius: 5
                            color: Qt.tint("#FFFFFF", Qt.rgba(win.accentTint.r, win.accentTint.g, win.accentTint.b, dotWeight * 0.85))
                            opacity: 0.34 + 0.48 * dotWeight + 0.18 * wave
                            scale: 0.88 + 0.20 * dotWeight + 0.08 * wave
                            transform: Translate { y: Motion.reduceMotion ? 0 : (-2.5 * interludeDot.wave) }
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
                    color: Qt.rgba(0.92, 0.95, 1.0, 0.86)
                }

                // Per-word karaoke sweep line with micro-lift + subtle accent glow
                Item {
                    width: parent.width
                    height: Math.round(karaokeRow.implicitHeight * karaokeRow.scale) + 6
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
                                readonly property real activeArc: Motion.reduceMotion ? 0.0 : Math.sin(sweep * Math.PI)

                                width: baseWord.implicitWidth
                                height: baseWord.implicitHeight
                                scale: 1.0 + 0.032 * activeArc
                                transformOrigin: Item.Bottom
                                transform: Translate { y: -2.2 * kWord.activeArc }

                                Text {
                                    id: baseWord
                                    text: kWord.modelData.text
                                    font.family: win.primaryFont
                                    font.pixelSize: AppSettings.desktopLyricsFontSize
                                    font.weight: Font.Bold
                                    font.letterSpacing: -0.3
                                    textFormat: Text.PlainText
                                    color: Qt.rgba(1, 1, 1, 0.50)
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
                                        color: kWord.activeArc > 0.12
                                            ? Qt.tint("#FFFFFF", Qt.rgba(win.accentTint.r, win.accentTint.g, win.accentTint.b, 0.28 * kWord.activeArc))
                                            : "#FFFFFF"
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

                // Translation line OR subtle dual-line next-lyric preview (staggered entrance)
                Text {
                    width: parent.width
                    visible: !win.isInterlude && win.subText.length > 0
                    opacity: win.subOpacity
                    transform: Translate { y: win.subSlideY }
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
                        ? Qt.rgba(0.88, 0.92, 1.0, 0.58)
                        : Qt.rgba(1.0, 1.0, 1.0, 0.88)
                }

                // Ultra-subtle synced line progress breath bar (gives standard LRC lines a live pulse)
                Item {
                    visible: !win.isInterlude && !win.hasWords && LyricsModel.hasLyrics && LyricsModel.synced && win.activeIndex >= 0
                    width: parent.width
                    height: 6

                    Rectangle {
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.bottom: parent.bottom
                        width: Math.min(parent.width * 0.36, 180)
                        height: 2.5
                        radius: 1.25
                        color: Qt.rgba(1, 1, 1, 0.14)

                        Rectangle {
                            anchors.left: parent.left
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            width: parent.width * win.activeLineProgress
                            radius: parent.radius
                            color: Qt.rgba(win.accentTint.r, win.accentTint.g, win.accentTint.b, 0.78)
                        }
                    }
                }
            }
        }
    }
}
