// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Effects

/// Apple Music-style lyrics view (DESIGN_SYSTEM §9.3):
/// - Active line rests at 35% height; lines below follow with a 45 ms/step wave stagger on the
///   `lyric` spring, creating a cascading scroll.
/// - Scale and opacity step down with distance; interlude gaps >= 4 s show breathing dots.
/// - Mouse wheel pauses auto-follow so the user can browse and click any line to seek; after 3 s
///   of idle it glides back to the active line.
Item {
    id: view

    /// A model (such as LyricsModel) or JS array with: text, translation, textFont, translationFont,
    /// startSeconds, endSeconds, isInterlude.
    required property var model
    property int activeIndex: -1
    property real position: 0
    property bool synced: true
    property bool active: true
    /// True while the user is scrolling manually; auto-follow resumes 3 s after the last wheel tick.
    property bool manualScroll: false
    property real manualOffset: 0
    property int lastActiveIndex: -1
    /// Sign of the latest activeIndex jump (+1 moving forward/up, -1 moving backward/down).
    property int scrollDirection: 1
    property int lastJumpSpan: 1
    property bool awaitingClickSeek: false
    property int pendingClickIndex: -1
    property bool seekBlurHold: false
    readonly property bool effectiveManualScroll: view.manualScroll
        && !(view.awaitingClickSeek && view.pendingClickIndex >= 0 && view.activeIndex === view.pendingClickIndex)
    property var lineTops: []
    property real totalHeight: 0
    property bool snapNext: true
    /// Presentation style: "immersive" (left-aligned expressive), "centered" (cinema), or "compact" (dense).
    property string styleMode: "immersive"
    /// User font scale multiplier in [0.75, 1.50] (default 1.0).
    property real fontScale: 1.0
    /// Show bilingual translations underneath each lyric line when available.
    property bool showTranslation: true
    /// Show Japanese Romaji sing-along guide above Japanese lyric lines when available.
    property bool showRomaji: false
    /// Align each Romaji reading directly above its matching Japanese word (Ruby/Furigana layout).
    property bool romajiAligned: true
    onShowTranslationChanged: view.scheduleLayout()
    onShowRomajiChanged: view.scheduleLayout()
    onRomajiAlignedChanged: view.scheduleLayout()

    readonly property bool centeredStyle: styleMode === "centered"
    readonly property bool compactStyle: styleMode === "compact"
    readonly property int baseLyricSize: compactStyle
        ? Math.max(18, Math.min(24, Math.round(view.width * 0.032)))
        : Math.max(28, Math.min(48, Math.round(view.width * 0.048)))
    readonly property int lyricSize: Math.max(14, Math.min(68, Math.round(baseLyricSize * Math.max(0.75, Math.min(1.50, fontScale)))))
    readonly property int subSize: Math.round(lyricSize * (compactStyle ? 0.72 : 0.55))
    readonly property real maxLineWidth: Math.max(120, Math.min(view.width - Theme.spacing.s48, lyricSize * 18))

    signal seekRequested(real seconds)
    /// Right-clicking a synced lyric line aligns the entire lyric track so that line hits `now`.
    signal alignLineRequested(int row)

    clip: true

    function recomputeLayout() {
        const count = syncedRepeater.count;
        const tops = new Array(count);
        let y = 0;
        for (let i = 0; i < count; ++i) {
            tops[i] = y;
            const item = syncedRepeater.itemAt(i);
            if (item && item.height > 0)
                y += item.height + (view.compactStyle ? Theme.spacing.s8 : Theme.spacing.s20);
        }
        let changed = (tops.length !== view.lineTops.length);
        if (!changed) {
            for (let i = 0; i < count; ++i) {
                if (tops[i] !== view.lineTops[i]) {
                    changed = true;
                    break;
                }
            }
        }
        if (changed)
            view.lineTops = tops;
        if (view.totalHeight !== y)
            view.totalHeight = y;
        if (view.snapNext && count > 0)
            snapResetTimer.restart();
    }

    function scheduleLayout() {
        Qt.callLater(view.recomputeLayout);
    }

    function clampManualOffset(offset: real): real {
        const activeTop = (view.activeIndex >= 0 && view.activeIndex < view.lineTops.length)
            ? view.lineTops[view.activeIndex] : 0;
        const minOff = -activeTop;
        const maxOff = Math.max(minOff, view.totalHeight - activeTop - view.height * 0.4);
        return Math.max(minOff, Math.min(maxOff, offset));
    }

    function resetTrackState() {
        view.manualScroll = false;
        view.manualOffset = 0;
        view.awaitingClickSeek = false;
        view.pendingClickIndex = -1;
        view.seekBlurHold = false;
        seekBlurHoldTimer.stop();
        clickSeekFallbackTimer.stop();
        resumeTimer.stop();
        view.lastActiveIndex = -1;
        view.scrollDirection = 1;
        view.lastJumpSpan = 1;
        view.snapNext = true;
        scheduleLayout();
    }

    onWidthChanged: {
        view.snapNext = true;
        scheduleLayout();
    }
    onStyleModeChanged: {
        view.snapNext = true;
        scheduleLayout();
    }
    onFontScaleChanged: {
        view.snapNext = true;
        scheduleLayout();
    }
    onModelChanged: resetTrackState()
    Connections {
        target: view.model && typeof view.model === "object" ? view.model : null
        ignoreUnknownSignals: true
        function onModelReset(): void { view.resetTrackState(); }
    }
    onActiveIndexChanged: {
        if (view.lastActiveIndex >= 0 && view.activeIndex !== view.lastActiveIndex) {
            const targetIdx = view.activeIndex >= 0 ? view.activeIndex : 0;
            const delta = targetIdx - view.lastActiveIndex;
            view.scrollDirection = delta >= 0 ? 1 : -1;
            view.lastJumpSpan = Math.abs(delta);
        } else {
            view.scrollDirection = 1;
            view.lastJumpSpan = 1;
        }
        view.lastActiveIndex = view.activeIndex;
        if (view.awaitingClickSeek) {
            view.awaitingClickSeek = false;
            view.pendingClickIndex = -1;
            clickSeekFallbackTimer.stop();
            view.manualScroll = false;
            view.manualOffset = 0;
        }
    }

    // Defer MultiEffect blur FBO allocation during rapid click-seek glides so jumping across many
    // lines stays locked to VSync without GPU texture/FBO churn.
    Timer {
        id: seekBlurHoldTimer
        interval: 260
        onTriggered: view.seekBlurHold = false
    }

    // Fallback in case a clicked seek lands on the same activeIndex or is ignored while paused.
    Timer {
        id: clickSeekFallbackTimer
        interval: 220
        onTriggered: {
            if (view.awaitingClickSeek) {
                view.awaitingClickSeek = false;
                view.pendingClickIndex = -1;
                view.manualScroll = false;
                view.manualOffset = 0;
            }
        }
    }

    // Release snapNext one tick after the initial layout pass so later line changes animate.
    Timer {
        id: snapResetTimer
        interval: 32
        onTriggered: view.snapNext = false
    }

    Timer {
        id: resumeTimer
        interval: 3000
        onTriggered: {
            view.manualScroll = false;
            view.manualOffset = 0;
        }
    }

    // Synced lyrics stage
    Item {
        id: stage
        anchors.fill: parent
        visible: view.synced

        WheelHandler {
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onWheel: event => {
                const delta = event.pixelDelta.y !== 0 ? event.pixelDelta.y : event.angleDelta.y;
                view.manualScroll = true;
                view.manualOffset = view.clampManualOffset(view.manualOffset - delta);
                resumeTimer.restart();
            }
        }

        Repeater {
            id: syncedRepeater
            model: view.synced ? view.model : null
            onCountChanged: view.scheduleLayout()

            delegate: Item {
                id: lineItem

                required property int index
                required property var model
                required property string text
                required property string translation
                required property string textFont
                required property string translationFont
                required property real startSeconds
                required property real endSeconds
                required property bool isInterlude
                readonly property var lineWords: (lineItem.model && lineItem.model.words) ? lineItem.model.words : []
                readonly property bool hasWords: lineItem.lineWords.length > 0
                readonly property string lineRomaji: (lineItem.model && lineItem.model.romaji) ? String(lineItem.model.romaji) : ""
                readonly property var lineRomajiSegments: (lineItem.model && lineItem.model.romajiSegments) ? lineItem.model.romajiSegments : []
                readonly property bool useAlignedRuby: view.showRomaji && view.romajiAligned
                    && lineItem.lineRomajiSegments.length > 0 && !(lineItem.isActive && lineItem.hasWords)

                readonly property int distance: lineItem.index - view.activeIndex
                readonly property int absDistance: Math.abs(distance)
                readonly property bool isActive: lineItem.distance === 0
                readonly property real wantY: {
                    const activeTop = (view.activeIndex >= 0 && view.activeIndex < view.lineTops.length)
                        ? view.lineTops[view.activeIndex] : 0;
                    const myTop = lineItem.index < view.lineTops.length ? view.lineTops[lineItem.index] : 0;
                    return view.height * 0.35 - activeTop + myTop - (view.effectiveManualScroll ? view.manualOffset : 0);
                }
                readonly property real targetScale: {
                    if (lineItem.isInterlude)
                        return lineItem.isActive ? 1.0 : 0.6;
                    return (lineItem.isActive || view.effectiveManualScroll || Motion.reduceMotion) ? 1.0 : 0.965;
                }
                readonly property real baseOpacity: {
                    if (lineItem.isInterlude)
                        return lineItem.isActive ? 1.0 : 0.0;
                    if (view.effectiveManualScroll)
                        return lineItem.isActive ? 1.0 : 0.70;
                    const raw = lineItem.isActive ? 1.0
                        : lineItem.absDistance === 1 ? 0.42
                        : lineItem.absDistance === 2 ? 0.34 : 0.28;
                    return lineItem.distance < 0 ? raw * 0.85 : raw;
                }
                // Optical depth-of-field blur for inactive lines (DESIGN_SYSTEM §9.3):
                // d=0 -> 0px, d=1 -> 1px, d=2 -> 2px, d>=3 -> min(d, 5)px; 0px on hover/manualScroll/seek/reduceMotion.
                readonly property real targetBlur: {
                    if (lineItem.isActive || lineItem.isInterlude || view.effectiveManualScroll || view.seekBlurHold
                        || view.compactStyle || Motion.reduceMotion || clickArea.containsMouse)
                        return 0.0;
                    return Math.min(lineItem.absDistance * 1.0, 5.0);
                }
                property real blurAmount: targetBlur
                property real breathPhase: 0
                readonly property bool nearViewport: (y + height >= -240 && y <= view.height + 240)

                Behavior on blurAmount {
                    enabled: lineItem.visible && !Motion.reduceMotion
                    NumberAnimation { duration: Motion.durationMedium; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
                }

                // Gentle 1.6 s breathing cycle, only ticking while this interlude is active.
                NumberAnimation {
                    target: lineItem
                    property: "breathPhase"
                    from: 0
                    to: Math.PI * 2
                    duration: 1600
                    loops: Animation.Infinite
                    running: lineItem.isInterlude && lineItem.isActive && view.active && view.synced && !Motion.reduceMotion
                }

                // Shrink and fade interlude dots during the final 400 ms before the next lyric line.
                readonly property real interludeExit: {
                    if (!lineItem.isInterlude || !lineItem.isActive)
                        return 1.0;
                    const rem = lineItem.endSeconds - view.position;
                    return rem < 0.4 ? Math.max(0.0, rem / 0.4) : 1.0;
                }
                readonly property real interludeProgress: {
                    if (!lineItem.isInterlude || !lineItem.isActive)
                        return 0.0;
                    const span = Math.max(0.1, lineItem.endSeconds - lineItem.startSeconds);
                    return Math.max(0.0, Math.min(1.0, (view.position - lineItem.startSeconds) / span));
                }

                x: view.centeredStyle ? Math.max(Theme.spacing.s16, Math.round((view.width - width) / 2)) : Theme.spacing.s16
                y: ySpring.value
                width: Math.max(120, Math.min(view.width - 2 * Theme.spacing.s16, view.maxLineWidth + Theme.spacing.s16))
                height: lineItem.isInterlude ? (lineItem.isActive ? 40 : 0) : textColumn.implicitHeight
                visible: (y + height >= -120 && y <= view.height + 120) && (!lineItem.isInterlude || lineItem.isActive || opacity > 0.01)
                transformOrigin: view.centeredStyle ? Item.Center : Item.Left
                scale: {
                    const breath = (lineItem.isInterlude && lineItem.isActive && !Motion.reduceMotion)
                        ? (0.95 + 0.05 * (0.5 + 0.5 * Math.sin(lineItem.breathPhase))) : 1.0;
                    const exitScale = lineItem.isInterlude ? (0.5 + 0.5 * lineItem.interludeExit) : 1.0;
                    return scaleSpring.value * breath * exitScale;
                }
                opacity: lineItem.baseOpacity * (lineItem.isInterlude ? lineItem.interludeExit : 1.0)

                onHeightChanged: view.scheduleLayout()
                onWantYChanged: {
                    const targetNear = (lineItem.wantY + lineItem.height >= -240) && (lineItem.wantY <= view.height + 240);
                    const currentNear = (ySpring.value + lineItem.height >= -240) && (ySpring.value <= view.height + 240);
                    if (view.snapNext || Motion.reduceMotion || (!targetNear && !currentNear)) {
                        staggerTimer.stop();
                        ySpring.snap(lineItem.wantY);
                        return;
                    }
                    // Symmetric wave stagger derived directly from motion direction (signal-order
                    // independent): moving UP delays lines below; moving DOWN delays lines above so
                    // leading lines always clear space first and trailing lines never collide.
                    const movingUp = lineItem.wantY < ySpring.value;
                    const stepMs = view.lastJumpSpan > 2 ? 22 : 45;
                    const maxSteps = view.lastJumpSpan > 2 ? 5 : 8;
                    const trailingDist = movingUp ? lineItem.distance : -lineItem.distance;
                    if (!view.effectiveManualScroll && trailingDist > 0) {
                        staggerTimer.interval = stepMs * Math.min(trailingDist, maxSteps);
                        staggerTimer.restart();
                    } else {
                        staggerTimer.stop();
                        ySpring.target = lineItem.wantY;
                    }
                }

                Behavior on opacity {
                    enabled: lineItem.visible && !Motion.reduceMotion
                    NumberAnimation { duration: Motion.durationMedium; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
                }

                Spring {
                    id: ySpring
                    spec: view.effectiveManualScroll ? Motion.interactive : Motion.lyric
                }

                Spring {
                    id: scaleSpring
                    spec: Motion.lyric
                    animated: !Motion.reduceMotion && lineItem.nearViewport
                    target: lineItem.targetScale
                }

                Timer {
                    id: staggerTimer
                    onTriggered: ySpring.target = lineItem.wantY
                }

                // Hover pill for click-to-seek
                Rectangle {
                    anchors.fill: parent
                    radius: Theme.radius.r12
                    color: Theme.darkPalette.fillHover
                    opacity: !lineItem.isInterlude && clickArea.containsMouse ? 1 : 0

                    Behavior on opacity {
                        NumberAnimation { duration: Motion.durationMicro; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
                    }
                }

                // Interlude breathing dots (• • •)
                Row {
                    anchors.left: parent.left
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.verticalCenter: parent.verticalCenter
                    visible: lineItem.isInterlude
                    spacing: Theme.spacing.s12

                    Repeater {
                        model: 3

                        delegate: Rectangle {
                            required property int index
                            width: 12
                            height: 12
                            radius: 6
                            color: Theme.darkPalette.labelPrimary
                            opacity: 0.3 + 0.7 * Math.max(0.0, Math.min(1.0, lineItem.interludeProgress * 3 - index))
                        }
                    }
                }

                // Primary + optional translation text (smooth per-word karaoke sweep when enhanced LRC is present)
                Column {
                    id: textColumn
                    anchors.left: parent.left
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.spacing.s12
                    anchors.verticalCenter: parent.verticalCenter
                    topPadding: Theme.spacing.s8
                    bottomPadding: Theme.spacing.s8
                    visible: !lineItem.isInterlude
                    spacing: Theme.spacing.s4
                    // Single-pass lightweight blur (blurMax: 8 -> blurLevel 1, no extra mip FBOs)
                    // capped to absDistance <= 4 with 32 px quantized FBO sizing to eliminate
                    // multi-FBO teardown/allocation hitches during click-to-seek and window resize.
                    layer.enabled: lineItem.visible && !lineItem.isInterlude && !view.compactStyle
                        && !Motion.reduceMotion && lineItem.absDistance <= 4 && !lineItem.isActive
                        && lineItem.blurAmount > 0.05
                    layer.smooth: true
                    layer.textureSize: Qt.size(
                        Math.max(32, Math.ceil((textColumn.width * 0.65) / 32) * 32),
                        Math.max(32, Math.ceil((textColumn.height * 0.65) / 32) * 32))
                    layer.effect: MultiEffect {
                        blurEnabled: true
                        blurMax: 8
                        blur: Math.min(1.0, lineItem.blurAmount / 5.0)
                        autoPaddingEnabled: false
                    }

                    Text {
                        width: parent.width
                        visible: view.showRomaji && !lineItem.useAlignedRuby && lineItem.lineRomaji.length > 0
                        text: lineItem.lineRomaji
                        horizontalAlignment: view.centeredStyle ? Text.AlignHCenter : Text.AlignLeft
                        font.family: Theme.fontFamily
                        font.pixelSize: Math.max(11, Math.round(view.subSize * 0.78))
                        font.weight: Font.Medium
                        font.letterSpacing: 0.25
                        lineHeight: 1.25
                        wrapMode: Text.Wrap
                        textFormat: Text.PlainText
                        color: Theme.darkPalette.labelSecondary
                        opacity: lineItem.isActive ? 0.92 : 0.72
                    }

                    // Ruby / Furigana word-aligned Romaji layout (each reading centered above its Japanese word)
                    Flow {
                        width: parent.width
                        visible: lineItem.useAlignedRuby
                        spacing: Math.max(4, Math.round(view.lyricSize * 0.14))

                        Repeater {
                            model: (view.showRomaji && view.romajiAligned && lineItem.nearViewport)
                                ? lineItem.lineRomajiSegments : []

                            delegate: Column {
                                id: rubyUnit
                                required property var modelData
                                readonly property string segText: String(rubyUnit.modelData.text ?? "")
                                readonly property string segRomaji: String(rubyUnit.modelData.romaji ?? "")
                                width: Math.min(textColumn.width, Math.max(rubyReading.implicitWidth, rubyBase.implicitWidth))
                                spacing: 1

                                Text {
                                    id: rubyReading
                                    width: parent.width
                                    horizontalAlignment: Text.AlignHCenter
                                    wrapMode: Text.Wrap
                                    text: rubyUnit.segRomaji !== "" ? rubyUnit.segRomaji : " "
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Math.max(10, Math.round(view.subSize * 0.72))
                                    font.weight: Font.Medium
                                    font.letterSpacing: 0.2
                                    textFormat: Text.PlainText
                                    color: Theme.darkPalette.labelSecondary
                                    opacity: rubyUnit.segRomaji !== "" ? (lineItem.isActive ? 0.92 : 0.70) : 0.0
                                }

                                Text {
                                    id: rubyBase
                                    width: parent.width
                                    horizontalAlignment: Text.AlignHCenter
                                    wrapMode: Text.Wrap
                                    text: rubyUnit.segText
                                    font.family: lineItem.textFont !== "" ? lineItem.textFont : Fonts.familyFor(lineItem.text)
                                    font.pixelSize: view.lyricSize
                                    font.weight: Font.Bold
                                    font.letterSpacing: -0.5
                                    lineHeight: 1.2
                                    textFormat: Text.PlainText
                                    color: Theme.darkPalette.labelPrimary
                                }
                            }
                        }
                    }

                    Flow {
                        width: parent.width
                        visible: lineItem.isActive && lineItem.hasWords

                        Repeater {
                            model: (lineItem.hasWords && lineItem.absDistance <= 1) ? lineItem.lineWords : []

                            delegate: Item {
                                id: wordItem
                                required property var modelData
                                readonly property real startS: wordItem.modelData.startSeconds
                                readonly property real endS: wordItem.modelData.endSeconds
                                readonly property real progress: {
                                    if (view.position <= startS)
                                        return 0.0;
                                    if (endS > startS)
                                        return Math.min(1.0, (view.position - startS) / (endS - startS));
                                    return 1.0;
                                }
                                readonly property bool longNote: (endS - startS) >= 1.0
                                readonly property bool oversizedToken: wordMeasure.implicitWidth > textColumn.width && textColumn.width > 0

                                width: oversizedToken ? textColumn.width : wordMeasure.implicitWidth
                                height: wordBase.implicitHeight
                                transformOrigin: Item.Bottom
                                scale: longNote && progress > 0.0 && progress < 1.0 && !Motion.reduceMotion
                                    ? (1.0 + 0.05 * Math.sin(progress * Math.PI)) : 1.0
                                transform: Translate {
                                    y: wordItem.progress > 0.0 && !Motion.reduceMotion
                                        ? -(view.lyricSize * 0.04) * Math.min(1.0, wordItem.progress * 4.0) : 0
                                }

                                // Hidden single-line metrics probe so normal words stay exact width while
                                // oversized whole-phrase karaoke tokens wrap safely within textColumn.width.
                                Text {
                                    id: wordMeasure
                                    visible: false
                                    text: wordItem.modelData.text
                                    font.family: lineItem.textFont !== "" ? lineItem.textFont : Fonts.familyFor(lineItem.text)
                                    font.pixelSize: view.lyricSize
                                    font.weight: Font.Bold
                                    font.letterSpacing: -0.5
                                    textFormat: Text.PlainText
                                }

                                Text {
                                    id: wordBase
                                    width: wordItem.width
                                    wrapMode: wordItem.oversizedToken ? Text.Wrap : Text.NoWrap
                                    text: wordItem.modelData.text
                                    font.family: lineItem.textFont !== "" ? lineItem.textFont : Fonts.familyFor(lineItem.text)
                                    font.pixelSize: view.lyricSize
                                    font.weight: Font.Bold
                                    font.letterSpacing: -0.5
                                    lineHeight: 1.25
                                    textFormat: Text.PlainText
                                    color: Theme.darkPalette.labelPrimary
                                    opacity: 0.36
                                }

                                Item {
                                    clip: true
                                    width: wordItem.width * wordItem.progress
                                    height: wordBase.implicitHeight

                                    Text {
                                        width: wordItem.width
                                        wrapMode: wordItem.oversizedToken ? Text.Wrap : Text.NoWrap
                                        text: wordItem.modelData.text
                                        font.family: lineItem.textFont !== "" ? lineItem.textFont : Fonts.familyFor(lineItem.text)
                                        font.pixelSize: view.lyricSize
                                        font.weight: Font.Bold
                                        font.letterSpacing: -0.5
                                        lineHeight: 1.25
                                        textFormat: Text.PlainText
                                        color: Theme.darkPalette.labelPrimary
                                    }
                                }
                            }
                        }
                    }

                    Text {
                        width: parent.width
                        visible: !(lineItem.isActive && lineItem.hasWords) && !lineItem.useAlignedRuby
                        text: lineItem.text
                        horizontalAlignment: view.centeredStyle ? Text.AlignHCenter : Text.AlignLeft
                        font.family: lineItem.textFont !== "" ? lineItem.textFont : Fonts.familyFor(lineItem.text)
                        font.pixelSize: view.lyricSize
                        font.weight: Font.Bold
                        font.letterSpacing: -0.5
                        lineHeight: 1.25
                        wrapMode: Text.Wrap
                        textFormat: Text.PlainText
                        color: Theme.darkPalette.labelPrimary
                    }

                    Text {
                        width: parent.width
                        visible: view.showTranslation && lineItem.translation.length > 0
                        text: lineItem.translation
                        horizontalAlignment: view.centeredStyle ? Text.AlignHCenter : Text.AlignLeft
                        font.family: lineItem.translationFont !== "" ? lineItem.translationFont : Fonts.familyFor(lineItem.translation)
                        font.pixelSize: view.subSize
                        font.weight: Font.Medium
                        lineHeight: 1.3
                        wrapMode: Text.Wrap
                        textFormat: Text.PlainText
                        color: Theme.darkPalette.labelPrimary
                        opacity: 0.65
                    }
                }

                MouseArea {
                    id: clickArea
                    anchors.fill: parent
                    enabled: !lineItem.isInterlude
                    hoverEnabled: true
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                    onClicked: mouse => {
                        if (mouse.button === Qt.RightButton) {
                            resumeTimer.stop();
                            view.manualScroll = false;
                            view.manualOffset = 0;
                            view.alignLineRequested(lineItem.index);
                            return;
                        }
                        resumeTimer.stop();
                        if (view.manualScroll && lineItem.index !== view.activeIndex) {
                            // Keep the scrolled viewport pinned until the async audio seek updates
                            // activeIndex so the list glides once directly to the clicked line.
                            view.pendingClickIndex = lineItem.index;
                            view.awaitingClickSeek = true;
                            clickSeekFallbackTimer.restart();
                        } else {
                            view.pendingClickIndex = -1;
                            view.awaitingClickSeek = false;
                            clickSeekFallbackTimer.stop();
                            view.manualScroll = false;
                            view.manualOffset = 0;
                        }
                        view.seekRequested(lineItem.startSeconds);
                    }
                }
            }
        }
    }

    // Unsynced plain-text lyrics fallback (DESIGN_SYSTEM §9.3: static scrollable list, no blur).
    Flickable {
        id: unsyncedFlick
        anchors.fill: parent
        visible: !view.synced
        contentWidth: width
        contentHeight: unsyncedColumn.implicitHeight + Theme.spacing.s80
        clip: true
        interactive: false
        boundsBehavior: Flickable.StopAtBounds

        WheelScroller {
            flickable: unsyncedFlick
        }

        Column {
            id: unsyncedColumn
            x: Theme.spacing.s24
            y: Theme.spacing.s40
            width: Math.max(120, Math.min(view.width - 2 * Theme.spacing.s24, view.maxLineWidth))
            spacing: Theme.spacing.s16

            Repeater {
                model: !view.synced ? view.model : null

                delegate: Text {
                    id: plainLine
                    required text
                    required property string textFont

                    width: unsyncedColumn.width
                    font.family: plainLine.textFont !== "" ? plainLine.textFont : Fonts.familyFor(plainLine.text)
                    font.pixelSize: Math.max(22, Math.round(view.lyricSize * 0.72))
                    font.weight: Font.DemiBold
                    lineHeight: 1.35
                    wrapMode: Text.Wrap
                    textFormat: Text.PlainText
                    color: Theme.darkPalette.labelPrimary
                    opacity: 0.85
                }
            }
        }
    }
}
