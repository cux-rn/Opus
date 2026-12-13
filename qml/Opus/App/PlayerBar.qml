// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import Opus.Design

/// The floating glass capsule with transport controls (DESIGN_SYSTEM §9.1), bound to
/// PlaybackController.
Item {
    id: bar

    required property Item backdrop
    readonly property bool active: PlaybackController.hasTrack
    readonly property bool compactBar: bar.width < 780
    property real lastVolume: 0.8
    /// The Up Next panel is open (the queue button shows it).
    property bool queueOpen: false
    /// The Signal Path panel is open.
    property bool signalPathOpen: false
    /// The Playback Speed popover is open.
    property bool speedOpen: false
    /// The Equalizer popover is open.
    property bool eqOpen: false
    /// The full-window Now Playing view is open.
    property bool nowPlayingOpen: false
    /// Temporarily hides the mini cover while the shared-element transition is in flight.
    property bool coverHiddenForTransition: false
    readonly property Item coverTarget: cover
    readonly property color kiaiAccent: PlaybackController.hasCoverAccent ? PlaybackController.coverAccent : Theme.color.accent
    readonly property bool kiaiGlow: PlaybackController.kiaiActive && PlaybackController.playing && !Motion.reduceMotion

    signal queueToggled()
    signal signalPathToggled()
    signal speedToggled()
    signal eqToggled()
    signal nowPlayingRequested()
    signal addToPlaylistRequested()

    implicitHeight: 64

    function formatTime(seconds: real): string {
        const s = Math.max(0, Math.floor(seconds));
        const m = Math.floor(s / 60);
        const rest = s % 60;
        return m + ":" + (rest < 10 ? "0" : "") + rest;
    }

    function speedLabel(speed: real, pitchSt: real): string {
        const parts = [];
        if (Math.abs(speed - 1.0) >= 0.005)
            parts.push(speed.toFixed(2) + "×");
        if (Math.abs(pitchSt) >= 0.05)
            parts.push((pitchSt > 0 ? "+" : "−") + Math.abs(pitchSt).toFixed(1) + "st");
        return parts.length > 0 ? parts.join(" ") : speed.toFixed(2) + "×";
    }

    Rectangle {
        // Soft drop shadow: a blurred copy would cost a live pass, so use an offset layer.
        anchors.fill: parent
        anchors.topMargin: Theme.spacing.s8
        radius: height / 2
        color: Theme.color.shadow
        opacity: 0.35
        scale: 0.98
    }

    // Subtle Kiai ambient under-glow hugging the floating capsule in the track's cover accent
    Rectangle {
        anchors.fill: parent
        anchors.margins: -3
        radius: height / 2
        color: Qt.rgba(bar.kiaiAccent.r, bar.kiaiAccent.g, bar.kiaiAccent.b, Theme.dark ? 0.14 : 0.08)
        opacity: bar.kiaiGlow ? 1.0 : 0.0
        visible: opacity > 0.01

        Behavior on opacity {
            NumberAnimation { duration: 320; easing.type: Easing.OutCubic }
        }
    }

    Material {
        anchors.fill: parent
        backdrop: bar.backdrop
        spec: Theme.material.regular
        radius: height / 2
    }

    // Crisp luminous Kiai rim sheen around the floating glass capsule
    Rectangle {
        anchors.fill: parent
        radius: height / 2
        color: "transparent"
        border.width: 1
        border.color: Qt.rgba(bar.kiaiAccent.r, bar.kiaiAccent.g, bar.kiaiAccent.b, Theme.dark ? 0.56 : 0.40)
        opacity: bar.kiaiGlow ? 1.0 : 0.0
        visible: opacity > 0.01

        Behavior on opacity {
            NumberAnimation { duration: 280; easing.type: Easing.OutCubic }
        }
    }

    // Whisper-thin top specular accent catch across the capsule during Kiai
    Rectangle {
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: 32
        anchors.rightMargin: 32
        anchors.topMargin: 1
        height: 1
        opacity: bar.kiaiGlow ? (Theme.dark ? 0.72 : 0.45) : 0.0
        visible: opacity > 0.01
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0.0; color: "transparent" }
            GradientStop { position: 0.5; color: bar.kiaiAccent }
            GradientStop { position: 1.0; color: "transparent" }
        }

        Behavior on opacity {
            NumberAnimation { duration: 280; easing.type: Easing.OutCubic }
        }
    }

    Row {
        id: transport
        anchors.left: parent.left
        anchors.leftMargin: Theme.spacing.s12
        anchors.verticalCenter: parent.verticalCenter
        spacing: Theme.spacing.s2

        IconButton {
            anchors.verticalCenter: parent.verticalCenter
            iconName: "previous"
            accessibleName: qsTr("Previous")
            enabled: bar.active
            onClicked: PlaybackController.previous()
        }
        Item {
            id: playBtnWrap
            anchors.verticalCenter: parent.verticalCenter
            width: 42
            height: 42
            readonly property bool loading: PluginManager.onlineTrackResolving || PlaybackController.buffering

            Rectangle {
                id: loadingRing
                anchors.centerIn: parent
                width: 38
                height: 38
                radius: 19
                color: "transparent"
                border.width: 2
                border.color: Theme.color.accent
                visible: playBtnWrap.loading
                opacity: 0.75

                SequentialAnimation on opacity {
                    running: loadingRing.visible && !Motion.reduceMotion
                    loops: Animation.Infinite
                    NumberAnimation { from: 0.25; to: 0.9; duration: 650; easing.type: Easing.InOutSine }
                    NumberAnimation { from: 0.9; to: 0.25; duration: 650; easing.type: Easing.InOutSine }
                }
            }

            IconButton {
                anchors.fill: parent
                iconSize: 26
                iconName: PlaybackController.playing ? "pause" : "play"
                accessibleName: PlaybackController.playing ? qsTr("Pause") : qsTr("Play")
                enabled: bar.active
                onClicked: PlaybackController.togglePlay()
            }
        }
        IconButton {
            anchors.verticalCenter: parent.verticalCenter
            iconName: "next"
            accessibleName: qsTr("Next")
            enabled: bar.active
            onClicked: PlaybackController.next()
        }
    }

    Item {
        id: lcd
        anchors.left: transport.right
        anchors.leftMargin: Theme.spacing.s12
        anchors.right: tools.left
        anchors.rightMargin: Theme.spacing.s12
        anchors.top: parent.top
        anchors.bottom: parent.bottom

        Spring {
            id: coverHoverScale
            spec: Motion.snappy
            target: coverClickArea.pressed ? 0.95 : (coverClickArea.containsMouse && bar.active ? 1.04 : 1.0)
        }

        Artwork {
            id: cover
            anchors.verticalCenter: parent.verticalCenter
            width: 44
            height: 44
            radius: Theme.radius.r8
            crossfade: true
            opacity: bar.coverHiddenForTransition ? 0.0 : 1.0
            scale: Motion.reduceMotion ? 1.0 : coverHoverScale.value
            source: PlaybackController.artwork

            // Subtle Apple Music expand-chevron veil when hovering the mini cover
            Rectangle {
                anchors.fill: parent
                radius: cover.radius
                color: Qt.rgba(0, 0, 0, 0.36)
                opacity: (bar.active && coverClickArea.containsMouse) ? 1.0 : 0.0
                visible: opacity > 0.01

                Behavior on opacity {
                    NumberAnimation { duration: Motion.reduceMotion ? 0 : Motion.durationMicro; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
                }

                Icon {
                    anchors.centerIn: parent
                    name: "chevronUp"
                    size: 18
                    color: "#FFFFFF"
                }
            }
        }

        // Clicking cover or song title opens Now Playing (DESIGN_SYSTEM §9.1).
        MouseArea {
            id: coverClickArea
            anchors.left: cover.left
            anchors.right: text.right
            anchors.top: parent.top
            anchors.bottom: seekBar.top
            enabled: bar.active
            hoverEnabled: true
            cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
            onClicked: bar.nowPlayingRequested()
        }

        Tooltip {
            target: cover
            text: bar.active ? qsTr("Now Playing and Lyrics") : ""
            hovered: coverClickArea.containsMouse
            suppressed: coverClickArea.pressed
        }

        property real metaOpacity: 1.0
        property real metaSlideY: 0.0

        ParallelAnimation {
            id: barTrackAnim
            NumberAnimation {
                target: lcd
                property: "metaOpacity"
                from: 0.0
                to: 1.0
                duration: 220
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Motion.easeStandard
            }
            NumberAnimation {
                target: lcd
                property: "metaSlideY"
                from: 4.0
                to: 0.0
                duration: 240
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Motion.easeStandard
            }
        }

        Connections {
            target: PlaybackController
            function onTrackChanged(): void {
                if (bar.visible && !Motion.reduceMotion)
                    barTrackAnim.restart();
            }
        }

        Column {
            id: text
            anchors.left: cover.right
            anchors.leftMargin: Theme.spacing.s12
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.topMargin: Theme.spacing.s8
            opacity: lcd.metaOpacity
            transform: Translate { y: lcd.metaSlideY }

            // The title and its face change on the same signal, in no fixed order. The text waits
            // (empty) until the applied face (`font.family`, which Label derives from `family` in a
            // binding of its own) has caught up, so a Japanese title is never laid out once in the
            // previous face: that starts Qt's system font fallback search, 0.1-0.2 s before the
            // first frame (DESIGN_SYSTEM §3.1).
            Label {
                width: parent.width
                family: bar.active ? PlaybackController.titleFont : ""
                text: !bar.active ? qsTr("Not playing")
                    : font.family === PlaybackController.titleFont ? PlaybackController.title : ""
                textStyle: Theme.typography.calloutStrong
            }
            Item {
                width: parent.width
                height: artistLabel.height

                Label {
                    id: artistLabel
                    anchors.left: parent.left
                    anchors.right: format.left
                    anchors.rightMargin: Theme.spacing.s8
                    family: bar.active ? PlaybackController.artistFont : ""
                    // Waits for its face like the title above.
                    text: !bar.active ? qsTr("Pick a song to start")
                        : font.family === PlaybackController.artistFont ? PlaybackController.artist : ""
                    textStyle: Theme.typography.caption
                    color: Theme.color.labelSecondary
                }
                Label {
                    id: format
                    anchors.right: parent.right
                    width: Math.min(implicitWidth, Math.max(0, Math.floor(parent.width * 0.56)))
                    elide: Text.ElideRight
                    visible: bar.active || PluginManager.onlineTrackResolving
                    readonly property string sourceTag: {
                        const src = PlaybackController.sourcePlatform;
                        if (src === "")
                            return "";
                        return PlaybackController.isOnlineStreamCached
                            ? (src + " · " + qsTr("Cached"))
                            : src;
                    }
                    text: {
                        if (PluginManager.onlineTrackResolving)
                            return qsTr("Resolving…");
                        if (PlaybackController.buffering)
                            return qsTr("Buffering…");
                        return PlaybackController.formatText;
                    }
                    textStyle: Theme.typography.caption
                    color: (PluginManager.onlineTrackResolving || PlaybackController.buffering)
                        ? Theme.color.accent
                        : (PlaybackController.bitPerfect ? Theme.color.success : Theme.color.labelTertiary)

                    MouseArea {
                        id: formatArea
                        anchors.fill: parent
                        anchors.margins: -Theme.spacing.s4
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: bar.signalPathToggled()
                    }

                    Tooltip {
                        target: format
                        text: format.sourceTag !== ""
                            ? (format.sourceTag + " · " + qsTr("Signal Path"))
                            : qsTr("Signal Path")
                        hovered: formatArea.containsMouse
                        suppressed: formatArea.pressed
                    }
                }
            }
        }

        Slider {
            id: seekBar
            anchors.left: text.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.bottomMargin: Theme.spacing.s4
            height: 12
            restThickness: 3
            hoverThickness: 5
            fillColor: bar.kiaiGlow ? bar.kiaiAccent : Theme.color.labelSecondary
            enabled: bar.active && PlaybackController.duration > 0 && !PlaybackController.liveStream
            value: PlaybackController.duration > 0 ? PlaybackController.position / PlaybackController.duration : 0
            accessibleName: qsTr("Playback position")
            onCommitted: v => PlaybackController.seek(v * PlaybackController.duration)

            // Subtle Kiai climax markers nestled cleanly beneath the mini scrubber
            Repeater {
                model: PlaybackController.duration > 0 ? PlaybackController.kiaiIntervals : []

                delegate: Rectangle {
                    id: miniKiaiBand
                    required property var modelData
                    readonly property real sFrac: Math.max(0, Math.min(1, Number(modelData.start) / Math.max(0.01, PlaybackController.duration)))
                    readonly property real eFrac: Math.max(sFrac, Math.min(1, Number(modelData.end) / Math.max(0.01, PlaybackController.duration)))
                    anchors.bottom: parent.bottom
                    height: 2
                    radius: 1
                    x: sFrac * seekBar.width
                    width: Math.max(2, (eFrac - sFrac) * seekBar.width)
                    color: bar.kiaiAccent
                    opacity: bar.kiaiGlow ? 0.78 : 0.42
                }
            }
        }

        // Elapsed and remaining time at the ends of the bar, while it is hovered or dragged.
        Label {
            anchors.left: seekBar.left
            anchors.bottom: seekBar.top
            opacity: seekBar.hovered || seekBar.dragging ? 1 : 0
            text: bar.formatTime(seekBar.shownValue * PlaybackController.duration)
            textStyle: Theme.typography.caption
            tabularNumbers: true
            color: Theme.color.labelSecondary

            Behavior on opacity {
                NumberAnimation { duration: Motion.durationShort; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
            }
        }
        Label {
            anchors.right: seekBar.right
            anchors.bottom: seekBar.top
            opacity: seekBar.hovered || seekBar.dragging ? 1 : 0
            text: "−" + bar.formatTime((1 - seekBar.shownValue) * PlaybackController.duration)
            textStyle: Theme.typography.caption
            tabularNumbers: true
            color: Theme.color.labelSecondary

            Behavior on opacity {
                NumberAnimation { duration: Motion.durationShort; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
            }
        }
    }

    Row {
        id: tools
        anchors.right: parent.right
        anchors.rightMargin: Theme.spacing.s16
        anchors.verticalCenter: parent.verticalCenter
        spacing: Theme.spacing.s4

        LoveButton {
            readonly property string cloudPluginId: String(PluginManager.activeOnlineTrack.pluginId ?? "")
            readonly property string cloudTrackId: String(PluginManager.activeOnlineTrack.id ?? "")
            readonly property bool useCloudLike: bar.active && cloudPluginId !== "" && cloudTrackId !== ""
                && PluginManager.pluginSupportsCloudLike(cloudPluginId)
            readonly property bool isEphemeralPath: {
                const p = PlaybackController.currentPath.replace(/\\/g, "/").toLowerCase();
                return p.startsWith("http://") || p.startsWith("https://")
                    || p.startsWith("online://") || p.indexOf("/cache/streams/") >= 0;
            }
            anchors.verticalCenter: parent.verticalCenter
            enabled: bar.active && (useCloudLike || !isEphemeralPath)
            loved: useCloudLike
                ? (PluginManager.cloudLikesVersion >= 0 && PluginManager.isCloudTrackLiked(cloudPluginId, cloudTrackId))
                : (bar.active && !isEphemeralPath && UserLibrary.revision >= 0 && UserLibrary.isLoved(PlaybackController.currentPath))
            onToggled: {
                if (useCloudLike) {
                    PluginManager.toggleCloudTrackLike(PluginManager.activeOnlineTrack);
                } else if (!isEphemeralPath) {
                    UserLibrary.toggleLove(PlaybackController.currentPath);
                }
            }
        }
        IconButton {
            readonly property string canonicalPath: PluginManager.activeOnlineTrackKey !== ""
                ? PluginManager.activeOnlineTrackKey
                : PlaybackController.currentPath
            readonly property bool canAddToPlaylist: bar.active
                && (PluginManager.activeOnlineTrackKey !== ""
                    || (!PlaybackController.currentPath.startsWith("http://")
                        && !PlaybackController.currentPath.startsWith("https://")))
            readonly property bool inAnyPlaylist: canAddToPlaylist && UserLibrary.revision >= 0
                && UserLibrary.trackPlaylistCount(canonicalPath) > 0
            anchors.verticalCenter: parent.verticalCenter
            enabled: canAddToPlaylist
            iconName: "playlist"
            iconColor: inAnyPlaylist ? Theme.color.accent : Theme.color.labelSecondary
            highlighted: inAnyPlaylist
            accessibleName: qsTr("Add to Playlist")
            onClicked: bar.addToPlaylistRequested()
        }
        IconButton {
            visible: !bar.compactBar
            anchors.verticalCenter: parent.verticalCenter
            iconName: "shuffle"
            iconColor: Theme.color.labelSecondary
            highlighted: PlaybackController.shuffle
            accessibleName: PlaybackController.shuffle ? qsTr("Shuffle is on") : qsTr("Shuffle is off")
            onClicked: PlaybackController.shuffle = !PlaybackController.shuffle
        }
        IconButton {
            id: repeatButton
            visible: !bar.compactBar
            anchors.verticalCenter: parent.verticalCenter
            iconName: "repeat"
            iconColor: Theme.color.labelSecondary
            highlighted: PlaybackController.repeatMode !== 0
            accessibleName: PlaybackController.repeatMode === 1 ? qsTr("Repeat all")
                : PlaybackController.repeatMode === 2 ? qsTr("Repeat one") : qsTr("Repeat is off")
            onClicked: PlaybackController.repeatMode = (PlaybackController.repeatMode + 1) % 3

            // Repeat one: a small "1" on the icon.
            Label {
                id: repeatOneBadge
                anchors.right: parent.right
                anchors.rightMargin: Theme.spacing.s4
                anchors.top: parent.top
                anchors.topMargin: Theme.spacing.s4
                opacity: PlaybackController.repeatMode === 2 ? 1.0 : 0.0
                visible: opacity > 0.01
                scale: Motion.reduceMotion ? 1.0 : (0.82 + 0.18 * repeatOneBadge.opacity)
                text: "1"
                textStyle: Theme.typography.micro
                color: Theme.color.accent

                Behavior on opacity {
                    NumberAnimation {
                        duration: Motion.reduceMotion ? 0 : Motion.durationMicro
                        easing.type: Easing.BezierSpline
                        easing.bezierCurve: Motion.easeStandard
                    }
                }
            }
        }
        // Live A-B loop status pill: click to clear loop immediately.
        Rectangle {
            id: abLoopPill
            readonly property bool shown: !bar.compactBar && PlaybackController.loopA >= 0 && PlaybackController.loopB > PlaybackController.loopA
            anchors.verticalCenter: parent.verticalCenter
            opacity: shown ? 1.0 : 0.0
            visible: opacity > 0.01
            width: abLoopLbl.implicitWidth + 2 * Theme.spacing.s8
            height: 22
            radius: height / 2
            scale: abLoopScale.value
            color: abLoopArea.containsMouse ? Theme.color.fillSelected : Theme.color.surfaceSunken
            border.width: 1
            border.color: Theme.color.accent

            Spring {
                id: abLoopScale
                spec: Motion.snappy
                target: !abLoopPill.shown ? 0.90 : (abLoopArea.pressed ? 0.95 : 1.0)
            }
            Behavior on opacity {
                NumberAnimation {
                    duration: Motion.reduceMotion ? 0 : Motion.durationShort
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: Motion.easeStandard
                }
            }
            Behavior on color {
                ColorAnimation {
                    duration: Motion.reduceMotion ? 0 : Motion.durationMicro
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: Motion.easeStandard
                }
            }

            Label {
                id: abLoopLbl
                anchors.centerIn: parent
                text: PlaybackController.loopAutoStep ? qsTr("A–B ↑") : qsTr("A–B")
                textStyle: Theme.typography.micro
                color: Theme.color.accent
            }
            MouseArea {
                id: abLoopArea
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: PlaybackController.clearLoop()
            }
        }
        // Live sleep timer countdown pill: click to cancel timer immediately.
        Rectangle {
            id: sleepPill
            readonly property bool shown: !bar.compactBar && (PlaybackController.sleepTimerRemaining > 0 || PlaybackController.sleepAfterTrack)
            anchors.verticalCenter: parent.verticalCenter
            opacity: shown ? 1.0 : 0.0
            visible: opacity > 0.01
            width: sleepLbl.implicitWidth + 2 * Theme.spacing.s8
            height: 22
            radius: height / 2
            scale: sleepPillScale.value
            color: sleepArea.containsMouse ? Theme.color.fillSelected : Theme.color.surfaceSunken
            border.width: 1
            border.color: Theme.color.accent

            Spring {
                id: sleepPillScale
                spec: Motion.snappy
                target: !sleepPill.shown ? 0.90 : (sleepArea.pressed ? 0.95 : 1.0)
            }
            Behavior on opacity {
                NumberAnimation {
                    duration: Motion.reduceMotion ? 0 : Motion.durationShort
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: Motion.easeStandard
                }
            }
            Behavior on color {
                ColorAnimation {
                    duration: Motion.reduceMotion ? 0 : Motion.durationMicro
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: Motion.easeStandard
                }
            }

            Label {
                id: sleepLbl
                anchors.centerIn: parent
                text: PlaybackController.sleepAfterTrack
                    ? qsTr("1 track")
                    : bar.formatTime(PlaybackController.sleepTimerRemaining)
                textStyle: Theme.typography.micro
                tabularNumbers: true
                color: Theme.color.accent
            }
            MouseArea {
                id: sleepArea
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: PlaybackController.setSleepTimer(0)
            }
        }
        Label {
            anchors.verticalCenter: parent.verticalCenter
            visible: PlaybackController.speed !== 1 || Math.abs(PlaybackController.pitchSemitones) >= 0.05
            text: bar.speedLabel(PlaybackController.speed, PlaybackController.pitchSemitones)
            textStyle: Theme.typography.captionStrong
            tabularNumbers: true
            color: Theme.color.accent

            MouseArea {
                anchors.fill: parent
                anchors.margins: -Theme.spacing.s4
                cursorShape: Qt.PointingHandCursor
                onClicked: bar.speedToggled()
            }
        }
        IconButton {
            anchors.verticalCenter: parent.verticalCenter
            iconName: "speed"
            iconColor: Theme.color.labelSecondary
            highlighted: bar.speedOpen || PlaybackController.speed !== 1 || Math.abs(PlaybackController.pitchSemitones) >= 0.05
            accessibleName: qsTr("Playback speed & pitch: %1").arg(bar.speedLabel(PlaybackController.speed, PlaybackController.pitchSemitones))
            onClicked: bar.speedToggled()
        }
        IconButton {
            anchors.verticalCenter: parent.verticalCenter
            iconName: "eq"
            iconColor: Theme.color.labelSecondary
            highlighted: bar.eqOpen || PlaybackController.eqActive
            accessibleName: qsTr("Equalizer")
            onClicked: bar.eqToggled()
        }
        IconButton {
            anchors.verticalCenter: parent.verticalCenter
            iconName: "volume"
            accessibleName: PlaybackController.volume > 0 ? qsTr("Mute") : qsTr("Unmute")
            iconColor: PlaybackController.volume > 0 ? Theme.color.labelSecondary : Theme.color.labelTertiary
            onClicked: {
                if (PlaybackController.volume > 0) {
                    bar.lastVolume = PlaybackController.volume;
                    PlaybackController.volume = 0;
                } else {
                    PlaybackController.volume = bar.lastVolume;
                }
            }
        }
        Slider {
            visible: !bar.compactBar
            anchors.verticalCenter: parent.verticalCenter
            width: 88
            value: PlaybackController.volume
            accessibleName: qsTr("Volume")
            onMoved: v => PlaybackController.volume = v

            // Smooth mouse-wheel volume adjustment (+/-5%) right on the volume slider
            WheelHandler {
                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                onWheel: event => {
                    if (event.angleDelta.y === 0)
                        return;
                    const step = event.angleDelta.y > 0 ? 0.05 : -0.05;
                    PlaybackController.volume = Math.max(0.0, Math.min(1.0, PlaybackController.volume + step));
                }
            }
        }
        IconButton {
            visible: !bar.compactBar
            anchors.verticalCenter: parent.verticalCenter
            iconName: AppSettings.desktopLyricsOpen && AppSettings.desktopLyricsLocked ? "unlock" : "desktopLyrics"
            iconColor: AppSettings.desktopLyricsOpen ? Theme.color.accent : Theme.color.labelSecondary
            highlighted: AppSettings.desktopLyricsOpen
            accessibleName: AppSettings.desktopLyricsOpen && AppSettings.desktopLyricsLocked
                ? qsTr("Unlock Desktop Lyrics")
                : (AppSettings.desktopLyricsOpen ? qsTr("Hide Desktop Lyrics") : qsTr("Show Desktop Lyrics"))
            onClicked: {
                if (AppSettings.desktopLyricsOpen && AppSettings.desktopLyricsLocked)
                    AppSettings.desktopLyricsLocked = false;
                else
                    AppSettings.desktopLyricsOpen = !AppSettings.desktopLyricsOpen;
            }
        }
        IconButton {
            anchors.verticalCenter: parent.verticalCenter
            iconName: "lyrics"
            iconColor: Theme.color.labelSecondary
            highlighted: bar.nowPlayingOpen
            enabled: bar.active
            accessibleName: qsTr("Now Playing and Lyrics")
            onClicked: bar.nowPlayingRequested()
        }
        IconButton {
            anchors.verticalCenter: parent.verticalCenter
            iconName: "queue"
            iconColor: Theme.color.labelSecondary
            highlighted: bar.queueOpen
            accessibleName: qsTr("Up Next")
            onClicked: bar.queueToggled()
        }
    }
}
