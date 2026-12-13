// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Effects
import Opus.Design

/// Full-window Now Playing stage (DESIGN_SYSTEM §9.2): fluid cover backdrop, large cover +
/// transport controls on the left, and Apple Music-style synced lyrics on the right. When a track
/// has no lyrics, the cover and controls center cleanly.
Item {
    id: overlay

    property bool open: false
    property bool queueOpen: false
    property bool signalPathOpen: false
    property bool speedOpen: false
    property bool eqOpen: false
    property bool fullScreen: false
    property bool cinemaMode: false
    property bool orbStageMode: false
    property bool coverHiddenForTransition: false
    property bool cloudCollectOpen: false
    readonly property bool immersiveStage: cinemaMode || orbStageMode

    /// Maps the live screen-space cover artwork rectangle into `targetItem` coordinates
    /// (including `stage` slide/scale, `lyricsSplit`, and cover-style scale) so the shared-element
    /// cover flight tracks the real destination frame-by-frame with 0.00 px handoff error.
    function coverStageRect(targetItem: Item): var {
        if (!targetItem || !coverWrap || overlay.immersiveStage || overlay.showOnlyLyrics)
            return null;
        let refItem = coverWrap;
        let ox = 0;
        let oy = 0;
        let w = coverWrap.width;
        let h = coverWrap.height;
        let rad = Theme.radius.r16;
        if (overlay.orbCover && orbCoverItem.coverArtworkItem) {
            refItem = orbCoverItem.coverArtworkItem;
            w = refItem.width;
            h = refItem.height;
            rad = w * 0.5;
        } else if (overlay.orbCover) {
            const d = orbCoverItem.orbDiameter;
            w = d;
            h = d;
            ox = (coverWrap.width - d) * 0.5;
            oy = (coverWrap.height - d) * 0.5;
            rad = d * 0.5;
        } else if (overlay.vinylCover) {
            const d = vinylCoverItem.labelDiameter;
            w = d;
            h = d;
            ox = (coverWrap.width - d) * 0.5;
            oy = (coverWrap.height - d) * 0.5;
            rad = d * 0.5;
        } else if (overlay.prismCover) {
            const d = prismCoverItem.artDiameter;
            w = d;
            h = d;
            ox = (coverWrap.width - d) * 0.5;
            oy = (coverWrap.height - d) * 0.5;
            rad = d * 0.5;
        } else if (overlay.squareCover || (overlay.extensionCover && extensionCoverLoader.status === Loader.Error)) {
            refItem = squareCoverRoot;
            w = squareCoverRoot.width;
            h = squareCoverRoot.height;
            rad = Theme.radius.r16;
        }
        const tl = refItem.mapToItem(targetItem, ox, oy);
        const br = refItem.mapToItem(targetItem, ox + w, oy + h);
        const mappedW = Math.max(1, br.x - tl.x);
        const mappedH = Math.max(1, br.y - tl.y);
        const scaleRatio = w > 0 ? (mappedW / w) : 1.0;
        return { x: tl.x, y: tl.y, width: mappedW, height: mappedH, radius: rad * scaleRatio };
    }
    readonly property var coverStyleList: AppSettings.availableCoverStyles
    readonly property var activeCoverEntry: {
        const list = coverStyleList;
        for (let i = 0; i < list.length; ++i) {
            if (String(list[i].id) === AppSettings.coverStyle)
                return list[i];
        }
        return list.length > 0 ? list[0] : ({ id: "square", name: "Rounded Square", builtIn: true, qmlSource: "" });
    }
    readonly property bool orbCover: AppSettings.coverStyle === "orb"
    readonly property bool vinylCover: AppSettings.coverStyle === "vinyl"
    readonly property bool prismCover: AppSettings.coverStyle === "prism"
    readonly property bool extensionCover: !orbCover && !vinylCover && !prismCover
        && String(activeCoverEntry.id ?? "") !== "square"
        && String(activeCoverEntry.qmlSource ?? "") !== ""
    readonly property bool squareCover: !orbCover && !vinylCover && !prismCover && !extensionCover

    function coverStyleTitle(entry: var): string {
        const id = String(entry && entry.id ? entry.id : "square");
        if (id === "square")
            return qsTr("Rounded Square");
        if (id === "orb")
            return qsTr("Beat Orb");
        if (id === "vinyl")
            return qsTr("Vinyl Turntable");
        if (id === "prism")
            return qsTr("Prism Shader");
        return String(entry && entry.name ? entry.name : id);
    }

    function coverStyleSubtitle(entry: var): string {
        const id = String(entry && entry.id ? entry.id : "square");
        if (id === "square")
            return qsTr("Apple-style sleeve with rhythmic ambient glow");
        if (id === "orb")
            return qsTr("Nova Core orb with orbital arcs & radial spectrum");
        if (id === "vinyl")
            return qsTr("Spinning 180g grooved vinyl platter & tonearm");
        if (id === "prism")
            return qsTr("Real-time GPU GLSL iridescent plasma shader");
        return String(entry && entry.description ? entry.description : "");
    }

    function nextCoverStyleEntry(): var {
        const list = overlay.coverStyleList;
        if (!list || list.length === 0)
            return { id: "square", name: "Rounded Square", builtIn: true };
        let idx = 0;
        for (let i = 0; i < list.length; ++i) {
            if (String(list[i].id) === AppSettings.coverStyle) {
                idx = i;
                break;
            }
        }
        return list[(idx + 1) % list.length];
    }
    property bool chromeVisible: true
    property bool narrowLyrics: false
    property bool sleepMenuOpen: false
    property bool visualMenuOpen: false
    property bool lyricsMenuOpen: false
    property bool vocalMenuOpen: false
    property bool onlineLyricsOpen: false
    property bool lyricsStudioOpen: false
    property bool chartPickerOpen: false

    function closeMenusExcept(keep: string): void {
        if (keep !== "sleep")
            overlay.sleepMenuOpen = false;
        if (keep !== "visual")
            overlay.visualMenuOpen = false;
        if (keep !== "lyrics")
            overlay.lyricsMenuOpen = false;
        if (keep !== "vocal")
            overlay.vocalMenuOpen = false;
        if (keep !== "chart")
            overlay.chartPickerOpen = false;
    }
    property bool titleCopied: false
    property real tapDetectedBpm: 0.0
    property int tapCount: 0
    property real lastTapTrackPosMs: 0.0
    /// Active beat-grid segment at the current playback position (zero per-frame work on single-BPM tracks).
    readonly property var activeBeatSegment: {
        const pts = PlaybackController.beatTimingPoints;
        if (!pts || pts.length === 0)
            return null;
        if (pts.length === 1)
            return pts[0];
        const tMs = PlaybackController.position * 1000.0;
        let chosen = pts[0];
        for (let i = 0; i < pts.length; ++i) {
            if (Number(pts[i].timeMs) <= tMs)
                chosen = pts[i];
            else
                break;
        }
        return chosen;
    }
    readonly property real liveBaseBpm: {
        const seg = overlay.activeBeatSegment;
        if (!seg)
            return 0.0;
        const beatLen = Number(seg.beatLengthMs) || 0.0;
        if (beatLen <= 0.0 || !isFinite(beatLen))
            return 0.0;
        const bpm = 60000.0 / beatLen;
        return (isFinite(bpm) && bpm > 0.0) ? bpm : 0.0;
    }
    readonly property real liveBpm: {
        if (overlay.liveBaseBpm <= 0.0)
            return 0.0;
        const rate = Math.max(0.25, Number(PlaybackController.speed) || 1.0);
        return overlay.liveBaseBpm * rate;
    }
    readonly property real liveBeatAnchorMs: {
        const seg = overlay.activeBeatSegment;
        return seg ? (Number(seg.timeMs) || 0.0) : 0.0;
    }
    property var onlineLyricsResults: []
    property string onlineLyricsMessage: ""
    property real lastVolume: 0.8
    readonly property real bassEnergy: {
        if (!overlay.visible || !PlaybackController.playing || AppSettings.reducedEffects || Motion.reduceMotion)
            return 0.0;
        const bands = PlaybackController.spectrum;
        if (!bands || bands.length < 4)
            return 0.0;
        const avg = (Number(bands[0]) + Number(bands[1]) + Number(bands[2]) + Number(bands[3])) * 0.25;
        return isFinite(avg) ? Math.max(0.0, Math.min(1.0, avg)) : 0.0;
    }
    // Use extracted Oklab cover accent when available; for monochrome/minimalist covers (artwork
    // present but achromatic), fall back to sleek moonlight silver-pearl instead of jarring red.
    property color stageAccent: PlaybackController.hasCoverAccent
        ? PlaybackController.coverAccent
        : (PlaybackController.artwork.toString() !== "" ? "#C4D2E8" : Theme.darkPalette.accent)

    Behavior on stageAccent {
        ColorAnimation {
            duration: Motion.reduceMotion ? 0 : Motion.durationColor
            easing.type: Easing.BezierSpline
            easing.bezierCurve: Motion.easeStandard
        }
    }
    readonly property var currentBookmarks: {
        void UserLibrary.revision;
        if (!PlaybackController.hasTrack || PlaybackController.currentPath === "")
            return [];
        return UserLibrary.trackBookmarks(PlaybackController.currentPath);
    }
    readonly property bool wide: width >= 920
    readonly property bool hasLyrics: LyricsModel.hasLyrics && !LyricsModel.instrumentalOnly
    // Hold the split-lyrics layout briefly across async track-switch lyric reloads so switching
    // between two songs that both have lyrics never bounces the cover to the center and back.
    property bool lyricsLayoutHold: false
    readonly property bool effectiveHasLyrics: overlay.hasLyrics || overlay.lyricsLayoutHold
    readonly property bool lyricsExpanded: (wide || immersiveStage) ? AppSettings.nowPlayingLyricsOpen : narrowLyrics
    readonly property bool showSplitLyrics: wide && effectiveHasLyrics && AppSettings.nowPlayingLyricsOpen
    readonly property bool showOnlyLyrics: !wide && effectiveHasLyrics && narrowLyrics

    Timer {
        id: lyricsLayoutHoldTimer
        interval: 420
        onTriggered: overlay.lyricsLayoutHold = false
    }

    onHasLyricsChanged: {
        if (overlay.hasLyrics) {
            overlay.lyricsLayoutHold = false;
            lyricsLayoutHoldTimer.stop();
        } else if (overlay.open && overlay.visible && PlaybackController.hasTrack && !LyricsModel.instrumentalOnly) {
            overlay.lyricsLayoutHold = true;
            lyricsLayoutHoldTimer.restart();
        }
    }

    onOpenChanged: {
        if (!overlay.open) {
            overlay.lyricsLayoutHold = false;
            lyricsLayoutHoldTimer.stop();
        }
    }

    function toggleLyrics(): void {
        if (overlay.wide || overlay.immersiveStage)
            AppSettings.nowPlayingLyricsOpen = !AppSettings.nowPlayingLyricsOpen;
        else
            overlay.narrowLyrics = !overlay.narrowLyrics;
    }

    signal closed()
    signal queueToggled()
    signal signalPathToggled()
    signal speedToggled()
    signal eqToggled()
    signal fullScreenToggled()
    signal cinemaToggled()
    signal orbStageToggled()
    signal artistClicked()
    signal addToPlaylistRequested()

    onFullScreenChanged: {
        overlay.chromeVisible = true;
        if (overlay.fullScreen || overlay.immersiveStage)
            chromeIdleTimer.restart();
    }
    onCinemaModeChanged: {
        overlay.chromeVisible = true;
        if (overlay.immersiveStage || overlay.fullScreen)
            chromeIdleTimer.restart();
    }
    onOrbStageModeChanged: {
        if (!overlay.orbStageMode)
            overlay.chartPickerOpen = false;
        overlay.chromeVisible = true;
        if (overlay.immersiveStage || overlay.fullScreen)
            chromeIdleTimer.restart();
    }

    function searchOnlineLyrics(): void {
        overlay.closeMenusExcept("");
        overlay.onlineLyricsOpen = true;
        onlineLyricsTitleInput.text = PlaybackController.title;
        onlineLyricsArtistInput.text = PlaybackController.artist;
        const meta = LibraryModel.entryMetadata(PlaybackController.currentPath);
        OnlineEnrichmentClient.searchLyrics(
            PlaybackController.title,
            PlaybackController.artist,
            String(meta.album ?? ""),
            PlaybackController.duration,
            PluginManager,
            LibraryModel,
            PlaybackController.currentPath);
    }

    function runCustomOnlineLyricsSearch(): void {
        const meta = LibraryModel.entryMetadata(PlaybackController.currentPath);
        OnlineEnrichmentClient.searchLyrics(
            onlineLyricsTitleInput.text,
            onlineLyricsArtistInput.text,
            String(meta.album ?? ""),
            PlaybackController.duration,
            PluginManager,
            LibraryModel,
            PlaybackController.currentPath);
    }

    Timer {
        id: optInAutoFetchTimer
        interval: 900
        repeat: false
        onTriggered: {
            if (!PlaybackController.hasTrack)
                return;
            if (!AppSettings.onlineAutoFetchLyrics && !AppSettings.onlineAutoFetchCover)
                return;
            const path = PlaybackController.currentPath;
            const isHttp = path.startsWith("http://") || path.startsWith("https://") || path.startsWith("online://");
            if (isHttp && (PlaybackController.liveStream || !AppSettings.onlineAutoFetchLyrics || LyricsModel.hasLyrics))
                return;
            const meta = isHttp ? ({}) : LibraryModel.entryMetadata(path);
            OnlineEnrichmentClient.maybeAutoFetchForTrack(
                path,
                PlaybackController.title,
                PlaybackController.artist,
                isHttp ? PlaybackController.album : String(meta.album ?? ""),
                PlaybackController.duration,
                LyricsModel.hasLyrics,
                isHttp ? true : (PlaybackController.artwork.toString() !== ""),
                LyricsModel,
                LibraryModel,
                PlaybackController,
                UserLibrary,
                PluginManager);
        }
    }

    function closeOpenPopover(): bool {
        if (overlay.cloudCollectOpen) {
            overlay.cloudCollectOpen = false;
            return true;
        }
        if (overlay.onlineLyricsOpen) {
            overlay.onlineLyricsOpen = false;
            return true;
        }
        if (overlay.lyricsStudioOpen) {
            overlay.lyricsStudioOpen = false;
            return true;
        }
        if (overlay.vocalMenuOpen) {
            overlay.vocalMenuOpen = false;
            return true;
        }
        if (overlay.visualMenuOpen) {
            overlay.visualMenuOpen = false;
            return true;
        }
        if (overlay.lyricsMenuOpen) {
            overlay.lyricsMenuOpen = false;
            return true;
        }
        if (overlay.sleepMenuOpen) {
            overlay.sleepMenuOpen = false;
            return true;
        }
        if (overlay.chartPickerOpen) {
            overlay.chartPickerOpen = false;
            return true;
        }
        return false;
    }

    // Choreographed track-switch transition channels (settled softly over ~260–360 ms).
    property real trackCoverScale: 1.0
    property real trackMetaOpacity: 1.0
    property real trackMetaSlideY: 0.0
    property real dockMetaOpacity: 1.0
    property real dockMetaSlideY: 0.0

    ParallelAnimation {
        id: trackSwitchAnim

        NumberAnimation {
            target: overlay
            property: "trackCoverScale"
            from: 0.955
            to: 1.0
            duration: 360
            easing.type: Easing.BezierSpline
            easing.bezierCurve: Motion.easeStandard
        }
        NumberAnimation {
            target: overlay
            property: "trackMetaOpacity"
            from: 0.0
            to: 1.0
            duration: 280
            easing.type: Easing.BezierSpline
            easing.bezierCurve: Motion.easeStandard
        }
        NumberAnimation {
            target: overlay
            property: "trackMetaSlideY"
            from: 8.0
            to: 0.0
            duration: 300
            easing.type: Easing.BezierSpline
            easing.bezierCurve: Motion.easeStandard
        }
        NumberAnimation {
            target: overlay
            property: "dockMetaOpacity"
            from: 0.0
            to: 1.0
            duration: 240
            easing.type: Easing.BezierSpline
            easing.bezierCurve: Motion.easeStandard
        }
        NumberAnimation {
            target: overlay
            property: "dockMetaSlideY"
            from: 5.0
            to: 0.0
            duration: 260
            easing.type: Easing.BezierSpline
            easing.bezierCurve: Motion.easeStandard
        }
    }

    Connections {
        target: PlaybackController
        function onTrackChanged() {
            overlay.chartPickerOpen = false;
            overlay.onlineLyricsOpen = false;
            OnlineEnrichmentClient.clearLyrics();
            if (AppSettings.onlineAutoFetchLyrics || AppSettings.onlineAutoFetchCover)
                optInAutoFetchTimer.restart();
            if (overlay.visible && !Motion.reduceMotion) {
                trackSwitchAnim.restart();
                if (giantBeatOrb.active)
                    giantBeatOrb.triggerTrackTransition();
                if (orbCoverItem.active)
                    orbCoverItem.triggerTrackTransition();
            }
        }
    }

    Timer {
        id: chromeIdleTimer
        interval: overlay.immersiveStage ? 2500 : 3200
        running: overlay.open && (overlay.fullScreen || overlay.immersiveStage) && overlay.chromeVisible
            && !overlay.sleepMenuOpen && !overlay.visualMenuOpen && !overlay.lyricsMenuOpen && !overlay.vocalMenuOpen
            && !overlay.queueOpen && !overlay.signalPathOpen && !overlay.chartPickerOpen
            && !overlay.speedOpen && !overlay.eqOpen && !overlay.onlineLyricsOpen && !overlay.lyricsStudioOpen
            && !overlay.cloudCollectOpen
        onTriggered: overlay.chromeVisible = false
    }

    Timer {
        id: titleCopiedTimer
        interval: 1400
        onTriggered: overlay.titleCopied = false
    }

    visible: opacity > 0.005 || slide.value < 0.995
    opacity: overlay.open ? 1.0 : 0.0

    Behavior on opacity {
        NumberAnimation {
            duration: Motion.reduceMotion ? 0 : (overlay.open ? Motion.durationMedium : Motion.durationShort)
            easing.type: Easing.BezierSpline
            easing.bezierCurve: overlay.open ? Motion.easeStandard : Motion.easeExit
        }
    }

    function formatTime(seconds: real): string {
        const s = Math.max(0, Math.floor(seconds));
        const m = Math.floor(s / 60);
        const rest = s % 60;
        return m + ":" + (rest < 10 ? "0" : "") + rest;
    }

    function speedLabel(speed: real): string {
        return speed.toFixed(2) + "×";
    }

    function sleepBadgeText(): string {
        if (PlaybackController.sleepAfterTrack)
            return qsTr("1 track");
        if (PlaybackController.sleepTimerRemaining > 0)
            return formatTime(PlaybackController.sleepTimerRemaining);
        return qsTr("Sleep");
    }

    function loopBadgeText(): string {
        if (PlaybackController.loopA >= 0 && PlaybackController.loopB > PlaybackController.loopA)
            return "A→B"; // not U+21C4: Inter and YaHei lack it (DESIGN_SYSTEM §3.1)
        if (PlaybackController.loopA >= 0)
            return "A…";
        return "A-B";
    }

    // 0 = open, 1 = closed: rises cleanly from below with a subtle spatial unfold (DESIGN_SYSTEM §7.4).
    Spring {
        id: slide
        spec: Motion.smooth
        target: overlay.open ? 0 : 1
    }

    // Block clicks from leaking to the library beneath and wake auto-hidden full-screen/immersive chrome.
    MouseArea {
        anchors.fill: parent
        hoverEnabled: true
        onPositionChanged: {
            if (overlay.fullScreen || overlay.immersiveStage) {
                overlay.chromeVisible = true;
                chromeIdleTimer.restart();
            }
        }
        onPressed: {
            if (overlay.fullScreen || overlay.immersiveStage) {
                overlay.chromeVisible = true;
                chromeIdleTimer.restart();
            }
        }
        onDoubleClicked: {
            if (overlay.cinemaMode)
                overlay.fullScreenToggled();
            else if (!overlay.orbStageMode && (PlaybackController.hasVideo || PlaybackController.hasStoryboard))
                overlay.cinemaToggled();
        }
    }

    Item {
        id: stage
        anchors.fill: parent
        transformOrigin: Item.Center
        scale: Motion.reduceMotion ? 1.0 : (1.0 - slide.value * 0.024)
        transform: Translate { y: Motion.reduceMotion ? 0 : slide.value * Theme.spacing.s32 }

        readonly property bool visualActive: (videoBackdrop.active && videoBackdrop.hasFrame)
            || (storyboardBackdrop.active && storyboardBackdrop.loaded)
        readonly property bool hideFluidBackdrop: visualActive || overlay.cinemaMode
        property real smoothPosition: 0.0
        /// Beat-synced luminous pulse [0..1] for the Rounded Square cover's wave border.
        property real squareBeatPulse: 0.0
        property real squareBeatKick: 0.0
        /// Real-time audio transient & climax impact [0..1] (multi-drum hits & chorus punch, restrained).
        property real squareImpact: 0.0
        property real squarePrevDrum: 0.0
        property real squarePrevMid: 0.0
        property real squareWaveTime: 0.0
        property real squareBreathPhase: 0.0
        property real squareMidEnergy: 0.0
        property real squareHighEnergy: 0.0

        Component.onCompleted: stage.smoothPosition = PlaybackController.position

        // Drive Storyboard, Video, Beat Orb, Rounded Square beat bleed, and synced Lyrics at full
        // native display refresh rate (60-240 Hz) via PlaybackController's lock-free QPC clock.
        FrameAnimation {
            id: visualClock
            running: overlay.visible && PlaybackController.playing
                && (videoBackdrop.active || storyboardBackdrop.active
                    || !Motion.reduceMotion
                    || ((overlay.showSplitLyrics || overlay.showOnlyLyrics
                        || (overlay.immersiveStage && AppSettings.nowPlayingLyricsOpen))
                        && overlay.hasLyrics && LyricsModel.synced))
            onTriggered: {
                stage.smoothPosition = PlaybackController.extrapolatedPosition();
                if (!Motion.reduceMotion && !overlay.orbCover && !overlay.immersiveStage) {
                    const rate = Math.max(0.25, PlaybackController.speed);
                    const earlyMs = 38.0 * rate;
                    const tMs = stage.smoothPosition * 1000.0 + AppSettings.beatVisualOffsetMs + earlyMs;
                    let tpTime = 0.0;
                    let beatLen = 500.0;
                    const pts = PlaybackController.beatTimingPoints;
                    if (pts && pts.length > 0) {
                        let chosen = pts[0];
                        for (let i = 0; i < pts.length; ++i) {
                            if (Number(pts[i].timeMs) <= tMs)
                                chosen = pts[i];
                            else
                                break;
                        }
                        tpTime = Number(chosen.timeMs) || 0.0;
                        beatLen = Number(chosen.beatLengthMs) || 500.0;
                    }
                    while (beatLen > 0.0 && beatLen < 50.0)
                        beatLen *= 2.0;
                    if (beatLen <= 0.0 || !isFinite(beatLen))
                        beatLen = 500.0;

                    let elapsed = (tMs - tpTime) % beatLen;
                    if (elapsed < 0.0)
                        elapsed += beatLen;
                    const maxAmp = Math.max(PlaybackController.meterLeftPeak, PlaybackController.meterRightPeak);
                    const rmsAvg = (PlaybackController.meterLeftRms + PlaybackController.meterRightRms) * 0.5;
                    const ampAdj = Math.min(1.0, 0.35 + maxAmp * 0.85) * (PlaybackController.kiaiActive ? 1.25 : 1.0);
                    let env = 0.0;
                    if (elapsed <= earlyMs) {
                        const u = elapsed / earlyMs;
                        env = 1.0 - (1.0 - u) * (1.0 - u);
                    } else {
                        const u = Math.min(1.0, (elapsed - earlyMs) / Math.max(80.0, beatLen - earlyMs));
                        env = Math.pow(1.0 - u, 3.2);
                    }
                    const dtMs = Math.min(50.0, Math.max(0.5, frameTime * 1000.0));
                    // Melody-rejecting kick-drum detector: pure sub-bass/kick (spec[0..4] ~32-85 Hz)
                    // vs melodic midrange (spec[10..19] ~220-1450 Hz) so melodic bridges stay calm.
                    let kickE = overlay.bassEnergy;
                    let midMelE = 0.0;
                    const spec = PlaybackController.spectrum;
                    if (spec && spec.length >= 20) {
                        kickE = (Number(spec[0]) * 1.2 + Number(spec[1]) * 1.3
                            + Number(spec[2]) * 1.1 + Number(spec[3]) * 0.8 + Number(spec[4]) * 0.6) / 5.0;
                        for (let bi = 10; bi < 20; ++bi)
                            midMelE += Number(spec[bi]) || 0.0;
                        midMelE *= 0.1;
                    }
                    const kickFlux = Math.max(0.0, kickE - stage.squarePrevDrum);
                    const midFlux = Math.max(0.0, midMelE - stage.squarePrevMid);
                    const kEnv = 1.0 - Math.exp(-dtMs / 75.0);
                    stage.squarePrevDrum += (kickE - stage.squarePrevDrum) * kEnv;
                    stage.squarePrevMid += (midMelE - stage.squarePrevMid) * kEnv;
                    const pureKickFlux = (kickE >= midMelE * 0.85 && kickFlux >= midFlux * 0.90) ? kickFlux : 0.0;

                    const intensity = Math.max(0.0, AppSettings.orbBeatIntensity);
                    if (!AppSettings.orbBeatSync) {
                        // Serene 4.6-second organic breathing pulse for ballads & ambient tracks.
                        stage.squareBreathPhase = (stage.squareBreathPhase + dtMs * 0.001 * (2.0 * Math.PI / 4.6)) % (2.0 * Math.PI);
                        const breathWave = 0.5 - 0.5 * Math.cos(stage.squareBreathPhase);
                        const targetBreath = Math.min(0.85, (0.14 + breathWave * 0.36 + rmsAvg * 0.24) * Math.max(0.35, Math.min(1.3, intensity)));
                        const kb = 1.0 - Math.exp(-dtMs / 180.0);
                        stage.squareBeatKick += (targetBreath - stage.squareBeatKick) * kb;
                        stage.squareBeatPulse += (targetBreath - stage.squareBeatPulse) * kb;
                        stage.squareImpact += (0.0 - stage.squareImpact) * kb;
                    } else {
                        stage.squareBeatKick = Math.min(1.0, env * ampAdj * intensity);
                        // Crisp beat attack with graceful release so Rounded Square / Vinyl / Prism
                        // always pulse cleanly on every beat with authentic osu!lazer responsiveness.
                        const rawPulse = Math.min(1.0, stage.squareBeatKick * 0.84 + overlay.bassEnergy * 0.34 * Math.min(1.3, intensity));
                        const k = rawPulse > stage.squareBeatPulse
                            ? (1.0 - Math.exp(-dtMs * 0.032))
                            : (1.0 - Math.exp(-dtMs * 0.009));
                        stage.squareBeatPulse += (rawPulse - stage.squareBeatPulse) * k;

                        const climaxLift = Math.min(1.0, Math.max(0.0, (rmsAvg - 0.36) * 1.45)
                            + (PlaybackController.kiaiActive ? 0.34 : 0.0));
                        const rawImpact = Math.min(1.0, (pureKickFlux * 3.2 + climaxLift * stage.squareBeatKick * 0.52) * intensity);
                        const ki = rawImpact > stage.squareImpact
                            ? (1.0 - Math.exp(-dtMs * 0.048))
                            : (1.0 - Math.exp(-dtMs * 0.0085));
                        stage.squareImpact += (rawImpact - stage.squareImpact) * ki;
                    }

                    // Smooth mid/high band envelopes & wave clock for the Rounded Square filament border.
                    let rawMid = 0.0;
                    let rawHigh = 0.0;
                    if (spec && spec.length >= 24) {
                        for (let bi = 6; bi < 14; ++bi)
                            rawMid += Number(spec[bi]) || 0.0;
                        rawMid = Math.min(1.0, rawMid / 8.0);
                        for (let bi = 14; bi < 24; ++bi)
                            rawHigh += Number(spec[bi]) || 0.0;
                        rawHigh = Math.min(1.0, rawHigh / 10.0);
                    }
                    const kBand = 1.0 - Math.exp(-dtMs * 0.018);
                    stage.squareMidEnergy += (rawMid - stage.squareMidEnergy) * kBand;
                    stage.squareHighEnergy += (rawHigh - stage.squareHighEnergy) * kBand;
                    stage.squareWaveTime = (stage.squareWaveTime + dtMs * 0.001 * (1.0 + stage.squareBeatKick * 0.55)) % 628.3185;
                } else {
                    stage.squareBeatKick = 0.0;
                    stage.squareBeatPulse = 0.0;
                    stage.squareImpact = 0.0;
                    stage.squarePrevDrum = 0.0;
                    stage.squareMidEnergy = 0.0;
                    stage.squareHighEnergy = 0.0;
                }
            }
        }

        Connections {
            target: PlaybackController
            function onPositionChanged(): void {
                if (!visualClock.running)
                    stage.smoothPosition = PlaybackController.position;
            }
            function onStateChanged(): void {
                stage.smoothPosition = PlaybackController.playing
                    ? PlaybackController.extrapolatedPosition()
                    : PlaybackController.position;
                if (!PlaybackController.playing) {
                    stage.squareBeatKick = 0.0;
                    stage.squareBeatPulse = 0.0;
                    stage.squareImpact = 0.0;
                    stage.squarePrevDrum = 0.0;
                }
            }
            function onTrackChanged(): void {
                stage.smoothPosition = PlaybackController.position;
                kiaiLights.reset();
            }
        }

        // Pure theater black base beneath video / storyboard so blurred cover art never bleeds through.
        Rectangle {
            anchors.fill: parent
            color: "#000000"
        }

        FluidBackground {
            anchors.fill: parent
            source: PlaybackController.artwork
            accentColor: overlay.stageAccent
            audioEnergy: overlay.bassEnergy
            kiaiActive: PlaybackController.kiaiActive && !overlay.cinemaMode
            active: overlay.visible && !stage.hideFluidBackdrop
            opacity: stage.hideFluidBackdrop ? 0.0 : 1.0
            visible: opacity > 0.01

            Behavior on opacity {
                NumberAnimation { duration: Motion.durationMedium; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
            }
        }

        // Crisp unblurred beatmap background image beneath Storyboard when the storyboard does NOT
        // explicitly hide the static beatmap BG (osu! wiki General Rules), or while waiting for a
        // delayed video/storyboard cue in Cinema Mode.
        Image {
            anchors.fill: parent
            source: PlaybackController.artwork
            fillMode: Image.PreserveAspectCrop
            asynchronous: true
            smooth: true
            opacity: (!videoBackdrop.hasFrame && storyboardBackdrop.hasSprites && !storyboardBackdrop.hidesBeatmapBackground)
                ? 1.0
                : ((overlay.cinemaMode && !stage.visualActive) ? 0.35 : 0.0)
            visible: opacity > 0.01

            Behavior on opacity {
                NumberAnimation { duration: Motion.durationMedium; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
            }
        }

        // Beatmap background video layer (osu! [Events] Video sync + offset, fades in seamlessly over cover)
        VideoBackdrop {
            id: videoBackdrop
            anchors.fill: parent
            source: PlaybackController.videoPath
            offsetMs: PlaybackController.videoOffsetMs
            position: stage.smoothPosition
            active: overlay.visible && PlaybackController.hasVideo
                && PlaybackController.videoBackdropEnabled && !Motion.reduceMotion
            opacity: hasFrame ? 1.0 : 0.0
            visible: opacity > 0.01

            Behavior on opacity {
                NumberAnimation { duration: Motion.durationMedium; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
            }
        }

        // osu! Storyboard GPU layer (DESIGN_SYSTEM §9.5: renders above video, completely untouched in Cinema Mode).
        // Bound to `loaded` (not `hasSprites`) so intentional blackout gaps stay pure theater black
        // and beat-synced flashes after gaps are never softened by an artificial fade-in.
        StoryboardBackdrop {
            id: storyboardBackdrop
            anchors.fill: parent
            source: PlaybackController.storyboardPath
            position: stage.smoothPosition - PlaybackController.storyboardOffsetMs / 1000.0
            active: overlay.visible && PlaybackController.hasStoryboard
                && PlaybackController.storyboardEnabled && !Motion.reduceMotion
            opacity: loaded ? 1.0 : 0.0
            visible: opacity > 0.01

            Behavior on opacity {
                NumberAnimation { duration: Motion.durationMedium; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
            }
        }

        // Readability scrim over background video / storyboard: 0.0 (completely off) in Cinema Mode,
        // subtle 0.36 in Beat Orb Stage, 0.42 in split Now Playing mode so lyrics and controls stay legible.
        Rectangle {
            anchors.fill: parent
            color: Theme.darkPalette.bgWindow
            opacity: overlay.cinemaMode ? 0.0 : (stage.visualActive ? (overlay.orbStageMode ? 0.36 : 0.42) : 0.0)
            visible: opacity > 0.01

            Behavior on opacity {
                NumberAnimation { duration: Motion.durationMedium; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
            }
        }

        // osu!lazer-inspired Kiai Time climax lighting layer: single-draw-call GPU additive
        // screen-edge rhythm curtains, sweeping concert beams, corner flares, and starlight fountains.
        // Sits behind Beat Orb, lyrics, and all controls (0.00 ms idle cost outside Kiai Time).
        KiaiLightsItem {
            id: kiaiLights
            anchors.fill: parent
            active: overlay.visible && !overlay.cinemaMode && !Motion.reduceMotion
                && (AppSettings.kiaiLightStyle !== "off" || AppSettings.kiaiBurstStyle !== "off")
            kiai: PlaybackController.kiaiActive
            playing: PlaybackController.playing
            stageMode: overlay.orbStageMode
            lightStyle: AppSettings.kiaiLightStyle
            lightIntensity: AppSettings.kiaiLightIntensity
            burstStyle: AppSettings.kiaiBurstStyle
            accentColor: overlay.stageAccent
            trackPositionMs: stage.smoothPosition * 1000.0
            timingPoints: PlaybackController.beatTimingPoints
            playbackRate: PlaybackController.speed
            beatOffsetMs: AppSettings.beatVisualOffsetMs
            beatIntensity: AppSettings.orbBeatIntensity
            energy: Math.max(overlay.bassEnergy, (PlaybackController.meterLeftRms + PlaybackController.meterRightRms) * 0.5)

            FrameAnimation {
                running: kiaiLights.animating
                onTriggered: kiaiLights.step(Math.min(50.0, Math.max(0.5, frameTime * 1000.0)))
            }
        }

        // Top controls bar (auto-fades and gently tucks up after idle in full-screen, Cinema, or Beat Orb Stage)
        Item {
            id: topBar
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            height: 56
            z: 5
            opacity: ((overlay.fullScreen || overlay.immersiveStage) && !overlay.chromeVisible) ? 0.0 : 1.0
            enabled: opacity > 0.05
            transform: Translate { y: Motion.reduceMotion ? 0 : (1.0 - topBar.opacity) * -10 }

            Behavior on opacity {
                NumberAnimation { duration: Motion.reduceMotion ? 0 : Motion.durationMedium; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
            }

            // Soft top-edge contrast vignette only while immersive stage HUD is awake.
            Rectangle {
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                height: 88
                visible: overlay.immersiveStage
                gradient: Gradient {
                    GradientStop { position: 0.0; color: Qt.rgba(0, 0, 0, 0.62) }
                    GradientStop { position: 1.0; color: "transparent" }
                }
            }

            IconButton {
                anchors.left: parent.left
                anchors.leftMargin: Theme.spacing.s20
                anchors.verticalCenter: parent.verticalCenter
                iconName: "chevronDown"
                iconSize: 22
                iconColor: Theme.darkPalette.labelPrimary
                hoverColor: Theme.darkPalette.fillHover
                accessibleName: qsTr("Close Now Playing")
                onClicked: overlay.closed()
            }

            Row {
                anchors.right: parent.right
                anchors.rightMargin: Theme.spacing.s20
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.spacing.s8

                // Subtle per-track lyric sync offset pill (visible when synced lyrics are shown)
                Rectangle {
                    id: offsetPill
                    visible: overlay.effectiveHasLyrics && (LyricsModel.synced || overlay.lyricsLayoutHold)
                        && (overlay.showSplitLyrics || overlay.showOnlyLyrics
                            || (overlay.immersiveStage && AppSettings.nowPlayingLyricsOpen))
                    anchors.verticalCenter: parent.verticalCenter
                    width: offsetRow.implicitWidth + Theme.spacing.s12
                    height: 30
                    radius: height / 2
                    color: Theme.darkPalette.surfaceSunken

                    property int holdDeltaMs: 0
                    property int holdTicks: 0

                    Timer {
                        id: offsetHoldTimer
                        interval: 110
                        repeat: true
                        onTriggered: {
                            if (offsetPill.holdDeltaMs === 0) {
                                stop();
                                return;
                            }
                            offsetPill.holdTicks += 1;
                            const mult = offsetPill.holdTicks > 10 ? 10 : (offsetPill.holdTicks > 4 ? 5 : 1);
                            LyricsModel.adjustOffsetMs(offsetPill.holdDeltaMs * mult);
                        }
                    }

                    WheelHandler {
                        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                        onWheel: event => {
                            const dir = event.angleDelta.y > 0 ? 1 : (event.angleDelta.y < 0 ? -1 : 0);
                            if (dir === 0)
                                return;
                            const step = (event.modifiers & Qt.ShiftModifier) ? 5000
                                : ((event.modifiers & Qt.ControlModifier) ? 100 : 500);
                            LyricsModel.adjustOffsetMs(dir * step);
                        }
                    }

                    Row {
                        id: offsetRow
                        anchors.centerIn: parent
                        spacing: Theme.spacing.s4

                        Label {
                            anchors.verticalCenter: parent.verticalCenter
                            text: "−0.1s"
                            textStyle: Theme.typography.micro
                            tabularNumbers: true
                            color: decOffArea.containsMouse ? Theme.darkPalette.labelPrimary : Theme.darkPalette.labelSecondary

                            MouseArea {
                                id: decOffArea
                                anchors.fill: parent
                                anchors.margins: -Theme.spacing.s4
                                hoverEnabled: true
                                acceptedButtons: Qt.LeftButton | Qt.RightButton
                                cursorShape: Qt.PointingHandCursor
                                onPressed: mouse => {
                                    const step = mouse.button === Qt.RightButton ? -1000
                                        : ((mouse.modifiers & Qt.ShiftModifier) ? -5000 : -100);
                                    LyricsModel.adjustOffsetMs(step);
                                    offsetPill.holdDeltaMs = step;
                                    offsetPill.holdTicks = 0;
                                    offsetHoldTimer.restart();
                                }
                                onReleased: {
                                    offsetHoldTimer.stop();
                                    offsetPill.holdDeltaMs = 0;
                                }
                                onCanceled: {
                                    offsetHoldTimer.stop();
                                    offsetPill.holdDeltaMs = 0;
                                }
                            }
                        }

                        Label {
                            anchors.verticalCenter: parent.verticalCenter
                            text: {
                                const s = LyricsModel.offsetMs / 1000.0;
                                if (Math.abs(s) < 0.01)
                                    return "0.0s";
                                return (s > 0 ? "+" : "−") + Math.abs(s).toFixed(1) + "s";
                            }
                            textStyle: Theme.typography.captionStrong
                            tabularNumbers: true
                            color: LyricsModel.offsetMs !== 0 ? Theme.darkPalette.accent : Theme.darkPalette.labelPrimary

                            MouseArea {
                                anchors.fill: parent
                                anchors.margins: -Theme.spacing.s4
                                acceptedButtons: Qt.LeftButton | Qt.RightButton
                                cursorShape: Qt.PointingHandCursor
                                onClicked: mouse => {
                                    if (mouse.button === Qt.RightButton) {
                                        LyricsModel.offsetMs = 0;
                                    } else {
                                        overlay.closeMenusExcept("lyrics");
                                        overlay.lyricsMenuOpen = !overlay.lyricsMenuOpen;
                                    }
                                }
                            }
                        }

                        Label {
                            anchors.verticalCenter: parent.verticalCenter
                            text: "+0.1s"
                            textStyle: Theme.typography.micro
                            tabularNumbers: true
                            color: incOffArea.containsMouse ? Theme.darkPalette.labelPrimary : Theme.darkPalette.labelSecondary

                            MouseArea {
                                id: incOffArea
                                anchors.fill: parent
                                anchors.margins: -Theme.spacing.s4
                                hoverEnabled: true
                                acceptedButtons: Qt.LeftButton | Qt.RightButton
                                cursorShape: Qt.PointingHandCursor
                                onPressed: mouse => {
                                    const step = mouse.button === Qt.RightButton ? 1000
                                        : ((mouse.modifiers & Qt.ShiftModifier) ? 5000 : 100);
                                    LyricsModel.adjustOffsetMs(step);
                                    offsetPill.holdDeltaMs = step;
                                    offsetPill.holdTicks = 0;
                                    offsetHoldTimer.restart();
                                }
                                onReleased: {
                                    offsetHoldTimer.stop();
                                    offsetPill.holdDeltaMs = 0;
                                }
                                onCanceled: {
                                    offsetHoldTimer.stop();
                                    offsetPill.holdDeltaMs = 0;
                                }
                            }
                        }
                    }
                }

                // Online stream one-click download pill (visible for non-live online streams & stream-cached tracks)
                Rectangle {
                    id: onlineDownloadPill
                    readonly property bool isOnlineStream: PlaybackController.hasTrack
                        && !PlaybackController.liveStream
                        && (PlaybackController.currentPath.startsWith("http://")
                            || PlaybackController.currentPath.startsWith("https://")
                            || PlaybackController.isOnlineStreamCached)
                    readonly property bool alreadyOnDisk: isOnlineStream
                        && PluginManager.downloadedCatalogVersion >= 0
                        && PluginManager.isOnlineTrackDownloaded(PlaybackController.title, PlaybackController.artist)
                    readonly property bool savedThisTrack: !PluginManager.onlineDownloading && (
                        alreadyOnDisk
                        || (PluginManager.onlineDownloadOk
                            && PluginManager.onlineDownloadTitle === PlaybackController.title
                            && PluginManager.onlineDownloadArtist === PlaybackController.artist))
                    visible: isOnlineStream
                    anchors.verticalCenter: parent.verticalCenter
                    width: onlineDlRow.implicitWidth + 2 * Theme.spacing.s12
                    height: 30
                    radius: height / 2
                    color: savedThisTrack || PluginManager.onlineDownloading
                        ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.24)
                        : onlineDlArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken
                    border.width: savedThisTrack || PluginManager.onlineDownloading ? 1 : 0
                    border.color: Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.50)

                    Behavior on color {
                        ColorAnimation {
                            duration: Motion.reduceMotion ? 0 : Motion.durationMicro
                            easing.type: Easing.BezierSpline
                            easing.bezierCurve: Motion.easeStandard
                        }
                    }

                    Row {
                        id: onlineDlRow
                        anchors.centerIn: parent
                        spacing: Theme.spacing.s4

                        Icon {
                            anchors.verticalCenter: parent.verticalCenter
                            name: "download"
                            size: 13
                            color: onlineDownloadPill.savedThisTrack || PluginManager.onlineDownloading
                                ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                        }

                        Label {
                            anchors.verticalCenter: parent.verticalCenter
                            text: PluginManager.onlineDownloading
                                ? qsTr("%1%").arg(Math.round(PluginManager.onlineDownloadProgress * 100))
                                : (onlineDownloadPill.savedThisTrack ? qsTr("Saved") : qsTr("Download"))
                            textStyle: Theme.typography.captionStrong
                            tabularNumbers: true
                            color: onlineDownloadPill.savedThisTrack || PluginManager.onlineDownloading
                                ? overlay.stageAccent : Theme.darkPalette.labelPrimary
                        }
                    }

                    MouseArea {
                        id: onlineDlArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            if (onlineDownloadPill.savedThisTrack) {
                                PluginManager.openDownloadsDirectory();
                            } else if (!PluginManager.onlineDownloading) {
                                PluginManager.downloadCurrentOnlineTrack(
                                    PlaybackController, LyricsModel, AppSettings.networkProxyUrl);
                            }
                        }
                    }
                }

                // Cloud account like pill (syncs to NetEase / QQ / Kugou "Liked Songs")
                Rectangle {
                    id: onlineCloudLikePill
                    readonly property string activePluginId: String(PluginManager.activeOnlineTrack.pluginId ?? "")
                    readonly property string activeTrackId: String(PluginManager.activeOnlineTrack.id ?? "")
                    readonly property bool supported: PlaybackController.hasTrack
                        && activePluginId !== "" && activeTrackId !== ""
                        && PluginManager.pluginSupportsCloudLike(activePluginId)
                    readonly property bool liked: supported
                        && PluginManager.cloudLikesVersion >= 0
                        && PluginManager.isCloudTrackLiked(activePluginId, activeTrackId)
                    visible: supported
                    anchors.verticalCenter: parent.verticalCenter
                    width: cloudLikeRow.implicitWidth + 2 * Theme.spacing.s12
                    height: 30
                    radius: height / 2
                    color: liked
                        ? Qt.rgba(Theme.color.danger.r, Theme.color.danger.g, Theme.color.danger.b, 0.24)
                        : cloudLikeArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken
                    border.width: liked ? 1 : 0
                    border.color: Qt.rgba(Theme.color.danger.r, Theme.color.danger.g, Theme.color.danger.b, 0.52)

                    Row {
                        id: cloudLikeRow
                        anchors.centerIn: parent
                        spacing: Theme.spacing.s4

                        Icon {
                            anchors.verticalCenter: parent.verticalCenter
                            name: onlineCloudLikePill.liked ? "heartFilled" : "heart"
                            size: 13
                            color: onlineCloudLikePill.liked ? Theme.color.danger : Theme.darkPalette.labelSecondary
                        }

                        Label {
                            anchors.verticalCenter: parent.verticalCenter
                            text: onlineCloudLikePill.liked ? qsTr("Liked") : qsTr("Like")
                            textStyle: Theme.typography.captionStrong
                            color: onlineCloudLikePill.liked ? Theme.color.danger : Theme.darkPalette.labelPrimary
                        }
                    }

                    MouseArea {
                        id: cloudLikeArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: PluginManager.toggleCloudTrackLike(PluginManager.activeOnlineTrack)
                    }
                }

                // Cloud account add-to-playlist pill (syncs directly to user's cloud playlists)
                Rectangle {
                    id: onlineCloudCollectPill
                    readonly property string activePluginId: String(PluginManager.activeOnlineTrack.pluginId ?? "")
                    readonly property string activeTrackId: String(PluginManager.activeOnlineTrack.id ?? "")
                    visible: PlaybackController.hasTrack
                        && activePluginId !== "" && activeTrackId !== ""
                        && PluginManager.pluginSupportsCloudPlaylistEdit(activePluginId)
                    anchors.verticalCenter: parent.verticalCenter
                    width: cloudCollectRow.implicitWidth + 2 * Theme.spacing.s12
                    height: 30
                    radius: height / 2
                    color: overlay.cloudCollectOpen
                        ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.24)
                        : cloudCollectArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken
                    border.width: overlay.cloudCollectOpen ? 1 : 0
                    border.color: Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.50)

                    Row {
                        id: cloudCollectRow
                        anchors.centerIn: parent
                        spacing: Theme.spacing.s4

                        Icon {
                            anchors.verticalCenter: parent.verticalCenter
                            name: "plus"
                            size: 13
                            color: overlay.cloudCollectOpen ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                        }

                        Label {
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("Collect")
                            textStyle: Theme.typography.captionStrong
                            color: overlay.cloudCollectOpen ? overlay.stageAccent : Theme.darkPalette.labelPrimary
                        }
                    }

                    MouseArea {
                        id: cloudCollectArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            overlay.cloudCollectOpen = true;
                            if (PluginManager.accountPlaylists.length === 0
                                && !PluginManager.accountPlaylistsLoading
                                && PluginManager.hasAccountPlaylistPlugins) {
                                PluginManager.loadAccountPlaylists();
                            }
                        }
                    }
                }

                // Cross-source lossless + rhythm-game companion indicator pill (e.g. local FLAC synced with osu! timing/SB)
                Rectangle {
                    visible: PlaybackController.companionLabel !== ""
                    anchors.verticalCenter: parent.verticalCenter
                    width: compPillLbl.implicitWidth + 2 * Theme.spacing.s12
                    height: 26
                    radius: height / 2
                    color: Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.22)
                    border.width: 1
                    border.color: Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.45)

                    Label {
                        id: compPillLbl
                        anchors.centerIn: parent
                        text: qsTr("+ %1 Sync").arg(PlaybackController.companionLabel)
                        textStyle: Theme.typography.micro
                        color: overlay.stageAccent
                    }
                }

                // A-B loop quick toggle pill
                Rectangle {
                    readonly property bool loopActive: PlaybackController.loopA >= 0
                    anchors.verticalCenter: parent.verticalCenter
                    width: abLabel.implicitWidth + 2 * Theme.spacing.s12
                    height: 30
                    radius: height / 2
                    color: loopActive ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.24)
                        : abArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken

                    Label {
                        id: abLabel
                        anchors.centerIn: parent
                        text: overlay.loopBadgeText()
                        textStyle: Theme.typography.captionStrong
                        tabularNumbers: true
                        color: parent.loopActive ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                    }
                    MouseArea {
                        id: abArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: PlaybackController.toggleLoopAB()
                    }
                }

                // Sleep timer quick pill
                Rectangle {
                    id: sleepPill
                    readonly property bool timerActive: PlaybackController.sleepTimerRemaining > 0 || PlaybackController.sleepAfterTrack
                    anchors.verticalCenter: parent.verticalCenter
                    width: sleepLabel.implicitWidth + 2 * Theme.spacing.s12
                    height: 30
                    radius: height / 2
                    color: timerActive ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.24)
                        : sleepArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken

                    Label {
                        id: sleepLabel
                        anchors.centerIn: parent
                        text: overlay.sleepBadgeText()
                        textStyle: Theme.typography.captionStrong
                        tabularNumbers: true
                        color: parent.timerActive ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                    }
                    MouseArea {
                        id: sleepArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            overlay.visualMenuOpen = false;
                            overlay.lyricsMenuOpen = false;
                            overlay.sleepMenuOpen = !overlay.sleepMenuOpen;
                        }
                    }
                }

                // osu! beatmap hitsound toggle + inline volume & sample source control (visible on osu! beatmaps)
                Rectangle {
                    id: hitsoundPill
                    visible: PlaybackController.hasHitsounds
                    anchors.verticalCenter: parent.verticalCenter
                    width: hsRow.implicitWidth + 2 * Theme.spacing.s12
                    height: 30
                    radius: height / 2
                    color: PlaybackController.hitsoundEnabled
                        ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.24)
                        : hsToggleArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken

                    WheelHandler {
                        enabled: PlaybackController.hitsoundEnabled
                        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                        onWheel: wheel => {
                            const delta = wheel.angleDelta.y > 0 ? 0.05 : -0.05;
                            PlaybackController.hitsoundGain = Math.max(0.05, Math.min(1.0, PlaybackController.hitsoundGain + delta));
                        }
                    }

                    Row {
                        id: hsRow
                        anchors.centerIn: parent
                        spacing: Theme.spacing.s8

                        Item {
                            id: hsToggleBtn
                            anchors.verticalCenter: parent.verticalCenter
                            width: hsLabel.implicitWidth
                            height: 24

                            Label {
                                id: hsLabel
                                anchors.centerIn: parent
                                text: qsTr("Hitsounds")
                                textStyle: Theme.typography.captionStrong
                                color: PlaybackController.hitsoundEnabled ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                            }
                            MouseArea {
                                id: hsToggleArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: PlaybackController.hitsoundEnabled = !PlaybackController.hitsoundEnabled
                            }
                            Tooltip {
                                target: hsToggleBtn
                                hovered: hsToggleArea.containsMouse
                                suppressed: hsToggleArea.pressed
                                preferredSide: "bottom"
                                text: PlaybackController.hitsoundEnabled
                                    ? (PlaybackController.hasBeatmapHitsoundSamples && PlaybackController.hitsoundUseBeatmapSamples
                                        ? qsTr("Hitsounds on (beatmap samples) — click to mute")
                                        : qsTr("Hitsounds on (built-in synth) — click to mute"))
                                    : qsTr("Enable beatmap hitsounds")
                            }
                        }

                        // Compact inline volume slider + percentage when enabled
                        Slider {
                            id: hsVolumeSlider
                            visible: PlaybackController.hitsoundEnabled
                            anchors.verticalCenter: parent.verticalCenter
                            width: 72
                            value: Math.max(0, Math.min(1, (PlaybackController.hitsoundGain - 0.05) / 0.95))
                            stepSize: 0.05
                            accessibleName: qsTr("Hitsound volume")
                            trackColor: Theme.darkPalette.fillTrack
                            fillColor: overlay.stageAccent
                            knobColor: Theme.darkPalette.labelPrimary
                            onMoved: v => PlaybackController.hitsoundGain = 0.05 + v * 0.95
                        }

                        Label {
                            visible: PlaybackController.hitsoundEnabled
                            anchors.verticalCenter: parent.verticalCenter
                            text: Math.round(PlaybackController.hitsoundGain * 100) + "%"
                            textStyle: Theme.typography.captionStrong
                            tabularNumbers: true
                            color: Theme.darkPalette.labelPrimary
                        }

                        // Quick Map / Synth source switcher when the beatmap bundles custom hitsound files
                        Rectangle {
                            id: hsSourceChip
                            visible: PlaybackController.hitsoundEnabled && PlaybackController.hasBeatmapHitsoundSamples
                            anchors.verticalCenter: parent.verticalCenter
                            width: hsSourceLabel.implicitWidth + 2 * Theme.spacing.s8
                            height: 20
                            radius: height / 2
                            color: PlaybackController.hitsoundUseBeatmapSamples
                                ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.34)
                                : hsSourceArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken

                            Label {
                                id: hsSourceLabel
                                anchors.centerIn: parent
                                text: PlaybackController.hitsoundUseBeatmapSamples ? qsTr("Map") : qsTr("Synth")
                                textStyle: Theme.typography.captionStrong
                                color: PlaybackController.hitsoundUseBeatmapSamples
                                    ? Theme.darkPalette.labelPrimary : Theme.darkPalette.labelSecondary
                            }
                            MouseArea {
                                id: hsSourceArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: PlaybackController.hitsoundUseBeatmapSamples = !PlaybackController.hitsoundUseBeatmapSamples
                            }
                            Tooltip {
                                target: hsSourceChip
                                hovered: hsSourceArea.containsMouse
                                suppressed: hsSourceArea.pressed
                                preferredSide: "bottom"
                                text: PlaybackController.hitsoundUseBeatmapSamples
                                    ? qsTr("Using beatmap custom hitsounds — click for built-in synth")
                                    : qsTr("Using built-in synth — click to prefer beatmap custom hitsounds")
                            }
                        }
                    }
                }

                IconButton {
                    visible: PlaybackController.hasVideo
                    iconName: "video"
                    iconColor: PlaybackController.videoBackdropEnabled ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                    hoverColor: Theme.darkPalette.fillHover
                    highlighted: PlaybackController.videoBackdropEnabled
                    accessibleName: PlaybackController.videoBackdropEnabled
                        ? qsTr("Disable Background Video") : qsTr("Enable Background Video")
                    onClicked: PlaybackController.videoBackdropEnabled = !PlaybackController.videoBackdropEnabled
                }

                // Online MV Backdrop loader pill (works on any song when an online MV plugin is enabled)
                Rectangle {
                    id: onlineMvPill
                    visible: PlaybackController.hasTrack && PluginManager.hasOnlineMvPlugins
                        && (!PlaybackController.hasVideo || PluginManager.onlineMvLoading)
                    anchors.verticalCenter: parent.verticalCenter
                    width: onlineMvRow.implicitWidth + 2 * Theme.spacing.s12
                    height: 30
                    radius: height / 2
                    color: PluginManager.onlineMvLoading
                        ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.26)
                        : (onlineMvArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken)
                    border.width: PluginManager.onlineMvLoading || PluginManager.onlineMvError !== "" ? 1 : 0
                    border.color: PluginManager.onlineMvError !== ""
                        ? Qt.rgba(1.0, 0.42, 0.42, 0.55)
                        : Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.55)

                    Row {
                        id: onlineMvRow
                        anchors.centerIn: parent
                        spacing: Theme.spacing.s4

                        Icon {
                            anchors.verticalCenter: parent.verticalCenter
                            name: "video"
                            size: 14
                            color: PluginManager.onlineMvLoading ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                        }
                        Label {
                            anchors.verticalCenter: parent.verticalCenter
                            text: PluginManager.onlineMvLoading
                                ? (PluginManager.onlineMvProgress > 0.01
                                    ? qsTr("MV %1%").arg(Math.round(PluginManager.onlineMvProgress * 100))
                                    : qsTr("MV…"))
                                : qsTr("MV")
                            textStyle: Theme.typography.captionStrong
                            tabularNumbers: true
                            color: PluginManager.onlineMvLoading ? overlay.stageAccent : Theme.darkPalette.labelPrimary
                        }
                    }

                    MouseArea {
                        id: onlineMvArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: PluginManager.loadOnlineMvForCurrentTrack()
                    }
                    Tooltip {
                        target: onlineMvPill
                        hovered: onlineMvArea.containsMouse
                        suppressed: onlineMvArea.pressed
                        preferredSide: "bottom"
                        text: PluginManager.onlineMvLoading
                            ? qsTr("Downloading MV backdrop — click to cancel")
                            : (PluginManager.onlineMvError !== ""
                                ? PluginManager.onlineMvError
                                : qsTr("Fetch online MV as synchronized background video"))
                    }
                }
                IconButton {
                    visible: PlaybackController.hasStoryboard
                    iconName: "smart"
                    iconColor: PlaybackController.storyboardEnabled ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                    hoverColor: Theme.darkPalette.fillHover
                    highlighted: PlaybackController.storyboardEnabled
                    accessibleName: PlaybackController.storyboardEnabled
                        ? qsTr("Disable Storyboard") : qsTr("Enable Storyboard")
                    onClicked: PlaybackController.storyboardEnabled = !PlaybackController.storyboardEnabled
                }

                // Pure Cinema Mode toggle pill (hides cover, scrim, blur & UI for unobstructed Video / Storyboard)
                Rectangle {
                    visible: PlaybackController.hasVideo || PlaybackController.hasStoryboard || overlay.cinemaMode
                    anchors.verticalCenter: parent.verticalCenter
                    width: cinemaLabel.implicitWidth + 2 * Theme.spacing.s12
                    height: 30
                    radius: height / 2
                    color: overlay.cinemaMode
                        ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.28)
                        : cinemaArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken

                    Label {
                        id: cinemaLabel
                        anchors.centerIn: parent
                        text: overlay.cinemaMode ? qsTr("Exit Cinema") : qsTr("Cinema")
                        textStyle: Theme.typography.captionStrong
                        color: overlay.cinemaMode ? overlay.stageAccent : Theme.darkPalette.labelPrimary
                    }
                    MouseArea {
                        id: cinemaArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: overlay.cinemaToggled()
                    }
                }

                // Immersive Beat Orb Stage toggle pill (osu!-style giant pulsing center orb)
                Rectangle {
                    visible: PlaybackController.hasTrack || overlay.orbStageMode
                    anchors.verticalCenter: parent.verticalCenter
                    width: orbStageLabel.implicitWidth + 2 * Theme.spacing.s12
                    height: 30
                    radius: height / 2
                    color: overlay.orbStageMode
                        ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.28)
                        : orbStageArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken

                    Label {
                        id: orbStageLabel
                        anchors.centerIn: parent
                        text: overlay.orbStageMode ? qsTr("Exit Beat Orb") : qsTr("Beat Orb")
                        textStyle: Theme.typography.captionStrong
                        color: overlay.orbStageMode ? overlay.stageAccent : Theme.darkPalette.labelPrimary
                    }
                    MouseArea {
                        id: orbStageArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: overlay.orbStageToggled()
                    }
                }

                // Live Visual Effects & Beat Orb Customization popover button
                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: visualBtnLabel.implicitWidth + 2 * Theme.spacing.s12
                    height: 30
                    radius: height / 2
                    color: overlay.visualMenuOpen
                        ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.28)
                        : visualBtnArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken

                    Label {
                        id: visualBtnLabel
                        anchors.centerIn: parent
                        text: qsTr("Visuals")
                        textStyle: Theme.typography.captionStrong
                        color: overlay.visualMenuOpen ? overlay.stageAccent : Theme.darkPalette.labelPrimary
                    }
                    MouseArea {
                        id: visualBtnArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            overlay.sleepMenuOpen = false;
                            overlay.lyricsMenuOpen = false;
                            overlay.visualMenuOpen = !overlay.visualMenuOpen;
                        }
                    }
                }
                // Dedicated Lyrics Tools pill (Online Lyrics Search, Lyrics Studio, Style & Size)
                // Quick Lyrics Translation toggle / on-demand online translate pill ("译")
                Rectangle {
                    id: lyricTranslatePill
                    readonly property bool activeOn: LyricsModel.translating || (LyricsModel.hasTranslation && AppSettings.showLyricsTranslation)
                    readonly property string targetLangCode: {
                        const eff = String(LanguageManager.effectiveLanguage ?? "zh_CN");
                        if (eff === "ja") return "ja";
                        if (eff === "en") return "en";
                        return "zh-CN";
                    }
                    anchors.verticalCenter: parent.verticalCenter
                    visible: PlaybackController.hasTrack && LyricsModel.hasLyrics && !LyricsModel.instrumentalOnly
                    width: lyricTranslateLabel.implicitWidth + 2 * Theme.spacing.s8
                    height: 30
                    radius: height / 2
                    color: activeOn
                        ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.28)
                        : lyricTranslateArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken
                    border.width: activeOn ? 1 : 0
                    border.color: Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.55)

                    Label {
                        id: lyricTranslateLabel
                        anchors.centerIn: parent
                        text: LyricsModel.translating ? qsTr("Translating…") : qsTr("TR")
                        textStyle: Theme.typography.captionStrong
                        color: lyricTranslatePill.activeOn ? overlay.stageAccent : Theme.darkPalette.labelPrimary
                    }

                    MouseArea {
                        id: lyricTranslateArea
                        anchors.fill: parent
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: mouse => {
                            if (LyricsModel.translating)
                                return;
                            if (mouse.button === Qt.RightButton) {
                                AppSettings.showLyricsTranslation = true;
                                LyricsModel.translateCurrentLyrics(
                                    lyricTranslatePill.targetLangCode, AppSettings.networkProxyUrl, true);
                                return;
                            }
                            if (LyricsModel.hasTranslation) {
                                AppSettings.showLyricsTranslation = !AppSettings.showLyricsTranslation;
                            } else {
                                AppSettings.showLyricsTranslation = true;
                                LyricsModel.translateCurrentLyrics(
                                    lyricTranslatePill.targetLangCode, AppSettings.networkProxyUrl, false);
                            }
                        }
                    }
                }

                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    visible: PlaybackController.hasTrack
                    width: lyricsMenuPillLabel.implicitWidth + 2 * Theme.spacing.s12
                    height: 30
                    radius: height / 2
                    color: (overlay.lyricsMenuOpen || overlay.onlineLyricsOpen)
                        ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.28)
                        : lyricsMenuBtnArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken
                    border.width: (overlay.lyricsMenuOpen || overlay.onlineLyricsOpen) ? 1 : 0
                    border.color: Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.55)

                    Label {
                        id: lyricsMenuPillLabel
                        anchors.centerIn: parent
                        text: qsTr("Lyrics")
                        textStyle: Theme.typography.captionStrong
                        color: (overlay.lyricsMenuOpen || overlay.onlineLyricsOpen) ? overlay.stageAccent : Theme.darkPalette.labelPrimary
                    }
                    MouseArea {
                        id: lyricsMenuBtnArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            overlay.sleepMenuOpen = false;
                            overlay.visualMenuOpen = false;
                            overlay.lyricsMenuOpen = !overlay.lyricsMenuOpen;
                        }
                    }
                }
                IconButton {
                    iconName: AppSettings.desktopLyricsOpen && AppSettings.desktopLyricsLocked ? "unlock" : "desktopLyrics"
                    iconColor: AppSettings.desktopLyricsOpen ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                    hoverColor: Theme.darkPalette.fillHover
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
                    visible: overlay.effectiveHasLyrics
                    iconName: "lyrics"
                    iconColor: overlay.lyricsExpanded ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                    hoverColor: Theme.darkPalette.fillHover
                    highlighted: overlay.lyricsExpanded
                    accessibleName: overlay.lyricsExpanded ? qsTr("Hide Lyrics") : qsTr("Show Lyrics")
                    onClicked: overlay.toggleLyrics()
                }
                IconButton {
                    visible: PlaybackController.hasTrack
                    iconName: "mic"
                    iconColor: PlaybackController.vocalReduction > 0.01 ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                    hoverColor: Theme.darkPalette.fillHover
                    highlighted: overlay.vocalMenuOpen || PlaybackController.vocalReduction > 0.01
                    accessibleName: qsTr("Vocal Level")
                    onClicked: {
                        const next = !overlay.vocalMenuOpen;
                        overlay.closeMenusExcept("vocal");
                        overlay.vocalMenuOpen = next;
                    }
                }
                IconButton {
                    iconName: "eq"
                    iconColor: PlaybackController.eqActive ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                    hoverColor: Theme.darkPalette.fillHover
                    highlighted: overlay.eqOpen || PlaybackController.eqActive
                    accessibleName: qsTr("Equalizer")
                    onClicked: overlay.eqToggled()
                }
                IconButton {
                    iconName: "signal"
                    iconColor: PlaybackController.bitPerfect ? Theme.darkPalette.success : Theme.darkPalette.labelSecondary
                    hoverColor: Theme.darkPalette.fillHover
                    highlighted: overlay.signalPathOpen
                    accessibleName: qsTr("Signal Path")
                    onClicked: overlay.signalPathToggled()
                }
                IconButton {
                    iconName: "queue"
                    iconColor: Theme.darkPalette.labelSecondary
                    hoverColor: Theme.darkPalette.fillHover
                    highlighted: overlay.queueOpen
                    accessibleName: qsTr("Up Next")
                    onClicked: overlay.queueToggled()
                }

                // Immersive full-screen toggle pill (F11)
                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: fsLabel.implicitWidth + 2 * Theme.spacing.s12
                    height: 30
                    radius: height / 2
                    color: overlay.fullScreen ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.24)
                        : fsArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken

                    Label {
                        id: fsLabel
                        anchors.centerIn: parent
                        text: overlay.fullScreen ? qsTr("Exit Full Screen") : qsTr("Full Screen")
                        textStyle: Theme.typography.captionStrong
                        color: overlay.fullScreen ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                    }
                    MouseArea {
                        id: fsArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: overlay.fullScreenToggled()
                    }
                }
            }
        }

            // Main content area (fades and gently recedes in Cinema Mode or Beat Orb Stage)
        Item {
            id: body
            anchors.top: topBar.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            opacity: overlay.immersiveStage ? 0.0 : 1.0
            enabled: !overlay.immersiveStage
            visible: opacity > 0.01
            transformOrigin: Item.Center
            scale: Motion.reduceMotion ? 1.0 : (0.97 + 0.03 * body.opacity)

            Behavior on opacity {
                NumberAnimation {
                    duration: Motion.reduceMotion ? 0 : Motion.durationMedium
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: Motion.easeStandard
                }
            }

            // 1 = split layout (cover left 44%, lyrics right 56%), 0 = centered cover (no lyrics or collapsed).
            Spring {
                id: lyricsSplit
                spec: Motion.smooth
                target: overlay.showSplitLyrics ? 1 : 0
            }

            // Left (or centered) cover & controls pane
            Item {
                id: leftPane
                opacity: overlay.showOnlyLyrics ? 0.0 : 1.0
                visible: opacity > 0.01
                enabled: !overlay.showOnlyLyrics
                transformOrigin: Item.Center
                scale: Motion.reduceMotion ? 1.0 : (0.96 + 0.04 * leftPane.opacity)
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                x: 0
                width: overlay.wide ? Math.round(parent.width * 0.44) : parent.width
                transform: Translate {
                    x: overlay.wide
                        ? Math.round((1.0 - lyricsSplit.value) * (body.width - leftPane.width) / 2)
                        : 0
                }

                Behavior on opacity {
                    NumberAnimation {
                        duration: Motion.reduceMotion ? 0 : (overlay.showOnlyLyrics ? Motion.durationShort : Motion.durationMedium)
                        easing.type: Easing.BezierSpline
                        easing.bezierCurve: overlay.showOnlyLyrics ? Motion.easeExit : Motion.easeStandard
                    }
                }

                Column {
                    id: playerColumn
                    readonly property real innerWidth: Math.min(380, leftPane.width - 2 * Theme.spacing.s32)
                    readonly property real artSize: Math.max(168, Math.min(innerWidth, leftPane.height - 384))

                    anchors.centerIn: parent
                    width: innerWidth
                    spacing: Theme.spacing.s16

                    // Cover art: user-selectable Rounded Square or osu!-style pulsing Beat Orb
                    Item {
                        id: coverWrap
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: playerColumn.artSize
                        height: playerColumn.artSize
                        opacity: overlay.coverHiddenForTransition ? 0.0 : 1.0
                        transformOrigin: Item.Center
                        scale: overlay.orbCover ? 1.0 : overlay.trackCoverScale

                        // Signature Apple Music cover elevation: tucks gently to 0.88 when paused
                        // and blooms to 1.00 with deep ambient shadow while playing.
                        Spring {
                            id: artPlayScale
                            spec: Motion.smooth
                            target: PlaybackController.playing ? 1.0 : 0.88
                        }

                        readonly property real playLift: Math.max(0.0, Math.min(1.0, (artPlayScale.value - 0.88) / 0.12))
                        readonly property bool coverHovered: squareCoverArea.containsMouse || orbCoverItem.hovered || styleSwitchArea.containsMouse

                        // Apple Music Rounded Square cover presentation: poised sleeve over a calm
                        // gallery shadow, framed by a razor-thin audio-reactive liquid-glass wave filament.
                        Item {
                            id: squareCoverRoot
                            readonly property bool shown: overlay.squareCover || (overlay.extensionCover && extensionCoverLoader.status === Loader.Error)
                            anchors.fill: parent
                            opacity: shown ? 1.0 : 0.0
                            visible: opacity > 0.01
                            enabled: shown
                            transformOrigin: Item.Center
                            scale: Motion.reduceMotion
                                ? 1.0
                                : (artPlayScale.value * (0.94 + 0.06 * squareCoverRoot.opacity) * (1.0 + stage.squareBeatPulse * 0.004 + stage.squareImpact * 0.0035))

                            Behavior on opacity {
                                NumberAnimation {
                                    duration: Motion.reduceMotion ? 0 : Motion.durationMedium
                                    easing.type: Easing.BezierSpline
                                    easing.bezierCurve: Motion.easeStandard
                                }
                            }

                            // Soft padded dark elevation shadow beneath the album sleeve (never puffs or bloats)
                            Item {
                                id: squareShadowCanvas
                                width: 160
                                height: 160
                                visible: false

                                Rectangle {
                                    anchors.centerIn: parent
                                    width: 96
                                    height: 96
                                    radius: 10
                                    color: "#000000"
                                }
                            }

                            MultiEffect {
                                readonly property real pad: Math.round(squareCoverRoot.width * 0.28)
                                anchors.fill: parent
                                anchors.margins: -pad
                                anchors.topMargin: -(pad - Math.round(12 + coverWrap.playLift * 10))
                                anchors.bottomMargin: -(pad + Math.round(12 + coverWrap.playLift * 10))
                                source: squareShadowCanvas
                                visible: !AppSettings.reducedEffects
                                autoPaddingEnabled: false
                                blurEnabled: true
                                blur: 1.0
                                blurMax: 42
                                opacity: 0.36 + coverWrap.playLift * 0.26
                            }

                            Artwork {
                                anchors.fill: parent
                                radius: Theme.radius.r16
                                crossfade: true
                                forceDarkPlaceholder: true
                                source: PlaybackController.artwork
                            }

                            // Refined sapphire-glass chamfer bezel + ultra-thin concentric specular hairline.
                            // Strictly straight & parallel to the rounded sleeve — zero wobble, zero bloat.
                            ShaderEffect {
                                id: squareWaveBorder
                                anchors.fill: parent
                                anchors.margins: -22
                                visible: !AppSettings.reducedEffects && !Motion.reduceMotion
                                property real uQuadW: width
                                property real uQuadH: height
                                property real uCoverW: squareCoverRoot.width
                                property real uCoverH: squareCoverRoot.height
                                property real uRadius: Theme.radius.r16
                                property real uTime: stage.squareWaveTime
                                property real uBass: overlay.bassEnergy
                                property real uMid: stage.squareMidEnergy
                                property real uHigh: stage.squareHighEnergy
                                property real uBeat: stage.squareBeatPulse
                                property real uImpact: stage.squareImpact
                                property real uSaturation: AppSettings.visualSaturation
                                property real uActive: PlaybackController.playing ? 1.0 : 0.0
                                property color uAccent: overlay.stageAccent
                                fragmentShader: "qrc:/opus/shaders/square_frame.frag.qsb"

                                Behavior on uActive {
                                    NumberAnimation {
                                        duration: Motion.reduceMotion ? 0 : Motion.durationMedium
                                        easing.type: Easing.BezierSpline
                                        easing.bezierCurve: Motion.easeStandard
                                    }
                                }
                            }

                            // Crisp 1 px glass edge fallback for reduced-effects / reduced-motion modes
                            Rectangle {
                                anchors.fill: parent
                                visible: AppSettings.reducedEffects || Motion.reduceMotion
                                radius: Theme.radius.r16
                                antialiasing: true
                                color: "transparent"
                                border.width: 1
                                border.color: Qt.rgba(1, 1, 1, 0.16)
                            }

                            MouseArea {
                                id: squareCoverArea
                                anchors.fill: parent
                                hoverEnabled: true
                            }
                        }

                        // osu!-inspired pulsing Beat Orb cover presentation
                        BeatOrb {
                            id: orbCoverItem
                            anchors.fill: parent
                            opacity: overlay.orbCover ? 1.0 : 0.0
                            visible: opacity > 0.01
                            enabled: overlay.orbCover
                            transformOrigin: Item.Center
                            scale: Motion.reduceMotion ? 1.0 : (0.93 + 0.07 * orbCoverItem.opacity)
                            active: overlay.visible && !overlay.immersiveStage && visible

                            Behavior on opacity {
                                NumberAnimation {
                                    duration: Motion.reduceMotion ? 0 : Motion.durationMedium
                                    easing.type: Easing.BezierSpline
                                    easing.bezierCurve: Motion.easeStandard
                                }
                            }
                            source: PlaybackController.artwork
                            trackPositionMs: stage.smoothPosition * 1000.0
                            timingPoints: PlaybackController.beatTimingPoints
                            playbackRate: PlaybackController.speed
                            bands: PlaybackController.spectrum
                            peakLevel: Math.max(PlaybackController.meterLeftPeak, PlaybackController.meterRightPeak)
                            rmsLevel: (PlaybackController.meterLeftRms + PlaybackController.meterRightRms) * 0.5
                            accentColor: overlay.stageAccent
                            playing: PlaybackController.playing
                            kiaiBoost: PlaybackController.kiaiActive
                            stageMode: false
                            spectrumScale: AppSettings.orbSpectrumScale
                            beatIntensity: AppSettings.orbBeatIntensity
                            beatSync: AppSettings.orbBeatSync
                            rotationSpeed: 1.0
                            outerRotationSpeed: AppSettings.orbOuterRingSpeed
                            outerRotationDirection: AppSettings.orbOuterRingDirection
                            innerRotationSpeed: AppSettings.orbInnerRingSpeed
                            innerRotationDirection: AppSettings.orbInnerRingDirection
                            coverRotationSpeed: AppSettings.orbCoverRotationSpeed
                            coverRotationDirection: AppSettings.orbCoverRotationDirection
                            colorSaturation: AppSettings.visualSaturation
                            barCount: AppSettings.orbBarCount
                            beatOffsetMs: AppSettings.beatVisualOffsetMs
                            arcsEnabled: AppSettings.orbShowArcs
                            peaksEnabled: AppSettings.orbShowPeaks
                            particlesEnabled: AppSettings.orbShowParticles
                            rippleEnabled: AppSettings.orbShowRipple
                        }

                        // Optional Hi-Fi spinning Vinyl Turntable cover presentation
                        VinylTurntable {
                            id: vinylCoverItem
                            anchors.fill: parent
                            opacity: overlay.vinylCover ? 1.0 : 0.0
                            visible: opacity > 0.01
                            enabled: overlay.vinylCover
                            transformOrigin: Item.Center
                            scale: Motion.reduceMotion ? 1.0 : (0.93 + 0.07 * vinylCoverItem.opacity)
                            active: overlay.visible && !overlay.immersiveStage && visible

                            Behavior on opacity {
                                NumberAnimation {
                                    duration: Motion.reduceMotion ? 0 : Motion.durationMedium
                                    easing.type: Easing.BezierSpline
                                    easing.bezierCurve: Motion.easeStandard
                                }
                            }
                            source: PlaybackController.artwork
                            accentColor: overlay.stageAccent
                            playing: PlaybackController.playing
                            playbackRate: PlaybackController.speed
                            rotationSpeed: AppSettings.vinylRotationSpeed
                            rotationDirection: AppSettings.vinylRotationDirection
                            beatPulse: vinylCoverItem.active ? stage.squareBeatPulse : 0.0
                            beatIntensity: AppSettings.orbBeatIntensity
                            colorSaturation: AppSettings.visualSaturation
                            onClicked: {
                                if (PlaybackController.hasTrack)
                                    PlaybackController.togglePlay();
                            }
                        }

                        // GPU GLSL Shader visual theme ("Prism Shader")
                        PrismShaderCover {
                            id: prismCoverItem
                            anchors.fill: parent
                            opacity: overlay.prismCover ? 1.0 : 0.0
                            visible: opacity > 0.01
                            enabled: overlay.prismCover
                            transformOrigin: Item.Center
                            scale: Motion.reduceMotion ? 1.0 : (0.93 + 0.07 * prismCoverItem.opacity)
                            active: overlay.visible && !overlay.immersiveStage && visible

                            Behavior on opacity {
                                NumberAnimation {
                                    duration: Motion.reduceMotion ? 0 : Motion.durationMedium
                                    easing.type: Easing.BezierSpline
                                    easing.bezierCurve: Motion.easeStandard
                                }
                            }
                            source: PlaybackController.artwork
                            accentColor: overlay.stageAccent
                            playing: PlaybackController.playing
                            playbackRate: PlaybackController.speed
                            bands: prismCoverItem.active ? PlaybackController.spectrum : []
                            rmsLevel: prismCoverItem.active
                                ? (PlaybackController.meterLeftRms + PlaybackController.meterRightRms) * 0.5 : 0.0
                            beatPulse: prismCoverItem.active ? stage.squareBeatPulse : 0.0
                            beatIntensity: AppSettings.orbBeatIntensity
                            colorSaturation: AppSettings.visualSaturation
                            outerRotationSpeed: AppSettings.orbOuterRingSpeed
                            outerRotationDirection: AppSettings.orbOuterRingDirection
                            coverRotationSpeed: AppSettings.orbCoverRotationSpeed
                            coverRotationDirection: AppSettings.orbCoverRotationDirection
                            onClicked: {
                                if (PlaybackController.hasTrack)
                                    PlaybackController.togglePlay();
                            }
                        }

                        // Extension-supplied custom cover/visual theme host (loaded dynamically by qmlSource,
                        // with safe property guards and automatic fallback to Rounded Square on QML load error)
                        Loader {
                            id: extensionCoverLoader
                            anchors.fill: parent
                            active: overlay.extensionCover || opacity > 0.01
                            opacity: (overlay.extensionCover && status === Loader.Ready) ? 1.0 : 0.0
                            visible: opacity > 0.01
                            enabled: overlay.extensionCover
                            transformOrigin: Item.Center
                            scale: Motion.reduceMotion ? 1.0 : (0.93 + 0.07 * extensionCoverLoader.opacity)
                            source: active ? String(overlay.activeCoverEntry.qmlSource ?? "") : ""

                            Behavior on opacity {
                                NumberAnimation {
                                    duration: Motion.reduceMotion ? 0 : Motion.durationMedium
                                    easing.type: Easing.BezierSpline
                                    easing.bezierCurve: Motion.easeStandard
                                }
                            }

                            Binding { target: extensionCoverLoader.item; property: "source"; value: PlaybackController.artwork; when: extensionCoverLoader.item !== null && ("source" in extensionCoverLoader.item) }
                            Binding { target: extensionCoverLoader.item; property: "accentColor"; value: overlay.stageAccent; when: extensionCoverLoader.item !== null && ("accentColor" in extensionCoverLoader.item) }
                            Binding { target: extensionCoverLoader.item; property: "playing"; value: PlaybackController.playing; when: extensionCoverLoader.item !== null && ("playing" in extensionCoverLoader.item) }
                            Binding { target: extensionCoverLoader.item; property: "active"; value: overlay.visible && !overlay.immersiveStage && overlay.extensionCover; when: extensionCoverLoader.item !== null && ("active" in extensionCoverLoader.item) }
                            Binding { target: extensionCoverLoader.item; property: "playbackRate"; value: PlaybackController.speed; when: extensionCoverLoader.item !== null && ("playbackRate" in extensionCoverLoader.item) }
                            Binding { target: extensionCoverLoader.item; property: "bands"; value: PlaybackController.spectrum; when: extensionCoverLoader.item !== null && ("bands" in extensionCoverLoader.item) }
                            Binding { target: extensionCoverLoader.item; property: "rmsLevel"; value: (PlaybackController.meterLeftRms + PlaybackController.meterRightRms) * 0.5; when: extensionCoverLoader.item !== null && ("rmsLevel" in extensionCoverLoader.item) }
                            Binding { target: extensionCoverLoader.item; property: "peakLevel"; value: Math.max(PlaybackController.meterLeftPeak, PlaybackController.meterRightPeak); when: extensionCoverLoader.item !== null && ("peakLevel" in extensionCoverLoader.item) }
                            Binding { target: extensionCoverLoader.item; property: "beatPulse"; value: stage.squareBeatPulse; when: extensionCoverLoader.item !== null && ("beatPulse" in extensionCoverLoader.item) }
                            Binding { target: extensionCoverLoader.item; property: "beatIntensity"; value: AppSettings.orbBeatIntensity; when: extensionCoverLoader.item !== null && ("beatIntensity" in extensionCoverLoader.item) }
                            Binding { target: extensionCoverLoader.item; property: "colorSaturation"; value: AppSettings.visualSaturation; when: extensionCoverLoader.item !== null && ("colorSaturation" in extensionCoverLoader.item) }
                            Binding { target: extensionCoverLoader.item; property: "coverRotationSpeed"; value: AppSettings.orbCoverRotationSpeed; when: extensionCoverLoader.item !== null && ("coverRotationSpeed" in extensionCoverLoader.item) }
                            Binding { target: extensionCoverLoader.item; property: "coverRotationDirection"; value: AppSettings.orbCoverRotationDirection; when: extensionCoverLoader.item !== null && ("coverRotationDirection" in extensionCoverLoader.item) }
                            Binding { target: extensionCoverLoader.item; property: "title"; value: PlaybackController.title; when: extensionCoverLoader.item !== null && ("title" in extensionCoverLoader.item) }
                            Binding { target: extensionCoverLoader.item; property: "artist"; value: PlaybackController.artist; when: extensionCoverLoader.item !== null && ("artist" in extensionCoverLoader.item) }
                        }

                        // Subtle hover-only quick switcher pill cycling dynamically through registered themes
                        Rectangle {
                            id: coverStyleSwitch
                            readonly property var nextEntry: overlay.nextCoverStyleEntry()
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            anchors.rightMargin: Theme.spacing.s8
                            anchors.bottomMargin: Theme.spacing.s8
                            z: 3
                            width: styleSwitchLbl.implicitWidth + 2 * Theme.spacing.s12
                            height: 26
                            radius: height / 2
                            color: styleSwitchArea.containsMouse
                                ? Qt.rgba(0, 0, 0, 0.72)
                                : Qt.rgba(0, 0, 0, 0.52)
                            border.width: 1
                            border.color: Qt.rgba(1, 1, 1, 0.22)
                            opacity: coverWrap.coverHovered ? 1.0 : 0.0
                            visible: opacity > 0.01 && overlay.coverStyleList.length > 1

                            Behavior on opacity {
                                NumberAnimation {
                                    duration: Motion.reduceMotion ? 0 : Motion.durationMicro
                                    easing.type: Easing.BezierSpline
                                    easing.bezierCurve: Motion.easeStandard
                                }
                            }

                            Label {
                                id: styleSwitchLbl
                                anchors.centerIn: parent
                                text: overlay.coverStyleTitle(coverStyleSwitch.nextEntry)
                                textStyle: Theme.typography.micro
                                color: Theme.darkPalette.labelPrimary
                            }

                            MouseArea {
                                id: styleSwitchArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: AppSettings.coverStyle = String(coverStyleSwitch.nextEntry.id)
                            }
                        }
                    }

                    // Track title, artist, format and love button
                    Column {
                        width: parent.width
                        spacing: Theme.spacing.s4
                        opacity: overlay.trackMetaOpacity
                        transform: Translate { y: overlay.trackMetaSlideY }

                        Item {
                            width: parent.width
                            height: Math.max(titleLabel.implicitHeight, titleActionRow.implicitHeight)

                            Label {
                                id: titleLabel
                                anchors.left: parent.left
                                anchors.right: copiedBadge.visible ? copiedBadge.left : titleActionRow.left
                                anchors.rightMargin: Theme.spacing.s8
                                anchors.verticalCenter: parent.verticalCenter
                                text: PlaybackController.hasTrack ? PlaybackController.title : qsTr("Not playing")
                                family: PlaybackController.hasTrack ? PlaybackController.titleFont : ""
                                textStyle: Theme.typography.title1
                                color: Theme.darkPalette.labelPrimary
                                opacity: titleCopyArea.containsMouse && PlaybackController.hasTrack ? 0.85 : 1.0

                                MouseArea {
                                    id: titleCopyArea
                                    anchors.fill: parent
                                    enabled: PlaybackController.hasTrack
                                    hoverEnabled: true
                                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                    onClicked: {
                                        const txt = PlaybackController.artist !== ""
                                            ? (PlaybackController.title + " — " + PlaybackController.artist)
                                            : PlaybackController.title;
                                        AppSettings.copyToClipboard(txt);
                                        overlay.titleCopied = true;
                                        titleCopiedTimer.restart();
                                    }
                                }
                            }
                            Rectangle {
                                id: copiedBadge
                                opacity: overlay.titleCopied ? 1.0 : 0.0
                                visible: opacity > 0.01
                                anchors.right: titleActionRow.left
                                anchors.rightMargin: Theme.spacing.s8
                                anchors.verticalCenter: parent.verticalCenter
                                width: copiedBadgeLbl.implicitWidth + Theme.spacing.s12
                                height: 22
                                radius: height / 2
                                color: Theme.darkPalette.success
                                scale: Motion.reduceMotion ? 1.0 : (0.88 + 0.12 * copiedBadge.opacity)

                                Behavior on opacity {
                                    NumberAnimation {
                                        duration: Motion.reduceMotion ? 0 : Motion.durationShort
                                        easing.type: Easing.BezierSpline
                                        easing.bezierCurve: Motion.easeStandard
                                    }
                                }

                                Label {
                                    id: copiedBadgeLbl
                                    anchors.centerIn: parent
                                    text: qsTr("Copied")
                                    textStyle: Theme.typography.micro
                                    color: Theme.darkPalette.bgWindow
                                }
                            }
                            Row {
                                id: titleActionRow
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s4

                                IconButton {
                                    readonly property string canonicalPath: PluginManager.activeOnlineTrackKey !== ""
                                        ? PluginManager.activeOnlineTrackKey
                                        : PlaybackController.currentPath
                                    readonly property bool canAddToPlaylist: PlaybackController.hasTrack
                                        && (PluginManager.activeOnlineTrackKey !== ""
                                            || (!PlaybackController.currentPath.startsWith("http://")
                                                && !PlaybackController.currentPath.startsWith("https://")))
                                    readonly property bool inAnyPlaylist: canAddToPlaylist
                                        && UserLibrary.revision >= 0
                                        && UserLibrary.trackPlaylistCount(canonicalPath) > 0
                                    anchors.verticalCenter: parent.verticalCenter
                                    enabled: canAddToPlaylist
                                    iconSize: 18
                                    iconName: "playlist"
                                    iconColor: inAnyPlaylist ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                                    hoverColor: Theme.darkPalette.fillHover
                                    accessibleName: qsTr("Add to Playlist")
                                    onClicked: overlay.addToPlaylistRequested()
                                }

                                LoveButton {
                                    id: nowPlayingLove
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
                                    anchors.verticalCenter: parent.verticalCenter
                                    enabled: PlaybackController.hasTrack && (useCloudLike || !isEphemeralPath)
                                    iconSize: 20
                                    iconColor: Theme.darkPalette.labelSecondary
                                    hoverColor: Theme.darkPalette.fillHover
                                    loved: useCloudLike
                                        ? (PluginManager.cloudLikesVersion >= 0 && PluginManager.isCloudTrackLiked(cloudPluginId, cloudTrackId))
                                        : (PlaybackController.hasTrack && !isEphemeralPath && UserLibrary.revision >= 0 && UserLibrary.isLoved(PlaybackController.currentPath))
                                    onToggled: {
                                        if (useCloudLike) {
                                            PluginManager.toggleCloudTrackLike(PluginManager.activeOnlineTrack);
                                        } else if (!isEphemeralPath) {
                                            UserLibrary.toggleLove(PlaybackController.currentPath);
                                        }
                                    }
                                }
                            }
                        }
                        Label {
                            id: artistLabel
                            width: parent.width
                            text: PlaybackController.hasTrack ? PlaybackController.artist : qsTr("Pick a song to start")
                            family: PlaybackController.hasTrack ? PlaybackController.artistFont : ""
                            textStyle: Theme.typography.body
                            color: artistJumpArea.containsMouse && PlaybackController.hasTrack
                                ? Theme.darkPalette.labelPrimary : Theme.darkPalette.labelSecondary
                            font.underline: artistJumpArea.containsMouse && PlaybackController.hasTrack

                            MouseArea {
                                id: artistJumpArea
                                anchors.fill: parent
                                enabled: PlaybackController.hasTrack && PlaybackController.artist !== ""
                                hoverEnabled: true
                                cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                onClicked: overlay.artistClicked()
                            }
                        }
                        Row {
                            visible: PlaybackController.formatText !== "" || PlaybackController.bitPerfect
                                || overlay.liveBpm > 0.5 || PlaybackController.kiaiActive
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Rectangle {
                                id: qualityStripPill
                                visible: PlaybackController.formatText !== "" || PlaybackController.bitPerfect || PlaybackController.kiaiActive
                                anchors.verticalCenter: parent.verticalCenter
                                width: Math.min(
                                    Math.max(0, parent.width - (stageBpmPill.visible ? (stageBpmPill.width + Theme.spacing.s8) : 0)),
                                    qualityStripRow.implicitWidth + Theme.spacing.s8)
                                height: qualityStripRow.implicitHeight + Theme.spacing.s4
                                radius: Theme.radius.r8
                                clip: true
                                color: qualityStripArea.containsMouse ? Qt.rgba(1, 1, 1, 0.14) : "transparent"

                                Row {
                                    id: qualityStripRow
                                    anchors.verticalCenter: parent.verticalCenter
                                    anchors.left: parent.left
                                    anchors.leftMargin: qualityStripArea.containsMouse ? Theme.spacing.s4 : 0
                                    spacing: Theme.spacing.s8

                                    Label {
                                        visible: PlaybackController.formatText !== ""
                                        text: PlaybackController.formatText
                                        textStyle: Theme.typography.caption
                                        color: qualityStripArea.containsMouse ? Theme.darkPalette.labelPrimary : Theme.darkPalette.labelTertiary
                                    }
                                    Label {
                                        visible: PlaybackController.bitPerfect
                                        text: "· " + qsTr("Bit-perfect")
                                        textStyle: Theme.typography.captionStrong
                                        color: Theme.darkPalette.success
                                    }
                                    Label {
                                        visible: PlaybackController.kiaiActive
                                        text: "· KIAI"
                                        textStyle: Theme.typography.captionStrong
                                        color: overlay.stageAccent
                                    }
                                    Label {
                                        visible: PlaybackController.playing && PlaybackController.meterPeakDb > -59.5 && leftPane.width >= 380
                                        text: "· " + PlaybackController.meterPeakDb.toFixed(1) + " dBFS · Φ "
                                            + (PlaybackController.meterCorrelation >= 0 ? "+" : "")
                                            + PlaybackController.meterCorrelation.toFixed(2)
                                            + (PlaybackController.meterCrestDb > 0.5 ? (" · DR " + Math.round(PlaybackController.meterCrestDb)) : "")
                                        textStyle: Theme.typography.caption
                                        tabularNumbers: true
                                        color: PlaybackController.meterPeakDb > -0.5 ? Theme.darkPalette.danger : Theme.darkPalette.labelTertiary
                                    }
                                }

                                MouseArea {
                                    id: qualityStripArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: overlay.signalPathToggled()
                                }
                            }

                            // Clickable live BPM pill (opens Beat Sync / ÷2 / ×2 popover)
                            Rectangle {
                                id: stageBpmPill
                                visible: overlay.liveBpm > 0.5
                                anchors.verticalCenter: parent.verticalCenter
                                width: stageBpmLbl.implicitWidth + Theme.spacing.s12
                                height: 20
                                radius: height / 2
                                color: stageBpmArea.containsMouse
                                    ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.28)
                                    : (PlaybackController.hasManualBeatOverride
                                        ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.20)
                                        : Qt.rgba(1, 1, 1, 0.10))
                                border.width: 1
                                border.color: PlaybackController.hasManualBeatOverride || stageBpmArea.containsMouse
                                    ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.52)
                                    : Qt.rgba(1, 1, 1, 0.14)

                                Label {
                                    id: stageBpmLbl
                                    anchors.centerIn: parent
                                    text: Math.round(overlay.liveBpm) + " BPM"
                                        + (PlaybackController.hasManualBeatOverride ? "*" : "")
                                    textStyle: Theme.typography.micro
                                    tabularNumbers: true
                                    color: PlaybackController.hasManualBeatOverride || stageBpmArea.containsMouse
                                        ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                                }

                                MouseArea {
                                    id: stageBpmArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: overlay.visualMenuOpen = !overlay.visualMenuOpen
                                }
                            }
                        }
                    }

                    // Live quad-mode audio visualizer (Spectrum / Mirrored / Oscilloscope / Studio VU)
                    SpectrumVisualizer {
                        id: splitSpectrumViz
                        readonly property bool liveData: overlay.visible && !overlay.immersiveStage
                            && PlaybackController.spectrumEnabled && !Motion.reduceMotion
                        visible: PlaybackController.spectrumEnabled && !Motion.reduceMotion
                        width: parent.width
                        height: 30
                        bands: liveData ? PlaybackController.spectrum : []
                        oscilloscope: liveData ? PlaybackController.oscilloscope : []
                        leftPeak: liveData ? PlaybackController.meterLeftPeak : 0.0
                        rightPeak: liveData ? PlaybackController.meterRightPeak : 0.0
                        leftRms: liveData ? PlaybackController.meterLeftRms : 0.0
                        rightRms: liveData ? PlaybackController.meterRightRms : 0.0
                        peakDb: liveData ? PlaybackController.meterPeakDb : -60.0
                        correlation: liveData ? PlaybackController.meterCorrelation : 0.0
                        accentColor: overlay.stageAccent
                        active: liveData
                        kiaiBoost: liveData && PlaybackController.kiaiActive
                    }

                    // Seek bar + times (96-bar waveform scrubber when extracted, Slider fallback otherwise)
                    Column {
                        width: parent.width
                        spacing: Theme.spacing.s4

                        Item {
                            id: seekContainer
                            readonly property bool hasWaveform: PlaybackController.duration > 0 && PlaybackController.trackWaveform.length > 0
                            width: parent.width
                            height: hasWaveform ? 30 : 16

                            Row {
                                id: waveRow
                                visible: seekContainer.hasWaveform
                                anchors.fill: parent
                                spacing: 2

                                Repeater {
                                    model: seekContainer.hasWaveform ? PlaybackController.trackWaveform : []

                                    delegate: Item {
                                        id: wBar
                                        required property int index
                                        required property var modelData
                                        readonly property real progress: seekSlider.shownValue
                                        readonly property real frac: (wBar.index + 0.5) / Math.max(1, PlaybackController.trackWaveform.length)
                                        readonly property bool played: frac <= progress
                                        readonly property real amp: Math.max(0.08, Math.min(1.0, Number(wBar.modelData)))

                                        width: Math.max(1, (waveRow.width - (PlaybackController.trackWaveform.length - 1) * waveRow.spacing) / Math.max(1, PlaybackController.trackWaveform.length))
                                        height: waveRow.height

                                        Rectangle {
                                            anchors.centerIn: parent
                                            width: parent.width
                                            height: Math.max(3, Math.round(wBar.height * (0.14 + 0.84 * wBar.amp)))
                                            radius: Math.min(width / 2, 2)
                                            color: wBar.played ? overlay.stageAccent : Qt.rgba(1, 1, 1, 0.24)
                                            opacity: wBar.played ? 0.94 : 0.72
                                        }
                                    }
                                }
                            }

                            Slider {
                                id: seekSlider
                                anchors.fill: parent
                                restThickness: seekContainer.hasWaveform ? 2 : 4
                                hoverThickness: seekContainer.hasWaveform ? 3 : 6
                                trackColor: seekContainer.hasWaveform ? "transparent" : Theme.darkPalette.fillTrack
                                fillColor: seekContainer.hasWaveform ? "transparent" : overlay.stageAccent
                                knobColor: Theme.darkPalette.labelPrimary
                                enabled: PlaybackController.hasTrack && PlaybackController.duration > 0
                                value: PlaybackController.duration > 0 ? PlaybackController.position / PlaybackController.duration : 0
                                accessibleName: qsTr("Playback position")
                                onCommitted: v => PlaybackController.seek(v * PlaybackController.duration)
                            }

                            // Sleek cover-harmonized Kiai Time climax highlights overlaid on the waveform timeline
                            Repeater {
                                model: PlaybackController.duration > 0 ? PlaybackController.kiaiIntervals : []

                                delegate: Rectangle {
                                    id: kiaiBand
                                    required property var modelData
                                    readonly property real sFrac: Math.max(0, Math.min(1, Number(modelData.start) / Math.max(0.01, PlaybackController.duration)))
                                    readonly property real eFrac: Math.max(sFrac, Math.min(1, Number(modelData.end) / Math.max(0.01, PlaybackController.duration)))
                                    anchors.bottom: parent.bottom
                                    height: 3
                                    radius: 1.5
                                    x: sFrac * seekContainer.width
                                    width: Math.max(3, (eFrac - sFrac) * seekContainer.width)
                                    color: overlay.stageAccent
                                    opacity: PlaybackController.kiaiSource === "custom" ? 0.92 : 0.72
                                }
                            }

                            // Live in-progress custom Kiai range preview while marking start -> end
                            Rectangle {
                                visible: PlaybackController.duration > 0 && PlaybackController.kiaiMarkStart >= 0
                                readonly property real sSec: Math.min(PlaybackController.kiaiMarkStart, PlaybackController.position)
                                readonly property real eSec: Math.max(PlaybackController.kiaiMarkStart, PlaybackController.position)
                                readonly property real sFrac: Math.max(0, Math.min(1, sSec / Math.max(0.01, PlaybackController.duration)))
                                readonly property real eFrac: Math.max(sFrac, Math.min(1, eSec / Math.max(0.01, PlaybackController.duration)))
                                anchors.bottom: parent.bottom
                                height: 4
                                radius: 2
                                x: sFrac * seekContainer.width
                                width: Math.max(4, (eFrac - sFrac) * seekContainer.width)
                                color: "#FFFFFF"
                                opacity: 0.88
                            }

                            // A-B loop range indicator overlaid gently on the seek bar
                            Rectangle {
                                visible: PlaybackController.duration > 0 && PlaybackController.loopA >= 0
                                anchors.verticalCenter: parent.verticalCenter
                                height: 6
                                radius: 3
                                x: PlaybackController.duration > 0
                                    ? Math.max(0, Math.min(parent.width, (PlaybackController.loopA / PlaybackController.duration) * parent.width))
                                    : 0
                                width: {
                                    if (PlaybackController.duration <= 0)
                                        return 0;
                                    if (PlaybackController.loopB > PlaybackController.loopA)
                                        return Math.max(4, ((PlaybackController.loopB - PlaybackController.loopA) / PlaybackController.duration) * parent.width);
                                    return 4;
                                }
                                color: Theme.darkPalette.labelPrimary
                                opacity: 0.72
                            }

                            // Track timeline bookmark pins overlaid on the scrubber
                            Repeater {
                                model: PlaybackController.duration > 0 ? overlay.currentBookmarks : []

                                delegate: Rectangle {
                                    id: bmPin
                                    required property var modelData
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 3
                                    height: 14
                                    radius: 1.5
                                    x: Math.max(0, Math.min(seekContainer.width - width,
                                        (Number(bmPin.modelData.position) / Math.max(0.01, PlaybackController.duration)) * seekContainer.width - 1.5))
                                    color: Theme.darkPalette.warning
                                    opacity: 0.92
                                }
                            }
                        }

                        Item {
                            width: parent.width
                            height: elapsedLabel.implicitHeight

                            Label {
                                id: elapsedLabel
                                anchors.left: parent.left
                                text: overlay.formatTime(seekSlider.shownValue * PlaybackController.duration)
                                textStyle: Theme.typography.caption
                                tabularNumbers: true
                                color: Theme.darkPalette.labelSecondary
                            }
                            Label {
                                id: rightTimeLabel
                                anchors.right: parent.right
                                text: AppSettings.showRemainingTime
                                    ? ("−" + overlay.formatTime((1 - seekSlider.shownValue) * PlaybackController.duration))
                                    : overlay.formatTime(PlaybackController.duration)
                                textStyle: Theme.typography.caption
                                tabularNumbers: true
                                color: rightTimeArea.containsMouse
                                    ? Theme.darkPalette.labelPrimary : Theme.darkPalette.labelSecondary

                                MouseArea {
                                    id: rightTimeArea
                                    anchors.fill: parent
                                    anchors.margins: -Theme.spacing.s4
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: AppSettings.showRemainingTime = !AppSettings.showRemainingTime
                                }
                            }
                        }

                        // Opus-exclusive Track Timeline Bookmarks strip (drop marker + one-click seek pills)
                        Flow {
                            visible: PlaybackController.hasTrack && PlaybackController.duration > 0
                            width: parent.width
                            spacing: Theme.spacing.s4

                            // Instant jump to next osu! Kiai climax or loudest chorus drop (Ctrl+J)
                            Rectangle {
                                id: dropJumpPill
                                width: dropJumpRow.implicitWidth + Theme.spacing.s12
                                height: 22
                                radius: height / 2
                                color: dropJumpArea.containsMouse ? Qt.rgba(1, 1, 1, 0.24)
                                    : (PlaybackController.hasKiai
                                        ? Qt.rgba(Theme.darkPalette.warning.r, Theme.darkPalette.warning.g, Theme.darkPalette.warning.b, 0.22)
                                        : Qt.rgba(1, 1, 1, 0.10))

                                Row {
                                    id: dropJumpRow
                                    anchors.centerIn: parent
                                    spacing: Theme.spacing.s2

                                    Icon {
                                        anchors.verticalCenter: parent.verticalCenter
                                        name: "bolt"
                                        size: 11
                                        color: PlaybackController.hasKiai ? Theme.darkPalette.warning : Theme.darkPalette.labelSecondary
                                    }
                                    Label {
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: PlaybackController.hasKiai ? qsTr("Kiai") : qsTr("Drop")
                                        textStyle: Theme.typography.micro
                                        color: PlaybackController.hasKiai ? Theme.darkPalette.warning : Theme.darkPalette.labelSecondary
                                    }
                                }
                                MouseArea {
                                    id: dropJumpArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: PlaybackController.jumpToChorusPreview()
                                }
                            }

                            Rectangle {
                                id: markKiaiPill
                                readonly property bool marking: PlaybackController.kiaiMarkStart >= 0
                                width: markKiaiRow.implicitWidth + Theme.spacing.s12
                                height: 22
                                radius: height / 2
                                color: marking
                                    ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.34)
                                    : (markKiaiArea.containsMouse ? Qt.rgba(1, 1, 1, 0.22) : Qt.rgba(1, 1, 1, 0.10))
                                border.width: marking ? 1 : 0
                                border.color: Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.72)

                                Row {
                                    id: markKiaiRow
                                    anchors.centerIn: parent
                                    spacing: Theme.spacing.s4

                                    Label {
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: markKiaiPill.marking
                                            ? qsTr("End Kiai %1").arg(overlay.formatTime(PlaybackController.kiaiMarkStart))
                                            : qsTr("+ Kiai")
                                        textStyle: Theme.typography.micro
                                        tabularNumbers: true
                                        color: markKiaiPill.marking ? Theme.darkPalette.labelPrimary : Theme.darkPalette.labelSecondary
                                    }

                                    Label {
                                        visible: markKiaiPill.marking
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: "×"
                                        textStyle: Theme.typography.micro
                                        color: Theme.darkPalette.labelSecondary

                                        MouseArea {
                                            anchors.fill: parent
                                            anchors.margins: -Theme.spacing.s4
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: mouse => {
                                                mouse.accepted = true;
                                                PlaybackController.cancelMarkKiai();
                                            }
                                        }
                                    }
                                }
                                MouseArea {
                                    id: markKiaiArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: PlaybackController.toggleMarkKiai()
                                }
                            }

                            // Inline custom Kiai pills (click to jump, click × to delete right where you marked it)
                            Repeater {
                                model: PlaybackController.kiaiSource === "custom"
                                    ? (PlaybackController.kiaiIntervals.length > 4
                                        ? PlaybackController.kiaiIntervals.slice(0, 4)
                                        : PlaybackController.kiaiIntervals)
                                    : []

                                delegate: Rectangle {
                                    id: inlineKiaiPill
                                    required property var modelData
                                    width: inlineKiaiRow.implicitWidth + Theme.spacing.s12
                                    height: 22
                                    radius: height / 2
                                    color: inlineKiaiJumpArea.containsMouse
                                        ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.30)
                                        : Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.16)
                                    border.width: 1
                                    border.color: Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.50)

                                    MouseArea {
                                        id: inlineKiaiJumpArea
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: PlaybackController.seek(Number(inlineKiaiPill.modelData.start))
                                    }

                                    Row {
                                        id: inlineKiaiRow
                                        anchors.centerIn: parent
                                        spacing: Theme.spacing.s4

                                        Label {
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: overlay.formatTime(Number(inlineKiaiPill.modelData.start)) + "–" + overlay.formatTime(Number(inlineKiaiPill.modelData.end))
                                            textStyle: Theme.typography.micro
                                            tabularNumbers: true
                                            color: Theme.darkPalette.labelPrimary
                                        }

                                        Label {
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: "×"
                                            textStyle: Theme.typography.micro
                                            color: Theme.darkPalette.labelSecondary

                                            MouseArea {
                                                anchors.fill: parent
                                                anchors.margins: -Theme.spacing.s4
                                                cursorShape: Qt.PointingHandCursor
                                                onClicked: mouse => {
                                                    mouse.accepted = true;
                                                    PlaybackController.removeCustomKiaiInterval(Number(inlineKiaiPill.modelData.start));
                                                }
                                            }
                                        }
                                    }
                                }
                            }

                            Rectangle {
                                id: addBmPill
                                width: addBmLbl.implicitWidth + Theme.spacing.s12
                                height: 22
                                radius: height / 2
                                color: addBmArea.containsMouse ? Qt.rgba(1, 1, 1, 0.22) : Qt.rgba(1, 1, 1, 0.10)

                                Label {
                                    id: addBmLbl
                                    anchors.centerIn: parent
                                    text: qsTr("+ Mark")
                                    textStyle: Theme.typography.micro
                                    color: Theme.darkPalette.labelSecondary
                                }
                                MouseArea {
                                    id: addBmArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: UserLibrary.addTrackBookmark(
                                        PlaybackController.currentPath, PlaybackController.position, "")
                                }
                            }

                            Repeater {
                                model: overlay.currentBookmarks.length > 6
                                    ? overlay.currentBookmarks.slice(0, 6)
                                    : overlay.currentBookmarks

                                delegate: Rectangle {
                                    id: bmPill
                                    required property var modelData
                                    width: bmRow.implicitWidth + Theme.spacing.s12
                                    height: 22
                                    radius: height / 2
                                    color: bmJumpArea.containsMouse ? Qt.rgba(1, 1, 1, 0.24) : Qt.rgba(1, 1, 1, 0.12)
                                    border.width: 1
                                    border.color: Qt.rgba(Theme.darkPalette.warning.r,
                                                          Theme.darkPalette.warning.g,
                                                          Theme.darkPalette.warning.b, 0.45)

                                    MouseArea {
                                        id: bmJumpArea
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: PlaybackController.seek(Number(bmPill.modelData.position))
                                    }

                                    Row {
                                        id: bmRow
                                        anchors.centerIn: parent
                                        spacing: Theme.spacing.s4

                                        Label {
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: {
                                                const t = overlay.formatTime(Number(bmPill.modelData.position));
                                                const lbl = String(bmPill.modelData.label || "");
                                                return lbl !== "" ? (t + " " + lbl) : t;
                                            }
                                            textStyle: Theme.typography.micro
                                            tabularNumbers: true
                                            color: Theme.darkPalette.labelPrimary
                                        }

                                        Label {
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: "×"
                                            textStyle: Theme.typography.micro
                                            color: Theme.darkPalette.labelSecondary

                                            MouseArea {
                                                anchors.fill: parent
                                                anchors.margins: -Theme.spacing.s4
                                                cursorShape: Qt.PointingHandCursor
                                                onClicked: mouse => {
                                                    mouse.accepted = true;
                                                    UserLibrary.removeTrackBookmark(
                                                        PlaybackController.currentPath,
                                                        Number(bmPill.modelData.position));
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // Transport buttons
                    Row {
                        anchors.horizontalCenter: parent.horizontalCenter
                        spacing: Theme.spacing.s16

                        IconButton {
                            anchors.verticalCenter: parent.verticalCenter
                            iconName: "shuffle"
                            iconColor: Theme.darkPalette.labelSecondary
                            hoverColor: Theme.darkPalette.fillHover
                            highlighted: PlaybackController.shuffle
                            accessibleName: PlaybackController.shuffle ? qsTr("Shuffle is on") : qsTr("Shuffle is off")
                            onClicked: PlaybackController.shuffle = !PlaybackController.shuffle
                        }
                        IconButton {
                            anchors.verticalCenter: parent.verticalCenter
                            width: 42
                            height: 42
                            iconSize: 24
                            iconName: "previous"
                            iconColor: Theme.darkPalette.labelPrimary
                            hoverColor: Theme.darkPalette.fillHover
                            enabled: PlaybackController.hasTrack
                            accessibleName: qsTr("Previous")
                            onClicked: PlaybackController.previous()
                        }
                        Rectangle {
                            anchors.verticalCenter: parent.verticalCenter
                            width: 56
                            height: 56
                            radius: width / 2
                            color: Theme.darkPalette.surfaceSunken
                            scale: playRingScale.value

                            Spring {
                                id: playRingScale
                                spec: Motion.snappy
                                target: mainPlayBtn.pressed ? 0.92 : 1.0
                            }

                            IconButton {
                                id: mainPlayBtn
                                anchors.centerIn: parent
                                width: 56
                                height: 56
                                iconSize: 30
                                iconName: PlaybackController.playing ? "pause" : "play"
                                iconColor: Theme.darkPalette.labelPrimary
                                hoverColor: Theme.darkPalette.fillHover
                                enabled: PlaybackController.hasTrack
                                accessibleName: PlaybackController.playing ? qsTr("Pause") : qsTr("Play")
                                onClicked: PlaybackController.togglePlay()
                            }
                        }
                        IconButton {
                            anchors.verticalCenter: parent.verticalCenter
                            width: 42
                            height: 42
                            iconSize: 24
                            iconName: "next"
                            iconColor: Theme.darkPalette.labelPrimary
                            hoverColor: Theme.darkPalette.fillHover
                            enabled: PlaybackController.hasTrack
                            accessibleName: qsTr("Next")
                            onClicked: PlaybackController.next()
                        }
                        IconButton {
                            anchors.verticalCenter: parent.verticalCenter
                            iconName: "repeat"
                            iconColor: Theme.darkPalette.labelSecondary
                            hoverColor: Theme.darkPalette.fillHover
                            highlighted: PlaybackController.repeatMode !== 0
                            accessibleName: PlaybackController.repeatMode === 1 ? qsTr("Repeat all")
                                : PlaybackController.repeatMode === 2 ? qsTr("Repeat one") : qsTr("Repeat is off")
                            onClicked: PlaybackController.repeatMode = (PlaybackController.repeatMode + 1) % 3

                            Label {
                                anchors.right: parent.right
                                anchors.rightMargin: Theme.spacing.s4
                                anchors.top: parent.top
                                anchors.topMargin: Theme.spacing.s4
                                visible: PlaybackController.repeatMode === 2
                                text: "1"
                                textStyle: Theme.typography.micro
                                color: Theme.darkPalette.accent
                            }
                        }
                    }

                    // Speed & volume row
                    Item {
                        width: parent.width
                        height: 36

                        Row {
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: Theme.spacing.s4

                            IconButton {
                                anchors.verticalCenter: parent.verticalCenter
                                iconName: "speed"
                                iconColor: Theme.darkPalette.labelSecondary
                                hoverColor: Theme.darkPalette.fillHover
                                highlighted: overlay.speedOpen || PlaybackController.speed !== 1
                                accessibleName: qsTr("Playback speed: %1").arg(overlay.speedLabel(PlaybackController.speed))
                                onClicked: overlay.speedToggled()
                            }
                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: overlay.speedLabel(PlaybackController.speed)
                                textStyle: Theme.typography.captionStrong
                                tabularNumbers: true
                                color: PlaybackController.speed !== 1 ? Theme.darkPalette.accent : Theme.darkPalette.labelSecondary

                                MouseArea {
                                    anchors.fill: parent
                                    anchors.margins: -Theme.spacing.s4
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: overlay.speedToggled()
                                }
                            }
                        }

                        Row {
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: Theme.spacing.s8

                            IconButton {
                                anchors.verticalCenter: parent.verticalCenter
                                iconName: "volume"
                                iconColor: PlaybackController.volume > 0 ? Theme.darkPalette.labelSecondary : Theme.darkPalette.labelTertiary
                                hoverColor: Theme.darkPalette.fillHover
                                accessibleName: PlaybackController.volume > 0 ? qsTr("Mute") : qsTr("Unmute")
                                onClicked: {
                                    if (PlaybackController.volume > 0) {
                                        overlay.lastVolume = PlaybackController.volume;
                                        PlaybackController.volume = 0;
                                    } else {
                                        PlaybackController.volume = overlay.lastVolume;
                                    }
                                }
                            }
                            Slider {
                                anchors.verticalCenter: parent.verticalCenter
                                width: 120
                                trackColor: Theme.darkPalette.fillTrack
                                fillColor: Theme.darkPalette.labelPrimary
                                knobColor: Theme.darkPalette.labelPrimary
                                value: PlaybackController.volume
                                accessibleName: qsTr("Volume")
                                onMoved: v => PlaybackController.volume = v

                                WheelHandler {
                                    acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                                    onWheel: event => {
                                        const delta = event.angleDelta.y > 0 ? 0.05 : -0.05;
                                        PlaybackController.volume = Math.max(0.0, Math.min(1.0, PlaybackController.volume + delta));
                                        event.accepted = true;
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // Right (or full-width in narrow lyrics mode) lyrics viewport
            LyricsView {
                id: lyricsView
                readonly property bool shown: overlay.showSplitLyrics || overlay.showOnlyLyrics
                opacity: (shown && overlay.hasLyrics) ? 1.0 : 0.0
                visible: opacity > 0.01
                enabled: shown && overlay.hasLyrics
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.bottomMargin: Theme.spacing.s24
                x: overlay.wide ? Math.round(parent.width * 0.44) : 0
                width: overlay.wide ? (parent.width - Math.round(parent.width * 0.44)) : parent.width
                transform: Translate {
                    x: (overlay.wide && !Motion.reduceMotion)
                        ? Math.round((1.0 - lyricsSplit.value) * Theme.spacing.s32)
                        : 0
                }
                model: LyricsModel
                activeIndex: LyricsModel.lineIndexAt(stage.smoothPosition)
                position: stage.smoothPosition + LyricsModel.offsetMs / 1000.0
                synced: LyricsModel.synced
                active: overlay.visible && shown
                styleMode: AppSettings.lyricsStyle
                fontScale: AppSettings.lyricsFontScale
                showTranslation: AppSettings.showLyricsTranslation
                showRomaji: AppSettings.showRomajiLyrics
                romajiAligned: AppSettings.romajiAligned
                onSeekRequested: seconds => PlaybackController.seek(Math.max(0, seconds - LyricsModel.offsetMs / 1000.0))
                onAlignLineRequested: row => LyricsModel.alignLineToPosition(row, stage.smoothPosition)

                Behavior on opacity {
                    NumberAnimation {
                        duration: Motion.reduceMotion ? 0 : ((lyricsView.shown && overlay.hasLyrics) ? Motion.durationMedium : Motion.durationShort)
                        easing.type: Easing.BezierSpline
                        easing.bezierCurve: (lyricsView.shown && overlay.hasLyrics) ? Motion.easeStandard : Motion.easeExit
                    }
                }
            }
        }

        // Drag-and-drop lyrics (.lrc/.ttml/.yrc/.txt) or local MV video (.mp4/.mkv/...) binding
        // anywhere on Now Playing (100% read-only; never writes to user music folders)
        DropArea {
            id: lrcDrop
            anchors.fill: parent
            enabled: overlay.open && PlaybackController.hasTrack

            onEntered: drag => {
                if (drag.hasUrls && drag.urls.length > 0) {
                    const lower = drag.urls[0].toString().toLowerCase();
                    drag.accepted = lower.endsWith(".lrc") || lower.endsWith(".ttml")
                        || lower.endsWith(".yrc") || lower.endsWith(".txt")
                        || lower.endsWith(".mp4") || lower.endsWith(".mkv")
                        || lower.endsWith(".avi") || lower.endsWith(".webm")
                        || lower.endsWith(".mov") || lower.endsWith(".m4v");
                } else {
                    drag.accepted = false;
                }
            }
            onDropped: drop => {
                if (drop.hasUrls && drop.urls.length > 0) {
                    const url = drop.urls[0];
                    if (!LyricsModel.bindLyricFile(url))
                        PlaybackController.bindCustomVideo(url);
                }
            }
        }

        Rectangle {
            id: lrcDropBanner
            anchors.fill: parent
            anchors.margins: Theme.spacing.s24
            opacity: lrcDrop.containsDrag ? 1.0 : 0.0
            visible: opacity > 0.01
            radius: Theme.radius.r20
            color: Qt.rgba(0, 0, 0, 0.55)
            border.width: 2
            border.color: Theme.darkPalette.accent
            scale: Motion.reduceMotion ? 1.0 : (0.96 + 0.04 * lrcDropPop.value)

            Spring {
                id: lrcDropPop
                spec: Motion.snappy
                target: lrcDrop.containsDrag ? 1 : 0
            }

            Behavior on opacity {
                NumberAnimation {
                    duration: Motion.reduceMotion ? 0 : (lrcDrop.containsDrag ? Motion.durationShort : Motion.durationMicro)
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: lrcDrop.containsDrag ? Motion.easeStandard : Motion.easeExit
                }
            }

            Label {
                anchors.centerIn: parent
                text: qsTr("Drop lyrics (.lrc / .ttml / .yrc) or MV video to bind to this song")
                textStyle: Theme.typography.title1
                color: Theme.darkPalette.labelPrimary
            }
        }

        // Dismiss click layer for the sleep timer popover
        MouseArea {
            anchors.fill: parent
            visible: overlay.sleepMenuOpen
            z: 10
            onClicked: overlay.sleepMenuOpen = false
        }

        // Sleep timer & visualizer popover (spring emergence from top-right anchor)
        Spring {
            id: sleepPop
            spec: Motion.snappy
            target: overlay.sleepMenuOpen ? 1 : 0
        }

        Rectangle {
            id: sleepMenuCard
            opacity: overlay.sleepMenuOpen ? 1.0 : 0.0
            visible: opacity > 0.01
            enabled: overlay.sleepMenuOpen
            z: 11
            anchors.top: topBar.bottom
            anchors.right: parent.right
            anchors.rightMargin: Theme.spacing.s20
            width: 224
            height: sleepMenuCol.implicitHeight + 2 * Theme.spacing.s12
            radius: Theme.radius.r16
            color: Theme.darkPalette.surfaceRaised
            border.width: 1
            border.color: Theme.darkPalette.separator
            transformOrigin: Item.TopRight
            scale: Motion.reduceMotion ? 1.0 : (0.94 + sleepPop.value * 0.06)
            transform: Translate { y: Motion.reduceMotion ? 0 : (1.0 - sleepPop.value) * -8 }

            Behavior on opacity {
                NumberAnimation {
                    duration: Motion.reduceMotion ? 0 : (overlay.sleepMenuOpen ? Motion.durationShort : Motion.durationMicro)
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: overlay.sleepMenuOpen ? Motion.easeStandard : Motion.easeExit
                }
            }

            Column {
                id: sleepMenuCol
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: Theme.spacing.s12
                spacing: Theme.spacing.s4

                Label {
                    leftPadding: Theme.spacing.s8
                    bottomPadding: Theme.spacing.s4
                    text: qsTr("Sleep Timer")
                    textStyle: Theme.typography.captionStrong
                    color: Theme.darkPalette.labelSecondary
                }

                Repeater {
                    model: [
                        { label: qsTr("Off"), minutes: 0 },
                        { label: qsTr("After this song"), minutes: -1 },
                        { label: qsTr("15 minutes"), minutes: 15 },
                        { label: qsTr("30 minutes"), minutes: 30 },
                        { label: qsTr("45 minutes"), minutes: 45 },
                        { label: qsTr("60 minutes"), minutes: 60 }
                    ]

                    delegate: Rectangle {
                        id: optRow
                        required property var modelData
                        readonly property bool selected: (modelData.minutes === 0 && PlaybackController.sleepTimerRemaining === 0 && !PlaybackController.sleepAfterTrack)
                            || (modelData.minutes === -1 && PlaybackController.sleepAfterTrack)

                        width: sleepMenuCol.width
                        height: 32
                        radius: Theme.radius.r8
                        color: selected ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.22)
                            : optArea.containsMouse ? Theme.darkPalette.fillHover : "transparent"

                        Label {
                            anchors.left: parent.left
                            anchors.leftMargin: Theme.spacing.s8
                            anchors.verticalCenter: parent.verticalCenter
                            text: optRow.modelData.label
                            textStyle: optRow.selected ? Theme.typography.calloutStrong : Theme.typography.callout
                            color: optRow.selected ? overlay.stageAccent : Theme.darkPalette.labelPrimary
                        }
                        MouseArea {
                            id: optArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                PlaybackController.setSleepTimer(optRow.modelData.minutes);
                                overlay.sleepMenuOpen = false;
                            }
                        }
                    }
                }

                Rectangle {
                    width: parent.width
                    height: 1
                    color: Theme.darkPalette.separator
                }

                Item {
                    width: parent.width
                    height: 34

                    Label {
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s8
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Audio Spectrum")
                        textStyle: Theme.typography.callout
                        color: Theme.darkPalette.labelPrimary
                    }
                    Toggle {
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s4
                        anchors.verticalCenter: parent.verticalCenter
                        checked: PlaybackController.spectrumEnabled
                        accessibleName: qsTr("Audio Spectrum")
                        onToggled: checked => PlaybackController.spectrumEnabled = checked
                    }
                }

                Item {
                    width: parent.width
                    height: 34

                    Label {
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s8
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Background Video")
                        textStyle: Theme.typography.callout
                        color: Theme.darkPalette.labelPrimary
                    }
                    Toggle {
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s4
                        anchors.verticalCenter: parent.verticalCenter
                        checked: PlaybackController.videoBackdropEnabled
                        accessibleName: qsTr("Background Video")
                        onToggled: checked => PlaybackController.videoBackdropEnabled = checked
                    }
                }

                Item {
                    width: parent.width
                    height: 34

                    Label {
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s8
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Storyboard")
                        textStyle: Theme.typography.callout
                        color: Theme.darkPalette.labelPrimary
                    }
                    Toggle {
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s4
                        anchors.verticalCenter: parent.verticalCenter
                        checked: PlaybackController.storyboardEnabled
                        accessibleName: qsTr("Storyboard")
                        onToggled: checked => PlaybackController.storyboardEnabled = checked
                    }
                }

                Rectangle {
                    width: parent.width
                    height: 1
                    color: Theme.darkPalette.separator
                }

                Label {
                    leftPadding: Theme.spacing.s8
                    topPadding: Theme.spacing.s4
                    text: qsTr("Cover Style")
                    textStyle: Theme.typography.captionStrong
                    color: Theme.darkPalette.labelSecondary
                }

                Row {
                    width: parent.width
                    spacing: Theme.spacing.s4

                    Repeater {
                        model: [
                            { id: "square", label: qsTr("Square") },
                            { id: "orb", label: qsTr("Beat Orb") },
                            { id: "vinyl", label: qsTr("Vinyl") }
                        ]

                        delegate: Rectangle {
                            id: coverStyleChip
                            required property var modelData
                            readonly property bool selected: AppSettings.coverStyle === modelData.id

                            width: Math.floor((sleepMenuCol.width - 2 * Theme.spacing.s4) / 3)
                            height: 28
                            radius: Theme.radius.r8
                            color: selected ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.25)
                                : coverStyleArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken

                            Label {
                                anchors.centerIn: parent
                                text: coverStyleChip.modelData.label
                                textStyle: coverStyleChip.selected ? Theme.typography.captionStrong : Theme.typography.caption
                                color: coverStyleChip.selected ? overlay.stageAccent : Theme.darkPalette.labelPrimary
                            }

                            MouseArea {
                                id: coverStyleArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: AppSettings.coverStyle = coverStyleChip.modelData.id
                            }
                        }
                    }
                }
            }
        }

        // Dismiss click layer for dedicated Lyrics Tools popover
        MouseArea {
            anchors.fill: parent
            visible: overlay.lyricsMenuOpen
            z: 10
            onClicked: overlay.lyricsMenuOpen = false
        }

        // Dedicated Lyrics Tools popover (Online Lyrics Search, Lyrics Studio, Show/Style/Size)
        Spring {
            id: lyricsMenuPop
            spec: Motion.snappy
            target: overlay.lyricsMenuOpen ? 1 : 0
        }

        Rectangle {
            opacity: overlay.lyricsMenuOpen ? 1.0 : 0.0
            visible: opacity > 0.01
            enabled: overlay.lyricsMenuOpen
            z: 11
            anchors.right: parent.right
            anchors.rightMargin: Theme.spacing.s32
            y: 68
            width: 268
            height: Math.min(Math.max(200, overlay.height - 96), lyricsMenuCol.implicitHeight + 2 * Theme.spacing.s12)
            radius: Theme.radius.r12
            color: Theme.darkPalette.surfaceRaised
            border.width: 1
            border.color: Theme.darkPalette.separator
            clip: true
            transformOrigin: Item.TopRight
            scale: Motion.reduceMotion ? 1.0 : (0.94 + lyricsMenuPop.value * 0.06)
            transform: Translate { y: Motion.reduceMotion ? 0 : -(1.0 - lyricsMenuPop.value) * 8 }

            Behavior on opacity {
                NumberAnimation {
                    duration: Motion.reduceMotion ? 0 : (overlay.lyricsMenuOpen ? Motion.durationShort : Motion.durationMicro)
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: overlay.lyricsMenuOpen ? Motion.easeStandard : Motion.easeExit
                }
            }

            Flickable {
                id: lyricsMenuFlick
                anchors.fill: parent
                anchors.margins: Theme.spacing.s12
                contentWidth: width
                contentHeight: lyricsMenuCol.implicitHeight
                clip: true
                interactive: false
                boundsBehavior: Flickable.StopAtBounds

                WheelScroller {
                    flickable: lyricsMenuFlick
                }

                Column {
                    id: lyricsMenuCol
                    width: lyricsMenuFlick.width
                    spacing: Theme.spacing.s8

                Rectangle {
                    width: parent.width
                    height: 32
                    radius: Theme.radius.r8
                    color: onlineLyrBtnArea.containsMouse
                        ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.32)
                        : Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.20)
                    border.width: 1
                    border.color: Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.45)

                    Label {
                        anchors.centerIn: parent
                        text: qsTr("Search Online Lyrics")
                        textStyle: Theme.typography.captionStrong
                        color: overlay.stageAccent
                    }

                    MouseArea {
                        id: onlineLyrBtnArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: overlay.searchOnlineLyrics()
                    }
                }

                Rectangle {
                    width: parent.width
                    height: 30
                    radius: Theme.radius.r8
                    color: studioBtnArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken

                    Label {
                        anchors.centerIn: parent
                        text: qsTr("Lyrics Studio (Tap-to-Sync)")
                        textStyle: Theme.typography.captionStrong
                        color: Theme.darkPalette.labelPrimary
                    }

                    MouseArea {
                        id: studioBtnArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            overlay.lyricsMenuOpen = false;
                            overlay.lyricsStudioOpen = true;
                        }
                    }
                }

                Rectangle {
                    visible: LyricsModel.hasBoundLyrics
                    width: parent.width
                    height: 30
                    radius: Theme.radius.r8
                    color: clearBoundLyrArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken

                    Label {
                        anchors.centerIn: parent
                        text: qsTr("Clear Bound Lyrics")
                        textStyle: Theme.typography.captionStrong
                        color: Theme.darkPalette.labelSecondary
                    }

                    MouseArea {
                        id: clearBoundLyrArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            overlay.lyricsLayoutHold = false;
                            lyricsLayoutHoldTimer.stop();
                            LyricsModel.clearBoundLyrics();
                            overlay.lyricsMenuOpen = false;
                        }
                    }
                }

                Rectangle {
                    width: parent.width
                    height: 1
                    color: Theme.darkPalette.separator
                }

                // Multi-step lyric sync offset (±300 s) + one-click first-vocal alignment for DJ/extended remixes
                Column {
                    id: menuOffsetBox
                    visible: LyricsModel.hasLyrics && LyricsModel.synced
                    width: parent.width
                    spacing: Theme.spacing.s8

                    property int repeatDeltaMs: 0

                    Timer {
                        id: menuOffsetHoldTimer
                        interval: 120
                        repeat: true
                        onTriggered: {
                            if (menuOffsetBox.repeatDeltaMs !== 0)
                                LyricsModel.adjustOffsetMs(menuOffsetBox.repeatDeltaMs);
                            else
                                stop();
                        }
                    }

                    Item {
                        width: parent.width
                        height: 20

                        Label {
                            anchors.left: parent.left
                            anchors.leftMargin: Theme.spacing.s4
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("Sync Offset")
                            textStyle: Theme.typography.captionStrong
                            color: Theme.darkPalette.labelSecondary
                        }

                        Row {
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: Theme.spacing.s8

                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: {
                                    const s = LyricsModel.offsetMs / 1000.0;
                                    if (Math.abs(s) < 0.01)
                                        return "0.0s";
                                    return (s > 0 ? "+" : "−") + Math.abs(s).toFixed(1) + "s";
                                }
                                textStyle: Theme.typography.captionStrong
                                tabularNumbers: true
                                color: LyricsModel.offsetMs !== 0 ? overlay.stageAccent : Theme.darkPalette.labelPrimary
                            }

                            Rectangle {
                                visible: LyricsModel.offsetMs !== 0
                                anchors.verticalCenter: parent.verticalCenter
                                width: resetOffLbl.implicitWidth + Theme.spacing.s8
                                height: 18
                                radius: height / 2
                                color: resetOffArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken

                                Label {
                                    id: resetOffLbl
                                    anchors.centerIn: parent
                                    text: qsTr("Reset")
                                    textStyle: Theme.typography.micro
                                    color: Theme.darkPalette.labelSecondary
                                }

                                MouseArea {
                                    id: resetOffArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: LyricsModel.offsetMs = 0
                                }
                            }
                        }
                    }

                    Row {
                        width: parent.width
                        height: 26
                        spacing: 3

                        Repeater {
                            model: [
                                { label: "−5s", delta: -5000 },
                                { label: "−1s", delta: -1000 },
                                { label: "−.1", delta: -100 },
                                { label: "+.1", delta: 100 },
                                { label: "+1s", delta: 1000 },
                                { label: "+5s", delta: 5000 }
                            ]

                            delegate: Rectangle {
                                id: stepBtn
                                required property var modelData
                                width: Math.floor((menuOffsetBox.width - 5 * 3) / 6)
                                height: 26
                                radius: Theme.radius.r6
                                color: stepArea.pressed
                                    ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.28)
                                    : (stepArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken)

                                Label {
                                    anchors.centerIn: parent
                                    text: stepBtn.modelData.label
                                    textStyle: Theme.typography.micro
                                    tabularNumbers: true
                                    color: stepArea.containsMouse ? Theme.darkPalette.labelPrimary : Theme.darkPalette.labelSecondary
                                }

                                MouseArea {
                                    id: stepArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onPressed: {
                                        LyricsModel.adjustOffsetMs(stepBtn.modelData.delta);
                                        menuOffsetBox.repeatDeltaMs = stepBtn.modelData.delta;
                                        menuOffsetHoldTimer.restart();
                                    }
                                    onReleased: {
                                        menuOffsetHoldTimer.stop();
                                        menuOffsetBox.repeatDeltaMs = 0;
                                    }
                                    onCanceled: {
                                        menuOffsetHoldTimer.stop();
                                        menuOffsetBox.repeatDeltaMs = 0;
                                    }
                                }
                            }
                        }
                    }

                    Rectangle {
                        width: parent.width
                        height: 28
                        radius: Theme.radius.r8
                        color: snapFirstArea.containsMouse
                            ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.26)
                            : Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.14)
                        border.width: 1
                        border.color: Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.36)

                        Label {
                            anchors.centerIn: parent
                            text: qsTr("Snap 1st Line to Now")
                            textStyle: Theme.typography.captionStrong
                            color: overlay.stageAccent
                        }

                        MouseArea {
                            id: snapFirstArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: LyricsModel.alignFirstVocalLineToPosition(stage.smoothPosition)
                        }
                    }

                    Label {
                        width: parent.width
                        leftPadding: Theme.spacing.s4
                        rightPadding: Theme.spacing.s4
                        text: qsTr("Right-click any lyric line to align it here")
                        textStyle: Theme.typography.micro
                        color: Theme.darkPalette.labelTertiary
                        wrapMode: Text.WordWrap
                    }

                    Rectangle {
                        width: parent.width
                        height: 1
                        color: Theme.darkPalette.separator
                    }
                }

                Item {
                    width: parent.width
                    height: 30

                    Label {
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s4
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Show Lyrics")
                        textStyle: Theme.typography.callout
                        color: Theme.darkPalette.labelPrimary
                    }
                    Toggle {
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        checked: AppSettings.nowPlayingLyricsOpen
                        accessibleName: qsTr("Show Lyrics")
                        onToggled: checked => AppSettings.nowPlayingLyricsOpen = checked
                    }
                }

                Item {
                    width: parent.width
                    height: 30

                    Label {
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s4
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Lyrics Translation")
                        textStyle: Theme.typography.callout
                        color: Theme.darkPalette.labelPrimary
                    }
                    Toggle {
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        checked: AppSettings.showLyricsTranslation
                        accessibleName: qsTr("Lyrics Translation")
                        onToggled: checked => AppSettings.showLyricsTranslation = checked
                    }
                }

                Rectangle {
                    visible: LyricsModel.hasLyrics && !LyricsModel.instrumentalOnly
                    width: parent.width
                    height: 30
                    radius: Theme.radius.r8
                    color: LyricsModel.translating
                        ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.22)
                        : onlineTransBtnArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken
                    border.width: 1
                    border.color: Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b,
                        LyricsModel.translating ? 0.55 : 0.24)

                    Label {
                        anchors.centerIn: parent
                        text: LyricsModel.translating
                            ? qsTr("Translating online…")
                            : LyricsModel.hasTranslation
                            ? qsTr("Re-translate Online")
                            : qsTr("Translate Lyrics Online")
                        textStyle: Theme.typography.captionStrong
                        color: LyricsModel.translating ? overlay.stageAccent : Theme.darkPalette.labelPrimary
                    }
                    MouseArea {
                        id: onlineTransBtnArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: LyricsModel.translating ? Qt.ArrowCursor : Qt.PointingHandCursor
                        onClicked: {
                            if (LyricsModel.translating)
                                return;
                            AppSettings.showLyricsTranslation = true;
                            LyricsModel.translateCurrentLyrics(
                                lyricTranslatePill.targetLangCode,
                                AppSettings.networkProxyUrl,
                                LyricsModel.hasTranslation);
                        }
                    }
                }

                Label {
                    visible: LyricsModel.translationError !== "" && !LyricsModel.translating
                    width: parent.width
                    leftPadding: Theme.spacing.s4
                    wrapMode: Text.WordWrap
                    elide: Text.ElideNone
                    text: LyricsModel.translationError
                    textStyle: Theme.typography.caption
                    color: "#F5C469"
                }

                Item {
                    width: parent.width
                    height: 30

                    Label {
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s4
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Japanese Romaji")
                        textStyle: Theme.typography.callout
                        color: Theme.darkPalette.labelPrimary
                    }
                    Toggle {
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        checked: AppSettings.showRomajiLyrics
                        accessibleName: qsTr("Japanese Romaji")
                        onToggled: checked => AppSettings.showRomajiLyrics = checked
                    }
                }

                Item {
                    visible: AppSettings.showRomajiLyrics
                    width: parent.width
                    height: 30

                    Label {
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s4
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Align Romaji to Words")
                        textStyle: Theme.typography.callout
                        color: Theme.darkPalette.labelPrimary
                    }
                    Toggle {
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        checked: AppSettings.romajiAligned
                        accessibleName: qsTr("Align Romaji to Words")
                        onToggled: checked => AppSettings.romajiAligned = checked
                    }
                }

                Label {
                    leftPadding: Theme.spacing.s4
                    text: qsTr("Lyrics Style")
                    textStyle: Theme.typography.captionStrong
                    color: Theme.darkPalette.labelSecondary
                }

                Row {
                    width: parent.width
                    height: 28
                    spacing: Theme.spacing.s4

                    Repeater {
                        model: [
                            { id: "immersive", label: qsTr("Immersive") },
                            { id: "centered", label: qsTr("Centered") },
                            { id: "compact", label: qsTr("Compact") }
                        ]

                        delegate: Rectangle {
                            id: lyrStyleChip
                            required property var modelData
                            readonly property bool selected: AppSettings.lyricsStyle === modelData.id

                            width: Math.floor((lyricsMenuCol.width - 2 * Theme.spacing.s4) / 3)
                            height: 28
                            radius: Theme.radius.r8
                            color: selected ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.25)
                                : lyrStyleArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken

                            Label {
                                anchors.centerIn: parent
                                text: lyrStyleChip.modelData.label
                                textStyle: lyrStyleChip.selected ? Theme.typography.captionStrong : Theme.typography.caption
                                color: lyrStyleChip.selected ? overlay.stageAccent : Theme.darkPalette.labelPrimary
                            }

                            MouseArea {
                                id: lyrStyleArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: AppSettings.lyricsStyle = lyrStyleChip.modelData.id
                            }
                        }
                    }
                }

                // In-app Lyrics Font Size Scale (0.75x .. 1.50x)
                Item {
                    width: parent.width
                    height: 28

                    Label {
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s4
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Lyrics Size")
                        textStyle: Theme.typography.captionStrong
                        color: Theme.darkPalette.labelSecondary
                    }

                    Row {
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s4

                        Rectangle {
                            width: 30
                            height: 24
                            radius: Theme.radius.r8
                            color: lyrDownArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken
                            opacity: AppSettings.lyricsFontScale > 0.76 ? 1.0 : 0.45

                            Label {
                                anchors.centerIn: parent
                                text: "A−"
                                textStyle: Theme.typography.caption
                                color: Theme.darkPalette.labelPrimary
                            }
                            MouseArea {
                                id: lyrDownArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: AppSettings.lyricsFontScale = Math.max(0.75, AppSettings.lyricsFontScale - 0.10)
                            }
                        }

                        Rectangle {
                            width: 48
                            height: 24
                            radius: Theme.radius.r8
                            color: lyrResetArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken

                            Label {
                                anchors.centerIn: parent
                                text: Math.round(AppSettings.lyricsFontScale * 100) + "%"
                                textStyle: Theme.typography.caption
                                tabularNumbers: true
                                color: Math.abs(AppSettings.lyricsFontScale - 1.0) > 0.02 ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                            }
                            MouseArea {
                                id: lyrResetArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: AppSettings.lyricsFontScale = 1.0
                            }
                        }

                        Rectangle {
                            width: 30
                            height: 24
                            radius: Theme.radius.r8
                            color: lyrUpArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken
                            opacity: AppSettings.lyricsFontScale < 1.49 ? 1.0 : 0.45

                            Label {
                                anchors.centerIn: parent
                                text: "A+"
                                textStyle: Theme.typography.caption
                                color: Theme.darkPalette.labelPrimary
                            }
                            MouseArea {
                                id: lyrUpArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: AppSettings.lyricsFontScale = Math.min(1.50, AppSettings.lyricsFontScale + 0.10)
                            }
                        }
                    }
                }
                }
            }
        }

        // Dismiss click layer for Apple Music Sing-style Vocal Level popover
        MouseArea {
            anchors.fill: parent
            visible: overlay.vocalMenuOpen
            z: 10
            onClicked: overlay.vocalMenuOpen = false
        }

        Spring {
            id: vocalPop
            spec: Motion.snappy
            target: overlay.vocalMenuOpen ? 1 : 0
        }

        // Apple Music Sing-style live Vocal Level slider popover
        Rectangle {
            id: vocalMenuCard
            opacity: overlay.vocalMenuOpen ? 1.0 : 0.0
            visible: opacity > 0.01
            enabled: overlay.vocalMenuOpen
            z: 11
            anchors.top: topBar.bottom
            anchors.right: parent.right
            anchors.rightMargin: Theme.spacing.s20
            width: 300
            height: vocalMenuCol.implicitHeight + 2 * Theme.spacing.s16
            radius: Theme.radius.r16
            color: Theme.darkPalette.surfaceRaised
            border.width: 1
            border.color: Theme.darkPalette.separator
            clip: true
            transformOrigin: Item.TopRight
            scale: Motion.reduceMotion ? 1.0 : (0.94 + vocalPop.value * 0.06)
            transform: Translate { y: Motion.reduceMotion ? 0 : (1.0 - vocalPop.value) * -8 }

            Behavior on opacity {
                NumberAnimation {
                    duration: Motion.reduceMotion ? 0 : (overlay.vocalMenuOpen ? Motion.durationShort : Motion.durationMicro)
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: overlay.vocalMenuOpen ? Motion.easeStandard : Motion.easeExit
                }
            }

            Column {
                id: vocalMenuCol
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.margins: Theme.spacing.s16
                spacing: Theme.spacing.s12

                Item {
                    width: parent.width
                    height: 22

                    Row {
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s8

                        Icon {
                            anchors.verticalCenter: parent.verticalCenter
                            name: "mic"
                            size: 16
                            color: PlaybackController.vocalReduction > 0.01 ? overlay.stageAccent : Theme.darkPalette.labelPrimary
                        }
                        Label {
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("Vocal Level")
                            textStyle: Theme.typography.calloutStrong
                            color: Theme.darkPalette.labelPrimary
                        }
                    }

                    Label {
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        tabularNumbers: true
                        textStyle: Theme.typography.captionStrong
                        color: PlaybackController.vocalReduction > 0.01 ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                        text: PlaybackController.vocalReduction <= 0.01
                            ? qsTr("Original (100%)")
                            : (PlaybackController.vocalReduction >= 0.99
                                ? qsTr("Instrumental")
                                : qsTr("Vocals %1%").arg(Math.round((1.0 - PlaybackController.vocalReduction) * 100)))
                    }
                }

                Item {
                    width: parent.width
                    height: 28

                    Label {
                        id: vocalMinLbl
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("0%")
                        textStyle: Theme.typography.micro
                        tabularNumbers: true
                        color: Theme.darkPalette.labelTertiary
                    }

                    Label {
                        id: vocalMaxLbl
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("100%")
                        textStyle: Theme.typography.micro
                        tabularNumbers: true
                        color: Theme.darkPalette.labelTertiary
                    }

                    Slider {
                        anchors.left: vocalMinLbl.right
                        anchors.leftMargin: Theme.spacing.s8
                        anchors.right: vocalMaxLbl.left
                        anchors.rightMargin: Theme.spacing.s8
                        anchors.verticalCenter: parent.verticalCenter
                        trackColor: Theme.darkPalette.fillTrack
                        fillColor: overlay.stageAccent
                        knobColor: Theme.darkPalette.labelPrimary
                        value: 1.0 - PlaybackController.vocalReduction
                        accessibleName: qsTr("Vocal Level")
                        onMoved: v => PlaybackController.vocalReduction = 1.0 - v

                        WheelHandler {
                            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                            onWheel: event => {
                                const delta = event.angleDelta.y > 0 ? -0.05 : 0.05;
                                PlaybackController.vocalReduction = Math.max(0.0, Math.min(1.0, PlaybackController.vocalReduction + delta));
                                event.accepted = true;
                            }
                        }
                    }
                }

                Row {
                    width: parent.width
                    spacing: Theme.spacing.s8

                    Repeater {
                        model: [
                            { label: qsTr("Instrumental"), reduction: 1.0 },
                            { label: qsTr("Guide 35%"), reduction: 0.65 },
                            { label: qsTr("Original"), reduction: 0.0 }
                        ]

                        Rectangle {
                            id: vocalPresetPill
                            required property var modelData
                            readonly property bool active: Math.abs(PlaybackController.vocalReduction - modelData.reduction) < 0.04
                            width: (vocalMenuCol.width - 2 * Theme.spacing.s8) / 3
                            height: 28
                            radius: Theme.radius.r8
                            color: active
                                ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.24)
                                : (presetArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken)
                            border.width: active ? 1 : 0
                            border.color: Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.6)

                            Label {
                                anchors.centerIn: parent
                                text: vocalPresetPill.modelData.label
                                textStyle: Theme.typography.captionStrong
                                color: vocalPresetPill.active ? overlay.stageAccent : Theme.darkPalette.labelPrimary
                            }
                            MouseArea {
                                id: presetArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: PlaybackController.vocalReduction = vocalPresetPill.modelData.reduction
                            }
                        }
                    }
                }

                Label {
                    width: parent.width
                    wrapMode: Text.WordWrap
                    text: qsTr("64-bit Mid/Side vocal reduction · 140 Hz sub-bass protection")
                    textStyle: Theme.typography.micro
                    color: Theme.darkPalette.labelTertiary
                }
            }
        }

        // Dismiss click layer for Visual Effects Studio popover
        MouseArea {
            anchors.fill: parent
            visible: overlay.visualMenuOpen
            z: 10
            onClicked: overlay.visualMenuOpen = false
        }

        // Live Visual Effects & Beat Orb Customization popover (persisted in AppSettings)
        Spring {
            id: visualPop
            spec: Motion.snappy
            target: overlay.visualMenuOpen ? 1 : 0
        }

        Rectangle {
            id: visualMenuCard
            opacity: overlay.visualMenuOpen ? 1.0 : 0.0
            visible: opacity > 0.01
            enabled: overlay.visualMenuOpen
            z: 11
            anchors.top: topBar.bottom
            anchors.right: parent.right
            anchors.rightMargin: Theme.spacing.s20
            width: 316
            height: Math.min(visualMenuCol.implicitHeight + 2 * Theme.spacing.s12, Math.max(240, parent.height - 110))
            radius: Theme.radius.r16
            color: Theme.darkPalette.surfaceRaised
            border.width: 1
            border.color: Theme.darkPalette.separator
            clip: true
            transformOrigin: Item.TopRight
            scale: Motion.reduceMotion ? 1.0 : (0.94 + visualPop.value * 0.06)
            transform: Translate { y: Motion.reduceMotion ? 0 : (1.0 - visualPop.value) * -8 }

            Behavior on opacity {
                NumberAnimation {
                    duration: Motion.reduceMotion ? 0 : (overlay.visualMenuOpen ? Motion.durationShort : Motion.durationMicro)
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: overlay.visualMenuOpen ? Motion.easeStandard : Motion.easeExit
                }
            }

            Flickable {
                id: visualMenuFlick
                anchors.fill: parent
                anchors.margins: Theme.spacing.s12
                contentWidth: width
                contentHeight: visualMenuCol.implicitHeight
                flickableDirection: Flickable.VerticalFlick
                boundsBehavior: Flickable.StopAtBounds
                clip: true

                Column {
                    id: visualMenuCol
                    width: parent.width
                    spacing: Theme.spacing.s8

                    Item {
                        width: parent.width
                        height: 18

                        Label {
                            anchors.left: parent.left
                            anchors.leftMargin: Theme.spacing.s4
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("Visual Theme")
                            textStyle: Theme.typography.captionStrong
                            color: Theme.darkPalette.labelSecondary
                        }
                        Label {
                            anchors.right: parent.right
                            anchors.rightMargin: Theme.spacing.s4
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("%1 installed").arg(overlay.coverStyleList.length)
                            textStyle: Theme.typography.micro
                            color: Theme.darkPalette.labelTertiary
                        }
                    }

                    // Extensible Visual Theme List (supports built-in & future extension themes)
                    Flickable {
                        id: themeListFlick
                        width: parent.width
                        height: Math.min(themeListCol.implicitHeight, 152)
                        contentWidth: width
                        contentHeight: themeListCol.implicitHeight
                        boundsBehavior: Flickable.StopAtBounds
                        clip: true

                        Column {
                            id: themeListCol
                            width: parent.width
                            spacing: Theme.spacing.s4

                            Repeater {
                                model: overlay.coverStyleList

                                delegate: Rectangle {
                                    id: themeRow
                                    required property var modelData
                                    readonly property bool selected: AppSettings.coverStyle === String(modelData.id)

                                    width: themeListCol.width
                                    height: themeRowText.implicitHeight + 12
                                    radius: Theme.radius.r8
                                    color: selected
                                        ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.24)
                                        : themeRowArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken
                                    border.width: selected ? 1 : 0
                                    border.color: selected ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.55) : "transparent"

                                    Rectangle {
                                        id: themeDot
                                        anchors.left: parent.left
                                        anchors.leftMargin: Theme.spacing.s8
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: 7
                                        height: 7
                                        radius: 3.5
                                        color: themeRow.selected ? overlay.stageAccent : Theme.darkPalette.labelTertiary
                                        opacity: themeRow.selected ? 1.0 : 0.45
                                    }

                                    Column {
                                        id: themeRowText
                                        anchors.left: themeDot.right
                                        anchors.leftMargin: Theme.spacing.s8
                                        anchors.right: themeSourceBadge.left
                                        anchors.rightMargin: Theme.spacing.s8
                                        anchors.verticalCenter: parent.verticalCenter
                                        spacing: 1

                                        Label {
                                            width: parent.width
                                            text: overlay.coverStyleTitle(themeRow.modelData)
                                            textStyle: themeRow.selected ? Theme.typography.captionStrong : Theme.typography.caption
                                            color: themeRow.selected ? overlay.stageAccent : Theme.darkPalette.labelPrimary
                                            elide: Text.ElideRight
                                        }
                                        Label {
                                            visible: text !== ""
                                            width: parent.width
                                            text: overlay.coverStyleSubtitle(themeRow.modelData)
                                            textStyle: Theme.typography.micro
                                            color: Theme.darkPalette.labelTertiary
                                            elide: Text.ElideRight
                                        }
                                    }

                                    Rectangle {
                                        id: themeSourceBadge
                                        anchors.right: parent.right
                                        anchors.rightMargin: Theme.spacing.s8
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: themeSourceLbl.implicitWidth + 10
                                        height: 18
                                        radius: 9
                                        color: Boolean(themeRow.modelData.builtIn)
                                            ? Qt.rgba(1, 1, 1, 0.08)
                                            : Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.22)

                                        Label {
                                            id: themeSourceLbl
                                            anchors.centerIn: parent
                                            text: Boolean(themeRow.modelData.builtIn) ? qsTr("Built-in") : qsTr("Ext")
                                            textStyle: Theme.typography.micro
                                            color: Boolean(themeRow.modelData.builtIn)
                                                ? Theme.darkPalette.labelSecondary : overlay.stageAccent
                                        }
                                    }

                                    MouseArea {
                                        id: themeRowArea
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: AppSettings.coverStyle = String(themeRow.modelData.id)
                                    }
                                }
                            }
                        }
                    }

                    Rectangle {
                        width: parent.width
                        height: 1
                        color: Theme.darkPalette.separator
                    }

                    Label {
                        leftPadding: Theme.spacing.s4
                        text: qsTr("Rotation & Direction")
                        textStyle: Theme.typography.captionStrong
                        color: Theme.darkPalette.labelSecondary
                    }

                    // Independent Rotation Speed & Still / CW / CCW controls (Outer Ring, Inner Ring, Orb Cover, Vinyl).
                    // Model MUST remain static (no AppSettings bindings inside the array literal) so dragging
                    // any Slider never recreates the Repeater delegates mid-drag!
                    Repeater {
                        model: [
                            { key: "outer", label: qsTr("Outer Ring"), defSpeed: 1.0 },
                            { key: "inner", label: qsTr("Inner Ring"), defSpeed: 1.0 },
                            { key: "cover", label: qsTr("Orb Cover"), defSpeed: 0.0 },
                            { key: "vinyl", label: qsTr("Vinyl Platter"), defSpeed: 1.0 }
                        ]

                        delegate: Column {
                            id: rotCtrl
                            required property var modelData
                            readonly property string k: String(modelData.key)
                            readonly property real defSpeed: Number(modelData.defSpeed)
                            readonly property real curSpeed: k === "outer" ? AppSettings.orbOuterRingSpeed
                                : (k === "inner" ? AppSettings.orbInnerRingSpeed
                                    : (k === "cover" ? AppSettings.orbCoverRotationSpeed : AppSettings.vinylRotationSpeed))
                            readonly property int curDir: k === "outer" ? AppSettings.orbOuterRingDirection
                                : (k === "inner" ? AppSettings.orbInnerRingDirection
                                    : (k === "cover" ? AppSettings.orbCoverRotationDirection : AppSettings.vinylRotationDirection))
                            readonly property bool isStill: curSpeed < 0.01

                            function applySpeed(s: real): void {
                                const clamped = Math.max(0.0, Math.min(2.50, s));
                                if (k === "outer")
                                    AppSettings.orbOuterRingSpeed = clamped;
                                else if (k === "inner")
                                    AppSettings.orbInnerRingSpeed = clamped;
                                else if (k === "cover")
                                    AppSettings.orbCoverRotationSpeed = clamped;
                                else if (k === "vinyl")
                                    AppSettings.vinylRotationSpeed = clamped;
                            }

                            function applyDir(d: int): void {
                                if (k === "outer")
                                    AppSettings.orbOuterRingDirection = d;
                                else if (k === "inner")
                                    AppSettings.orbInnerRingDirection = d;
                                else if (k === "cover")
                                    AppSettings.orbCoverRotationDirection = d;
                                else if (k === "vinyl")
                                    AppSettings.vinylRotationDirection = d;
                                if (rotCtrl.isStill)
                                    rotCtrl.applySpeed(rotCtrl.defSpeed > 0.05 ? rotCtrl.defSpeed : 1.0);
                            }

                            width: visualMenuCol.width
                            spacing: 2

                            Item {
                                width: parent.width
                                height: 22

                                Label {
                                    anchors.left: parent.left
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: rotCtrl.modelData.label
                                    textStyle: Theme.typography.caption
                                    color: Theme.darkPalette.labelPrimary
                                }

                                Row {
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    spacing: Theme.spacing.s4

                                    Label {
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: Math.round(rotCtrl.curSpeed * 100) + "%"
                                        textStyle: Theme.typography.caption
                                        tabularNumbers: true
                                        color: Math.abs(rotCtrl.curSpeed - rotCtrl.defSpeed) > 0.02
                                            ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                                    }

                                    // Compact 3-state Still / CW / CCW pill control
                                    Row {
                                        anchors.verticalCenter: parent.verticalCenter
                                        spacing: 2

                                        // Still (0%)
                                        Rectangle {
                                            width: stillLbl.implicitWidth + 10
                                            height: 18
                                            radius: 9
                                            color: rotCtrl.isStill
                                                ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.34)
                                                : (stillArea.containsMouse ? Qt.rgba(1, 1, 1, 0.14) : Theme.darkPalette.surfaceSunken)
                                            border.width: 1
                                            border.color: rotCtrl.isStill ? overlay.stageAccent : Qt.rgba(1, 1, 1, 0.12)

                                            Label {
                                                id: stillLbl
                                                anchors.centerIn: parent
                                                text: qsTr("Still")
                                                textStyle: Theme.typography.micro
                                                color: rotCtrl.isStill ? Theme.darkPalette.labelPrimary : Theme.darkPalette.labelSecondary
                                            }

                                            MouseArea {
                                                id: stillArea
                                                anchors.fill: parent
                                                hoverEnabled: true
                                                cursorShape: Qt.PointingHandCursor
                                                onClicked: rotCtrl.applySpeed(0.0)
                                            }
                                        }

                                        // CW ↻
                                        Rectangle {
                                            readonly property bool activeState: !rotCtrl.isStill && rotCtrl.curDir >= 0
                                            width: 22
                                            height: 18
                                            radius: 9
                                            color: activeState
                                                ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.34)
                                                : (cwArea.containsMouse ? Qt.rgba(1, 1, 1, 0.14) : Theme.darkPalette.surfaceSunken)
                                            border.width: 1
                                            border.color: activeState ? overlay.stageAccent : Qt.rgba(1, 1, 1, 0.12)

                                            Icon {
                                                anchors.centerIn: parent
                                                name: "rotateCw"
                                                size: 13
                                                color: parent.activeState ? Theme.darkPalette.labelPrimary : Theme.darkPalette.labelSecondary
                                            }

                                            MouseArea {
                                                id: cwArea
                                                anchors.fill: parent
                                                hoverEnabled: true
                                                cursorShape: Qt.PointingHandCursor
                                                onClicked: rotCtrl.applyDir(1)
                                            }
                                        }

                                        // CCW ↺
                                        Rectangle {
                                            readonly property bool activeState: !rotCtrl.isStill && rotCtrl.curDir < 0
                                            width: 22
                                            height: 18
                                            radius: 9
                                            color: activeState
                                                ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.34)
                                                : (ccwArea.containsMouse ? Qt.rgba(1, 1, 1, 0.14) : Theme.darkPalette.surfaceSunken)
                                            border.width: 1
                                            border.color: activeState ? overlay.stageAccent : Qt.rgba(1, 1, 1, 0.12)

                                            Icon {
                                                anchors.centerIn: parent
                                                name: "rotateCcw"
                                                size: 13
                                                color: parent.activeState ? Theme.darkPalette.labelPrimary : Theme.darkPalette.labelSecondary
                                            }

                                            MouseArea {
                                                id: ccwArea
                                                anchors.fill: parent
                                                hoverEnabled: true
                                                cursorShape: Qt.PointingHandCursor
                                                onClicked: rotCtrl.applyDir(-1)
                                            }
                                        }
                                    }
                                }
                            }

                            Slider {
                                width: parent.width
                                value: rotCtrl.curSpeed / 2.50
                                stepSize: 0.04
                                trackColor: Theme.darkPalette.fillTrack
                                fillColor: overlay.stageAccent
                                knobColor: Theme.darkPalette.labelPrimary
                                accessibleName: rotCtrl.modelData.label
                                onMoved: v => rotCtrl.applySpeed(v * 2.50)
                            }
                        }
                    }

                    Rectangle {
                        width: parent.width
                        height: 1
                        color: Theme.darkPalette.separator
                    }

                    Label {
                        leftPadding: Theme.spacing.s4
                        text: qsTr("Visual Effects")
                        textStyle: Theme.typography.captionStrong
                        color: Theme.darkPalette.labelSecondary
                    }

                    // Orb Stage Size slider (60% .. 140%)
                    Column {
                        width: parent.width
                        spacing: 2

                        Item {
                            width: parent.width
                            height: 18

                            Label {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Orb Stage Size")
                                textStyle: Theme.typography.caption
                                color: Theme.darkPalette.labelPrimary
                            }
                            Label {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: Math.round(AppSettings.orbStageScale * 100) + "%"
                                textStyle: Theme.typography.caption
                                tabularNumbers: true
                                color: Math.abs(AppSettings.orbStageScale - 1.0) > 0.02
                                    ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                            }
                        }

                        Slider {
                            width: parent.width
                            value: (AppSettings.orbStageScale - 0.60) / 0.80
                            stepSize: 0.05
                            trackColor: Theme.darkPalette.fillTrack
                            fillColor: overlay.stageAccent
                            knobColor: Theme.darkPalette.labelPrimary
                            accessibleName: qsTr("Orb Stage Size")
                            onMoved: v => AppSettings.orbStageScale = 0.60 + v * 0.80
                        }
                    }

                    // Spectrum Bar Height slider (50% .. 160%)
                    Column {
                        width: parent.width
                        spacing: 2

                        Item {
                            width: parent.width
                            height: 18

                            Label {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Spectrum Height")
                                textStyle: Theme.typography.caption
                                color: Theme.darkPalette.labelPrimary
                            }
                            Label {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: Math.round(AppSettings.orbSpectrumScale * 100) + "%"
                                textStyle: Theme.typography.caption
                                tabularNumbers: true
                                color: Math.abs(AppSettings.orbSpectrumScale - 1.0) > 0.02
                                    ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                            }
                        }

                        Slider {
                            width: parent.width
                            value: (AppSettings.orbSpectrumScale - 0.50) / 1.10
                            stepSize: 0.05
                            trackColor: Theme.darkPalette.fillTrack
                            fillColor: overlay.stageAccent
                            knobColor: Theme.darkPalette.labelPrimary
                            accessibleName: qsTr("Spectrum Height")
                            onMoved: v => AppSettings.orbSpectrumScale = 0.50 + v * 1.10
                        }
                    }

                    // Pulse Mode: BPM Beat Sync vs Calm Breathing Orb (ideal for ballads / ambient)
                    Column {
                        width: parent.width
                        spacing: Theme.spacing.s4

                        Label {
                            text: qsTr("Pulse Mode")
                            textStyle: Theme.typography.caption
                            color: Theme.darkPalette.labelPrimary
                        }

                        Row {
                            width: parent.width
                            spacing: Theme.spacing.s4

                            Repeater {
                                model: [
                                    { sync: true, label: qsTr("BPM Beat") },
                                    { sync: false, label: qsTr("Breathing") }
                                ]
                                delegate: Rectangle {
                                    id: pulseModePill
                                    required property var modelData
                                    readonly property bool active: AppSettings.orbBeatSync === pulseModePill.modelData.sync
                                    width: Math.floor((visualMenuCol.width - Theme.spacing.s4) / 2)
                                    height: 28
                                    radius: Theme.radius.r8
                                    color: active
                                        ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.24)
                                        : pulseModeArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken
                                    border.width: active ? 1 : 0
                                    border.color: Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.50)

                                    Label {
                                        anchors.centerIn: parent
                                        text: pulseModePill.modelData.label
                                        textStyle: pulseModePill.active ? Theme.typography.captionStrong : Theme.typography.caption
                                        color: pulseModePill.active ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                                    }
                                    MouseArea {
                                        id: pulseModeArea
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: AppSettings.orbBeatSync = pulseModePill.modelData.sync
                                    }
                                }
                            }
                        }
                    }

                    // Beat Punch / Intensity slider (0% .. 160%)
                    Column {
                        width: parent.width
                        spacing: 2

                        Item {
                            width: parent.width
                            height: 18

                            Label {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Beat Intensity")
                                textStyle: Theme.typography.caption
                                color: Theme.darkPalette.labelPrimary
                            }
                            Label {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: Math.round(AppSettings.orbBeatIntensity * 100) + "%"
                                textStyle: Theme.typography.caption
                                tabularNumbers: true
                                color: Math.abs(AppSettings.orbBeatIntensity - 1.0) > 0.02
                                    ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                            }
                        }

                        Slider {
                            width: parent.width
                            value: AppSettings.orbBeatIntensity / 1.60
                            stepSize: 0.05
                            trackColor: Theme.darkPalette.fillTrack
                            fillColor: overlay.stageAccent
                            knobColor: Theme.darkPalette.labelPrimary
                            accessibleName: qsTr("Beat Intensity")
                            onMoved: v => AppSettings.orbBeatIntensity = v * 1.60
                        }
                    }

                    // Glow & Color Saturation slider (30% .. 180%)
                    Column {
                        width: parent.width
                        spacing: 2

                        Item {
                            width: parent.width
                            height: 18

                            Label {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Color Saturation")
                                textStyle: Theme.typography.caption
                                color: Theme.darkPalette.labelPrimary
                            }
                            Label {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: Math.round(AppSettings.visualSaturation * 100) + "%"
                                textStyle: Theme.typography.caption
                                tabularNumbers: true
                                color: Math.abs(AppSettings.visualSaturation - 1.0) > 0.02
                                    ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                            }
                        }

                        Slider {
                            width: parent.width
                            value: (AppSettings.visualSaturation - 0.30) / 1.50
                            stepSize: 0.05
                            trackColor: Theme.darkPalette.fillTrack
                            fillColor: overlay.stageAccent
                            knobColor: Theme.darkPalette.labelPrimary
                            accessibleName: qsTr("Color Saturation")
                            onMoved: v => AppSettings.visualSaturation = 0.30 + v * 1.50
                        }
                    }

                    // Visual Beat Offset slider (-150 ms .. +150 ms, 5 ms snap)
                    Column {
                        width: parent.width
                        spacing: 2

                        Item {
                            width: parent.width
                            height: 18

                            Label {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Beat Offset")
                                textStyle: Theme.typography.caption
                                color: Theme.darkPalette.labelPrimary
                            }
                            Label {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: (AppSettings.beatVisualOffsetMs > 0 ? "+" : "") + AppSettings.beatVisualOffsetMs + " ms"
                                textStyle: Theme.typography.caption
                                tabularNumbers: true
                                color: AppSettings.beatVisualOffsetMs !== 0
                                    ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                            }
                        }

                        Slider {
                            width: parent.width
                            value: (AppSettings.beatVisualOffsetMs + 150) / 300.0
                            stepSize: 5.0 / 300.0
                            trackColor: Theme.darkPalette.fillTrack
                            fillColor: overlay.stageAccent
                            knobColor: Theme.darkPalette.labelPrimary
                            accessibleName: qsTr("Beat Offset")
                            onMoved: v => AppSettings.beatVisualOffsetMs = Math.round((v * 300.0 - 150.0) / 5.0) * 5
                        }
                    }

                    // Per-track manual Tap Tempo beat calibration (persisted per track)
                    Column {
                        width: parent.width
                        spacing: Theme.spacing.s4

                        Item {
                            width: parent.width
                            height: 18

                            Label {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Tap Tempo Calibration")
                                textStyle: Theme.typography.caption
                                color: Theme.darkPalette.labelPrimary
                            }
                            Label {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: {
                                    if (overlay.tapDetectedBpm > 0)
                                        return overlay.tapDetectedBpm.toFixed(1) + " BPM";
                                    if (overlay.liveBaseBpm > 0.5) {
                                        const rate = Math.max(0.25, Number(PlaybackController.speed) || 1.0);
                                        const bpmStr = Math.abs(rate - 1.0) >= 0.005
                                            ? (overlay.liveBaseBpm.toFixed(1) + " → " + overlay.liveBpm.toFixed(1) + " BPM")
                                            : (overlay.liveBaseBpm.toFixed(1) + " BPM");
                                        return PlaybackController.hasManualBeatOverride
                                            ? (bpmStr + " · " + qsTr("Custom")) : bpmStr;
                                    }
                                    return PlaybackController.hasManualBeatOverride ? qsTr("Custom") : qsTr("Auto");
                                }
                                textStyle: Theme.typography.caption
                                tabularNumbers: true
                                color: (overlay.tapDetectedBpm > 0 || PlaybackController.hasManualBeatOverride)
                                    ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                            }
                        }

                        Row {
                            width: parent.width
                            spacing: Theme.spacing.s4

                            Rectangle {
                                width: Math.floor((visualMenuCol.width - 2 * Theme.spacing.s4) * 0.44)
                                height: 26
                                radius: Theme.radius.r8
                                color: tapBtnArea.pressed
                                    ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.42)
                                    : tapBtnArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken

                                Label {
                                    anchors.centerIn: parent
                                    text: overlay.tapCount > 0 ? qsTr("Tap (%1)").arg(overlay.tapCount) : qsTr("Tap Beat")
                                    textStyle: Theme.typography.captionStrong
                                    color: Theme.darkPalette.labelPrimary
                                }
                                MouseArea {
                                    id: tapBtnArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        const res = PlaybackController.tapTempo();
                                        overlay.tapDetectedBpm = Number(res.bpm || 0);
                                        overlay.tapCount = Number(res.tapCount || 0);
                                        overlay.lastTapTrackPosMs = PlaybackController.extrapolatedPosition() * 1000.0;
                                    }
                                }
                            }

                            Rectangle {
                                readonly property bool canApply: overlay.tapDetectedBpm >= 40 && overlay.tapCount >= 3 && PlaybackController.hasTrack
                                width: Math.floor((visualMenuCol.width - 2 * Theme.spacing.s4) * 0.28)
                                height: 26
                                radius: Theme.radius.r8
                                opacity: canApply ? 1.0 : 0.45
                                color: canApply
                                    ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.28)
                                    : Theme.darkPalette.surfaceSunken

                                Label {
                                    anchors.centerIn: parent
                                    text: qsTr("Apply")
                                    textStyle: Theme.typography.captionStrong
                                    color: parent.canApply ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    enabled: parent.canApply
                                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                    onClicked: {
                                        PlaybackController.applyManualBeatGrid(overlay.tapDetectedBpm, overlay.lastTapTrackPosMs);
                                        PlaybackController.resetTapTempo();
                                        overlay.tapDetectedBpm = 0;
                                        overlay.tapCount = 0;
                                    }
                                }
                            }

                            Rectangle {
                                readonly property bool canReset: overlay.tapCount > 0 || PlaybackController.hasManualBeatOverride
                                width: Math.floor((visualMenuCol.width - 2 * Theme.spacing.s4) * 0.28)
                                height: 26
                                radius: Theme.radius.r8
                                opacity: canReset ? 1.0 : 0.45
                                color: resetTapArea.containsMouse && canReset ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken

                                Label {
                                    anchors.centerIn: parent
                                    text: qsTr("Auto")
                                    textStyle: Theme.typography.caption
                                    color: Theme.darkPalette.labelPrimary
                                }
                                MouseArea {
                                    id: resetTapArea
                                    anchors.fill: parent
                                    enabled: parent.canReset
                                    hoverEnabled: true
                                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                    onClicked: {
                                        PlaybackController.resetTapTempo();
                                        overlay.tapDetectedBpm = 0;
                                        overlay.tapCount = 0;
                                        if (PlaybackController.hasManualBeatOverride)
                                            PlaybackController.clearManualBeatGrid();
                                    }
                                }
                            }
                        }

                        // Quick 1-click half-time (÷2) / double-time (×2) octave override
                        Row {
                            width: parent.width
                            spacing: Theme.spacing.s4

                            Rectangle {
                                readonly property real targetBpm: overlay.liveBaseBpm * 0.5
                                readonly property bool canHalve: PlaybackController.hasTrack && targetBpm >= 40.0
                                width: Math.floor((visualMenuCol.width - Theme.spacing.s4) * 0.5)
                                height: 24
                                radius: Theme.radius.r8
                                opacity: canHalve ? 1.0 : 0.45
                                color: halfBpmArea.pressed && canHalve
                                    ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.36)
                                    : (halfBpmArea.containsMouse && canHalve ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken)

                                Label {
                                    anchors.centerIn: parent
                                    text: parent.canHalve
                                        ? ("÷2  (" + Math.round(parent.targetBpm) + ")")
                                        : qsTr("÷2 Half")
                                    textStyle: Theme.typography.caption
                                    tabularNumbers: true
                                    color: Theme.darkPalette.labelPrimary
                                }
                                MouseArea {
                                    id: halfBpmArea
                                    anchors.fill: parent
                                    enabled: parent.canHalve
                                    hoverEnabled: true
                                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                    onClicked: {
                                        PlaybackController.resetTapTempo();
                                        overlay.tapDetectedBpm = 0;
                                        overlay.tapCount = 0;
                                        PlaybackController.applyManualBeatGrid(parent.targetBpm, overlay.liveBeatAnchorMs);
                                    }
                                }
                            }

                            Rectangle {
                                readonly property real targetBpm: overlay.liveBaseBpm * 2.0
                                readonly property bool canDouble: PlaybackController.hasTrack && overlay.liveBaseBpm > 0.5 && targetBpm <= 300.0
                                width: Math.floor((visualMenuCol.width - Theme.spacing.s4) * 0.5)
                                height: 24
                                radius: Theme.radius.r8
                                opacity: canDouble ? 1.0 : 0.45
                                color: doubleBpmArea.pressed && canDouble
                                    ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.36)
                                    : (doubleBpmArea.containsMouse && canDouble ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken)

                                Label {
                                    anchors.centerIn: parent
                                    text: parent.canDouble
                                        ? ("×2  (" + Math.round(parent.targetBpm) + ")")
                                        : qsTr("×2 Double")
                                    textStyle: Theme.typography.caption
                                    tabularNumbers: true
                                    color: Theme.darkPalette.labelPrimary
                                }
                                MouseArea {
                                    id: doubleBpmArea
                                    anchors.fill: parent
                                    enabled: parent.canDouble
                                    hoverEnabled: true
                                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                    onClicked: {
                                        PlaybackController.resetTapTempo();
                                        overlay.tapDetectedBpm = 0;
                                        overlay.tapCount = 0;
                                        PlaybackController.applyManualBeatGrid(parent.targetBpm, overlay.liveBeatAnchorMs);
                                    }
                                }
                            }
                        }
                    }

                    // User-customizable & auto-detected Kiai climax sections
                    Column {
                        width: parent.width
                        spacing: Theme.spacing.s4

                        Item {
                            width: parent.width
                            height: 18

                            Label {
                                anchors.left: parent.left
                                anchors.leftMargin: Theme.spacing.s4
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Kiai Sections")
                                textStyle: Theme.typography.caption
                                color: Theme.darkPalette.labelPrimary
                            }
                            Label {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: {
                                    const src = PlaybackController.kiaiSource;
                                    if (src === "custom")
                                        return qsTr("Custom");
                                    if (src === "beatmap")
                                        return qsTr("Beatmap");
                                    if (src === "auto")
                                        return qsTr("Auto");
                                    return qsTr("None");
                                }
                                textStyle: Theme.typography.caption
                                color: PlaybackController.hasKiai ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                            }
                        }

                        Row {
                            id: kiaiActionRow
                            width: parent.width
                            spacing: Theme.spacing.s4

                            readonly property bool marking: PlaybackController.kiaiMarkStart >= 0
                            readonly property bool hasCustom: PlaybackController.kiaiSource === "custom"
                            readonly property bool hasLoop: PlaybackController.loopA >= 0 && PlaybackController.loopB > PlaybackController.loopA + 1.0
                            readonly property bool showSecondary: marking || hasCustom || hasLoop

                            Rectangle {
                                width: kiaiActionRow.showSecondary
                                    ? Math.floor((visualMenuCol.width - Theme.spacing.s4) * 0.62)
                                    : visualMenuCol.width
                                height: 26
                                radius: Theme.radius.r8
                                opacity: PlaybackController.hasTrack && PlaybackController.duration > 0 ? 1.0 : 0.45
                                color: kiaiActionRow.marking
                                    ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.34)
                                    : (kiaiMarkBtnArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken)
                                border.width: kiaiActionRow.marking ? 1 : 0
                                border.color: Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.68)

                                Label {
                                    anchors.centerIn: parent
                                    text: kiaiActionRow.marking
                                        ? qsTr("Mark End (%1)").arg(overlay.formatTime(PlaybackController.kiaiMarkStart))
                                        : qsTr("Mark Kiai Start")
                                    textStyle: Theme.typography.captionStrong
                                    tabularNumbers: true
                                    color: kiaiActionRow.marking ? overlay.stageAccent : Theme.darkPalette.labelPrimary
                                }
                                MouseArea {
                                    id: kiaiMarkBtnArea
                                    anchors.fill: parent
                                    enabled: PlaybackController.hasTrack && PlaybackController.duration > 0
                                    hoverEnabled: true
                                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                    onClicked: PlaybackController.toggleMarkKiai()
                                }
                            }

                            Rectangle {
                                visible: kiaiActionRow.showSecondary
                                width: Math.floor((visualMenuCol.width - Theme.spacing.s4) * 0.38)
                                height: 26
                                radius: Theme.radius.r8
                                color: kiaiAuxBtnArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken

                                Label {
                                    anchors.centerIn: parent
                                    text: kiaiActionRow.marking
                                        ? qsTr("Cancel")
                                        : (kiaiActionRow.hasCustom ? qsTr("Reset") : qsTr("From A-B"))
                                    textStyle: Theme.typography.caption
                                    color: Theme.darkPalette.labelPrimary
                                }
                                MouseArea {
                                    id: kiaiAuxBtnArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        if (kiaiActionRow.marking) {
                                            PlaybackController.cancelMarkKiai();
                                        } else if (kiaiActionRow.hasCustom) {
                                            PlaybackController.clearCustomKiaiIntervals();
                                        } else {
                                            PlaybackController.addLoopAsKiai();
                                        }
                                    }
                                }
                            }
                        }

                        Flow {
                            visible: PlaybackController.kiaiIntervals.length > 0
                            width: parent.width
                            spacing: Theme.spacing.s4

                            Repeater {
                                model: PlaybackController.kiaiIntervals

                                delegate: Rectangle {
                                    id: kiaiChip
                                    required property var modelData
                                    readonly property bool isCustom: PlaybackController.kiaiSource === "custom"
                                    width: kiaiChipRow.implicitWidth + Theme.spacing.s12
                                    height: 22
                                    radius: height / 2
                                    color: kiaiChipJumpArea.containsMouse
                                        ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.28)
                                        : Qt.rgba(1, 1, 1, 0.10)
                                    border.width: isCustom ? 1 : 0
                                    border.color: Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.45)

                                    MouseArea {
                                        id: kiaiChipJumpArea
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: PlaybackController.seek(Number(kiaiChip.modelData.start))
                                    }

                                    Row {
                                        id: kiaiChipRow
                                        anchors.centerIn: parent
                                        spacing: Theme.spacing.s4

                                        Label {
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: overlay.formatTime(Number(kiaiChip.modelData.start)) + "–" + overlay.formatTime(Number(kiaiChip.modelData.end))
                                            textStyle: Theme.typography.micro
                                            tabularNumbers: true
                                            color: Theme.darkPalette.labelPrimary
                                        }

                                        Label {
                                            visible: kiaiChip.isCustom
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: "×"
                                            textStyle: Theme.typography.micro
                                            color: Theme.darkPalette.labelSecondary

                                            MouseArea {
                                                anchors.fill: parent
                                                anchors.margins: -Theme.spacing.s4
                                                cursorShape: Qt.PointingHandCursor
                                                onClicked: mouse => {
                                                    mouse.accepted = true;
                                                    PlaybackController.removeCustomKiaiInterval(Number(kiaiChip.modelData.start));
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        // Kiai Lighting Style switcher (3x2 grid: Both (default) / Side Glow / Soft Beams / Stage Spotlight / Quad Chase / Off)
                        Label {
                            leftPadding: Theme.spacing.s4
                            text: qsTr("Kiai Lighting")
                            textStyle: Theme.typography.caption
                            color: Theme.darkPalette.labelPrimary
                        }

                        Grid {
                            width: parent.width
                            columns: 3
                            rowSpacing: Theme.spacing.s4
                            columnSpacing: Theme.spacing.s4

                            Repeater {
                                model: [
                                    { id: "both", label: qsTr("Both") },
                                    { id: "side", label: qsTr("Side Glow") },
                                    { id: "beams", label: qsTr("Soft Beams") },
                                    { id: "halo", label: qsTr("Stage Spotlight") },
                                    { id: "quad", label: qsTr("Quad Chase") },
                                    { id: "off", label: qsTr("Off") }
                                ]

                                delegate: Rectangle {
                                    id: kiaiStyleChip
                                    required property var modelData
                                    readonly property bool selected: AppSettings.kiaiLightStyle === String(kiaiStyleChip.modelData.id)
                                    width: Math.floor((visualMenuCol.width - 2 * Theme.spacing.s4) / 3)
                                    height: 24
                                    radius: Theme.radius.r8
                                    color: selected
                                        ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.28)
                                        : (kiaiStyleArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken)
                                    border.width: selected ? 1 : 0
                                    border.color: Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.62)

                                    Label {
                                        anchors.centerIn: parent
                                        width: parent.width - 4
                                        horizontalAlignment: Text.AlignHCenter
                                        elide: Text.ElideRight
                                        text: String(kiaiStyleChip.modelData.label)
                                        textStyle: Theme.typography.micro
                                        color: kiaiStyleChip.selected ? overlay.stageAccent : Theme.darkPalette.labelPrimary
                                    }
                                    MouseArea {
                                        id: kiaiStyleArea
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: AppSettings.kiaiLightStyle = String(kiaiStyleChip.modelData.id)
                                    }
                                }
                            }
                        }

                        // Independent Kiai Entry Burst switcher (Star Fountain / Star Arcs / Quad Fountain / Off)
                        Label {
                            leftPadding: Theme.spacing.s4
                            text: qsTr("Entry Burst")
                            textStyle: Theme.typography.caption
                            color: Theme.darkPalette.labelPrimary
                        }

                        Row {
                            width: parent.width
                            spacing: Theme.spacing.s4

                            Repeater {
                                model: [
                                    { id: "stars", label: qsTr("Star Fountain") },
                                    { id: "arc", label: qsTr("Star Arcs") },
                                    { id: "quadstars", label: qsTr("Quad Fountain") },
                                    { id: "off", label: qsTr("Off") }
                                ]

                                delegate: Rectangle {
                                    id: kiaiBurstChip
                                    required property var modelData
                                    readonly property bool selected: AppSettings.kiaiBurstStyle === String(kiaiBurstChip.modelData.id)
                                    width: Math.floor((visualMenuCol.width - 3 * Theme.spacing.s4) / 4)
                                    height: 24
                                    radius: Theme.radius.r8
                                    color: selected
                                        ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.28)
                                        : (kiaiBurstArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken)
                                    border.width: selected ? 1 : 0
                                    border.color: Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.62)

                                    Label {
                                        anchors.centerIn: parent
                                        width: parent.width - 4
                                        horizontalAlignment: Text.AlignHCenter
                                        elide: Text.ElideRight
                                        text: String(kiaiBurstChip.modelData.label)
                                        textStyle: Theme.typography.micro
                                        color: kiaiBurstChip.selected ? overlay.stageAccent : Theme.darkPalette.labelPrimary
                                    }
                                    MouseArea {
                                        id: kiaiBurstArea
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: AppSettings.kiaiBurstStyle = String(kiaiBurstChip.modelData.id)
                                    }
                                }
                            }
                        }

                        // Kiai Lighting Brightness slider (30% .. 160%)
                        Column {
                            visible: AppSettings.kiaiLightStyle !== "off" || AppSettings.kiaiBurstStyle !== "off"
                            width: parent.width
                            spacing: 2

                            Item {
                                width: parent.width
                                height: 18

                                Label {
                                    anchors.left: parent.left
                                    anchors.leftMargin: Theme.spacing.s4
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: qsTr("Kiai Brightness")
                                    textStyle: Theme.typography.caption
                                    color: Theme.darkPalette.labelPrimary
                                }
                                Label {
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: Math.round(AppSettings.kiaiLightIntensity * 100) + "%"
                                    textStyle: Theme.typography.caption
                                    tabularNumbers: true
                                    color: Math.abs(AppSettings.kiaiLightIntensity - 1.0) > 0.02
                                        ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                                }
                            }

                            Slider {
                                width: parent.width
                                value: (AppSettings.kiaiLightIntensity - 0.30) / 1.30
                                stepSize: 0.05
                                trackColor: Theme.darkPalette.fillTrack
                                fillColor: overlay.stageAccent
                                knobColor: Theme.darkPalette.labelPrimary
                                accessibleName: qsTr("Kiai Brightness")
                                onMoved: v => AppSettings.kiaiLightIntensity = 0.30 + v * 1.30
                            }
                        }
                    }

                    // Spectrum Bar Count (32 / 48 / 64 / 96)
                    Column {
                        width: parent.width
                        spacing: Theme.spacing.s4

                        Label {
                            leftPadding: Theme.spacing.s4
                            text: qsTr("Spectrum Bars")
                            textStyle: Theme.typography.caption
                            color: Theme.darkPalette.labelPrimary
                        }

                        Row {
                            width: parent.width
                            spacing: Theme.spacing.s4

                            Repeater {
                                model: [32, 48, 64, 96]

                                delegate: Rectangle {
                                    id: barCountChip
                                    required property int modelData
                                    readonly property bool selected: AppSettings.orbBarCount === modelData

                                    width: Math.floor((visualMenuCol.width - 3 * Theme.spacing.s4) / 4)
                                    height: 26
                                    radius: Theme.radius.r8
                                    color: selected
                                        ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.25)
                                        : barCountArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken

                                    Label {
                                        anchors.centerIn: parent
                                        text: String(barCountChip.modelData)
                                        textStyle: barCountChip.selected ? Theme.typography.captionStrong : Theme.typography.caption
                                        tabularNumbers: true
                                        color: barCountChip.selected ? overlay.stageAccent : Theme.darkPalette.labelPrimary
                                    }
                                    MouseArea {
                                        id: barCountArea
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: AppSettings.orbBarCount = barCountChip.modelData
                                    }
                                }
                            }
                        }
                    }

                    Rectangle {
                        width: parent.width
                        height: 1
                        color: Theme.darkPalette.separator
                    }

                    Label {
                        leftPadding: Theme.spacing.s4
                        text: qsTr("Orb Layers")
                        textStyle: Theme.typography.captionStrong
                        color: Theme.darkPalette.labelSecondary
                    }

                    // 2x2 interactive visual layer toggles
                    Grid {
                        width: parent.width
                        columns: 2
                        spacing: Theme.spacing.s4

                        Repeater {
                            model: [
                                { id: "arcs", label: qsTr("Orbital Arcs"), on: AppSettings.orbShowArcs },
                                { id: "peaks", label: qsTr("Peak Dots"), on: AppSettings.orbShowPeaks },
                                { id: "particles", label: qsTr("Star Shards"), on: AppSettings.orbShowParticles },
                                { id: "ripple", label: qsTr("Shockwave"), on: AppSettings.orbShowRipple }
                            ]

                            delegate: Rectangle {
                                id: layerChip
                                required property var modelData
                                width: Math.floor((visualMenuCol.width - Theme.spacing.s4) / 2)
                                height: 28
                                radius: Theme.radius.r8
                                color: modelData.on
                                    ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.24)
                                    : layerArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken

                                Label {
                                    anchors.centerIn: parent
                                    text: layerChip.modelData.label
                                    textStyle: layerChip.modelData.on ? Theme.typography.captionStrong : Theme.typography.caption
                                    color: layerChip.modelData.on ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                                }
                                MouseArea {
                                    id: layerArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        if (layerChip.modelData.id === "arcs")
                                            AppSettings.orbShowArcs = !AppSettings.orbShowArcs;
                                        else if (layerChip.modelData.id === "peaks")
                                            AppSettings.orbShowPeaks = !AppSettings.orbShowPeaks;
                                        else if (layerChip.modelData.id === "particles")
                                            AppSettings.orbShowParticles = !AppSettings.orbShowParticles;
                                        else if (layerChip.modelData.id === "ripple")
                                            AppSettings.orbShowRipple = !AppSettings.orbShowRipple;
                                    }
                                }
                            }
                        }
                    }

                    // Full-width Translucent Chart Notes toggle for Beat Orb stage left area
                    Rectangle {
                        width: parent.width
                        height: 30
                        radius: Theme.radius.r8
                        color: AppSettings.orbShowChartNotes
                            ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.24)
                            : chartNotesChipArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken
                        border.width: AppSettings.orbShowChartNotes ? 1 : 0
                        border.color: Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.45)

                        Row {
                            anchors.centerIn: parent
                            spacing: Theme.spacing.s8

                            Rectangle {
                                anchors.verticalCenter: parent.verticalCenter
                                width: 6
                                height: 6
                                radius: 3
                                color: AppSettings.orbShowChartNotes ? overlay.stageAccent : Theme.darkPalette.labelTertiary
                            }

                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Left Chart Notes")
                                textStyle: AppSettings.orbShowChartNotes ? Theme.typography.captionStrong : Theme.typography.caption
                                color: AppSettings.orbShowChartNotes ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                            }
                        }

                        MouseArea {
                            id: chartNotesChipArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: AppSettings.orbShowChartNotes = !AppSettings.orbShowChartNotes
                        }
                    }

                    // Tunable Chart Note Highway parameters (Scroll Speed & Translucency)
                    Column {
                        width: parent.width
                        visible: AppSettings.orbShowChartNotes
                        spacing: Theme.spacing.s8

                        // Scroll Speed (10 .. 40, classic osu!mania scale)
                        Column {
                            width: parent.width
                            spacing: 2

                            Item {
                                width: parent.width
                                height: 18

                                Label {
                                    anchors.left: parent.left
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: qsTr("Note Scroll Speed")
                                    textStyle: Theme.typography.caption
                                    color: Theme.darkPalette.labelPrimary
                                }
                                Label {
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: Math.round(AppSettings.orbChartScrollSpeed) + " (" + Math.round(13720 / AppSettings.orbChartScrollSpeed) + " ms)"
                                    textStyle: Theme.typography.caption
                                    tabularNumbers: true
                                    color: Math.abs(AppSettings.orbChartScrollSpeed - 22.0) > 0.5
                                        ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                                }
                            }

                            Slider {
                                width: parent.width
                                value: (AppSettings.orbChartScrollSpeed - 10.0) / 30.0
                                stepSize: 1.0 / 30.0
                                trackColor: Theme.darkPalette.fillTrack
                                fillColor: overlay.stageAccent
                                knobColor: Theme.darkPalette.labelPrimary
                                accessibleName: qsTr("Note Scroll Speed")
                                onMoved: v => AppSettings.orbChartScrollSpeed = Math.round(10.0 + v * 30.0)
                            }
                        }

                        // Translucency (20% .. 95%)
                        Column {
                            width: parent.width
                            spacing: 2

                            Item {
                                width: parent.width
                                height: 18

                                Label {
                                    anchors.left: parent.left
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: qsTr("Note Opacity")
                                    textStyle: Theme.typography.caption
                                    color: Theme.darkPalette.labelPrimary
                                }
                                Label {
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: Math.round(AppSettings.orbChartOpacity * 100) + "%"
                                    textStyle: Theme.typography.caption
                                    tabularNumbers: true
                                    color: Math.abs(AppSettings.orbChartOpacity - 0.62) > 0.02
                                        ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                                }
                            }

                            Slider {
                                width: parent.width
                                value: (AppSettings.orbChartOpacity - 0.20) / 0.75
                                stepSize: 0.05 / 0.75
                                trackColor: Theme.darkPalette.fillTrack
                                fillColor: overlay.stageAccent
                                knobColor: Theme.darkPalette.labelPrimary
                                accessibleName: qsTr("Note Opacity")
                                onMoved: v => AppSettings.orbChartOpacity = 0.20 + v * 0.75
                            }
                        }

                        // Chart Difficulty selector (shown when multiple difficulties exist for the track)
                        Column {
                            width: parent.width
                            visible: orbChartNotes.chartCount > 1
                            spacing: Theme.spacing.s4

                            Item {
                                width: parent.width
                                height: 18

                                Label {
                                    anchors.left: parent.left
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: qsTr("Chart Difficulty")
                                    textStyle: Theme.typography.caption
                                    color: Theme.darkPalette.labelPrimary
                                }
                                Label {
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: (orbChartNotes.selectedChartIndex + 1) + "/" + orbChartNotes.chartCount
                                    textStyle: Theme.typography.caption
                                    tabularNumbers: true
                                    color: Theme.darkPalette.labelSecondary
                                }
                            }

                            Flow {
                                width: parent.width
                                spacing: Theme.spacing.s4

                                Repeater {
                                    model: orbChartNotes.availableCharts

                                    delegate: Rectangle {
                                        id: diffChip
                                        required property int index
                                        required property var modelData
                                        readonly property bool active: orbChartNotes.selectedChartIndex === diffChip.index
                                        width: Math.min(parent.width, diffChipLbl.implicitWidth + Theme.spacing.s12)
                                        height: 24
                                        radius: Theme.radius.r8
                                        color: diffChip.active
                                            ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.26)
                                            : diffChipArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken
                                        border.width: diffChip.active ? 1 : 0
                                        border.color: Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.55)

                                        Label {
                                            id: diffChipLbl
                                            anchors.centerIn: parent
                                            width: Math.min(implicitWidth, parent.width - Theme.spacing.s8)
                                            text: String(diffChip.modelData.label ?? "")
                                            textStyle: diffChip.active ? Theme.typography.captionStrong : Theme.typography.caption
                                            color: diffChip.active ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                                            elide: Text.ElideRight
                                        }
                                        MouseArea {
                                            id: diffChipArea
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: orbChartNotes.selectedChartIndex = diffChip.index
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // Full-width 3D Orbital Lyrics toggle for fullscreen Beat Orb stage
                    Rectangle {
                        width: parent.width
                        height: 30
                        radius: Theme.radius.r8
                        color: AppSettings.orbOrbitalLyrics
                            ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.24)
                            : orbitalLyricsChipArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken
                        border.width: AppSettings.orbOrbitalLyrics ? 1 : 0
                        border.color: Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.45)

                        Row {
                            anchors.centerIn: parent
                            spacing: Theme.spacing.s8

                            Rectangle {
                                anchors.verticalCenter: parent.verticalCenter
                                width: 6
                                height: 6
                                radius: 3
                                color: AppSettings.orbOrbitalLyrics ? overlay.stageAccent : Theme.darkPalette.labelTertiary
                            }

                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("3D Orbital Lyrics")
                                textStyle: AppSettings.orbOrbitalLyrics ? Theme.typography.captionStrong : Theme.typography.caption
                                color: AppSettings.orbOrbitalLyrics ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                            }
                        }

                        MouseArea {
                            id: orbitalLyricsChipArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: AppSettings.orbOrbitalLyrics = !AppSettings.orbOrbitalLyrics
                        }
                    }

                    // Tunable 3D Orbital Lyrics Ring parameters (expanded while enabled)
                    Column {
                        width: parent.width
                        visible: AppSettings.orbOrbitalLyrics
                        spacing: Theme.spacing.s8

                        // Glide Direction (<- Left / Still / -> Right) + Orbital Rails toggle
                        Column {
                            width: parent.width
                            spacing: Theme.spacing.s4

                            Item {
                                width: parent.width
                                height: 18

                                Label {
                                    anchors.left: parent.left
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: qsTr("Ring Glide")
                                    textStyle: Theme.typography.caption
                                    color: Theme.darkPalette.labelPrimary
                                }

                                Rectangle {
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    height: 18
                                    width: railsChipLabel.implicitWidth + 14
                                    radius: Theme.radius.r6
                                    color: AppSettings.orbLyricsShowRails
                                        ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.24)
                                        : railsChipArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken

                                    Label {
                                        id: railsChipLabel
                                        anchors.centerIn: parent
                                        text: qsTr("Orbital Rails")
                                        textStyle: Theme.typography.caption
                                        color: AppSettings.orbLyricsShowRails ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                                    }
                                    MouseArea {
                                        id: railsChipArea
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: AppSettings.orbLyricsShowRails = !AppSettings.orbLyricsShowRails
                                    }
                                }
                            }

                            Row {
                                width: parent.width
                                spacing: Theme.spacing.s4

                                Repeater {
                                    model: [
                                        { dir: -1, label: qsTr("← Left") },
                                        { dir: 0, label: qsTr("Still") },
                                        { dir: 1, label: qsTr("Right →") }
                                    ]

                                    delegate: Rectangle {
                                        id: lyrDirChip
                                        required property var modelData
                                        readonly property bool selected: AppSettings.orbLyricsDirection === modelData.dir
                                        width: Math.floor((visualMenuCol.width - 2 * Theme.spacing.s4) / 3)
                                        height: 24
                                        radius: Theme.radius.r6
                                        color: selected
                                            ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.25)
                                            : lyrDirArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken

                                        Label {
                                            anchors.centerIn: parent
                                            text: lyrDirChip.modelData.label
                                            textStyle: lyrDirChip.selected ? Theme.typography.captionStrong : Theme.typography.caption
                                            color: lyrDirChip.selected ? overlay.stageAccent : Theme.darkPalette.labelPrimary
                                        }
                                        MouseArea {
                                            id: lyrDirArea
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: AppSettings.orbLyricsDirection = lyrDirChip.modelData.dir
                                        }
                                    }
                                }
                            }
                        }

                        // Glide Speed (0% .. 250%)
                        Column {
                            width: parent.width
                            spacing: 2

                            Item {
                                width: parent.width
                                height: 18

                                Label {
                                    anchors.left: parent.left
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: qsTr("Glide Speed")
                                    textStyle: Theme.typography.caption
                                    color: Theme.darkPalette.labelPrimary
                                }
                                Label {
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: Math.round(AppSettings.orbLyricsDriftSpeed * 100) + "%"
                                    textStyle: Theme.typography.caption
                                    tabularNumbers: true
                                    color: Math.abs(AppSettings.orbLyricsDriftSpeed - 1.0) > 0.02
                                        ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                                }
                            }

                            Slider {
                                width: parent.width
                                value: AppSettings.orbLyricsDriftSpeed / 2.50
                                stepSize: 0.02
                                trackColor: Theme.darkPalette.fillTrack
                                fillColor: overlay.stageAccent
                                knobColor: Theme.darkPalette.labelPrimary
                                accessibleName: qsTr("Glide Speed")
                                onMoved: v => AppSettings.orbLyricsDriftSpeed = v * 2.50
                            }
                        }

                        // Orbit Radius (1.35x .. 2.80x)
                        Column {
                            width: parent.width
                            spacing: 2

                            Item {
                                width: parent.width
                                height: 18

                                Label {
                                    anchors.left: parent.left
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: qsTr("Orbit Radius")
                                    textStyle: Theme.typography.caption
                                    color: Theme.darkPalette.labelPrimary
                                }
                                Label {
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: AppSettings.orbLyricsRadius.toFixed(2) + "×"
                                    textStyle: Theme.typography.caption
                                    tabularNumbers: true
                                    color: Math.abs(AppSettings.orbLyricsRadius - 2.02) > 0.03
                                        ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                                }
                            }

                            Slider {
                                width: parent.width
                                value: (AppSettings.orbLyricsRadius - 1.35) / 1.45
                                stepSize: 0.02
                                trackColor: Theme.darkPalette.fillTrack
                                fillColor: overlay.stageAccent
                                knobColor: Theme.darkPalette.labelPrimary
                                accessibleName: qsTr("Orbit Radius")
                                onMoved: v => AppSettings.orbLyricsRadius = 1.35 + v * 1.45
                            }
                        }

                        // Ring Text Size (65% .. 160%)
                        Column {
                            width: parent.width
                            spacing: 2

                            Item {
                                width: parent.width
                                height: 18

                                Label {
                                    anchors.left: parent.left
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: qsTr("Ring Text Size")
                                    textStyle: Theme.typography.caption
                                    color: Theme.darkPalette.labelPrimary
                                }
                                Label {
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: Math.round(AppSettings.orbLyricsFontScale * 100) + "%"
                                    textStyle: Theme.typography.caption
                                    tabularNumbers: true
                                    color: Math.abs(AppSettings.orbLyricsFontScale - 1.0) > 0.02
                                        ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                                }
                            }

                            Slider {
                                width: parent.width
                                value: (AppSettings.orbLyricsFontScale - 0.65) / 0.95
                                stepSize: 0.02
                                trackColor: Theme.darkPalette.fillTrack
                                fillColor: overlay.stageAccent
                                knobColor: Theme.darkPalette.labelPrimary
                                accessibleName: qsTr("Ring Text Size")
                                onMoved: v => AppSettings.orbLyricsFontScale = 0.65 + v * 0.95
                            }
                        }

                        // Tilt Pitch (-35 deg .. +35 deg)
                        Column {
                            width: parent.width
                            spacing: 2

                            Item {
                                width: parent.width
                                height: 18

                                Label {
                                    anchors.left: parent.left
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: qsTr("Tilt Pitch")
                                    textStyle: Theme.typography.caption
                                    color: Theme.darkPalette.labelPrimary
                                }
                                Label {
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: (AppSettings.orbLyricsPitch >= 0 ? "+" : "") + Math.round(AppSettings.orbLyricsPitch) + "°"
                                    textStyle: Theme.typography.caption
                                    tabularNumbers: true
                                    color: Math.abs(AppSettings.orbLyricsPitch - 8.5) > 1.0
                                        ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                                }
                            }

                            Slider {
                                width: parent.width
                                value: (AppSettings.orbLyricsPitch + 35.0) / 70.0
                                stepSize: 0.015
                                trackColor: Theme.darkPalette.fillTrack
                                fillColor: overlay.stageAccent
                                knobColor: Theme.darkPalette.labelPrimary
                                accessibleName: qsTr("Tilt Pitch")
                                onMoved: v => AppSettings.orbLyricsPitch = -35.0 + v * 70.0
                            }
                        }

                        // Tilt Roll (-35 deg .. +35 deg)
                        Column {
                            width: parent.width
                            spacing: 2

                            Item {
                                width: parent.width
                                height: 18

                                Label {
                                    anchors.left: parent.left
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: qsTr("Tilt Roll")
                                    textStyle: Theme.typography.caption
                                    color: Theme.darkPalette.labelPrimary
                                }
                                Label {
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: (AppSettings.orbLyricsRoll >= 0 ? "+" : "") + Math.round(AppSettings.orbLyricsRoll) + "°"
                                    textStyle: Theme.typography.caption
                                    tabularNumbers: true
                                    color: Math.abs(AppSettings.orbLyricsRoll) > 1.0
                                        ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                                }
                            }

                            Slider {
                                width: parent.width
                                value: (AppSettings.orbLyricsRoll + 35.0) / 70.0
                                stepSize: 0.015
                                trackColor: Theme.darkPalette.fillTrack
                                fillColor: overlay.stageAccent
                                knobColor: Theme.darkPalette.labelPrimary
                                accessibleName: qsTr("Tilt Roll")
                                onMoved: v => AppSettings.orbLyricsRoll = -35.0 + v * 70.0
                            }
                        }

                        // Zero-G Float Sway (0% .. 200%)
                        Column {
                            width: parent.width
                            spacing: 2

                            Item {
                                width: parent.width
                                height: 18

                                Label {
                                    anchors.left: parent.left
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: qsTr("Float Sway")
                                    textStyle: Theme.typography.caption
                                    color: Theme.darkPalette.labelPrimary
                                }
                                Label {
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: Math.round(AppSettings.orbLyricsFloat * 100) + "%"
                                    textStyle: Theme.typography.caption
                                    tabularNumbers: true
                                    color: Math.abs(AppSettings.orbLyricsFloat - 1.0) > 0.02
                                        ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                                }
                            }

                            Slider {
                                width: parent.width
                                value: AppSettings.orbLyricsFloat / 2.00
                                stepSize: 0.025
                                trackColor: Theme.darkPalette.fillTrack
                                fillColor: overlay.stageAccent
                                knobColor: Theme.darkPalette.labelPrimary
                                accessibleName: qsTr("Float Sway")
                                onMoved: v => AppSettings.orbLyricsFloat = v * 2.00
                            }
                        }

                        // Front Opacity (25% .. 100%)
                        Column {
                            width: parent.width
                            spacing: 2

                            Item {
                                width: parent.width
                                height: 18

                                Label {
                                    anchors.left: parent.left
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: qsTr("Front Opacity")
                                    textStyle: Theme.typography.caption
                                    color: Theme.darkPalette.labelPrimary
                                }
                                Label {
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: Math.round(AppSettings.orbLyricsOpacity * 100) + "%"
                                    textStyle: Theme.typography.caption
                                    tabularNumbers: true
                                    color: Math.abs(AppSettings.orbLyricsOpacity - 0.78) > 0.02
                                        ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                                }
                            }

                            Slider {
                                width: parent.width
                                value: (AppSettings.orbLyricsOpacity - 0.25) / 0.75
                                stepSize: 0.02
                                trackColor: Theme.darkPalette.fillTrack
                                fillColor: overlay.stageAccent
                                knobColor: Theme.darkPalette.labelPrimary
                                accessibleName: qsTr("Front Opacity")
                                onMoved: v => AppSettings.orbLyricsOpacity = 0.25 + v * 0.75
                            }
                        }

                        // Back Preview Opacity (0% .. 100%)
                        Column {
                            width: parent.width
                            spacing: 2

                            Item {
                                width: parent.width
                                height: 18

                                Label {
                                    anchors.left: parent.left
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: qsTr("Back Preview")
                                    textStyle: Theme.typography.caption
                                    color: Theme.darkPalette.labelPrimary
                                }
                                Label {
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: Math.round(AppSettings.orbLyricsBackOpacity * 100) + "%"
                                    textStyle: Theme.typography.caption
                                    tabularNumbers: true
                                    color: Math.abs(AppSettings.orbLyricsBackOpacity - 0.34) > 0.02
                                        ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                                }
                            }

                            Slider {
                                width: parent.width
                                value: AppSettings.orbLyricsBackOpacity
                                stepSize: 0.02
                                trackColor: Theme.darkPalette.fillTrack
                                fillColor: overlay.stageAccent
                                knobColor: Theme.darkPalette.labelPrimary
                                accessibleName: qsTr("Back Preview")
                                onMoved: v => AppSettings.orbLyricsBackOpacity = v
                            }
                        }

                        // Halo Glow & Beat Pulse (0% .. 200%)
                        Column {
                            width: parent.width
                            spacing: 2

                            Item {
                                width: parent.width
                                height: 18

                                Label {
                                    anchors.left: parent.left
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: qsTr("Ring Glow")
                                    textStyle: Theme.typography.caption
                                    color: Theme.darkPalette.labelPrimary
                                }
                                Label {
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: Math.round(AppSettings.orbLyricsGlow * 100) + "%"
                                    textStyle: Theme.typography.caption
                                    tabularNumbers: true
                                    color: Math.abs(AppSettings.orbLyricsGlow - 1.0) > 0.02
                                        ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                                }
                            }

                            Slider {
                                width: parent.width
                                value: AppSettings.orbLyricsGlow / 2.00
                                stepSize: 0.025
                                trackColor: Theme.darkPalette.fillTrack
                                fillColor: overlay.stageAccent
                                knobColor: Theme.darkPalette.labelPrimary
                                accessibleName: qsTr("Ring Glow")
                                onMoved: v => AppSettings.orbLyricsGlow = v * 2.00
                            }
                        }
                    }

                    Rectangle {
                        width: parent.width
                        height: 28
                        radius: Theme.radius.r8
                        color: visResetArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken

                        Label {
                            anchors.centerIn: parent
                            text: qsTr("Reset Visual Defaults")
                            textStyle: Theme.typography.captionStrong
                            color: Theme.darkPalette.labelPrimary
                        }
                        MouseArea {
                            id: visResetArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: AppSettings.resetVisualEffects()
                        }
                    }
                }
            }
        }

        // Dismiss click layer for Online Lyrics picker
        MouseArea {
            anchors.fill: parent
            visible: overlay.onlineLyricsOpen
            z: 14
            onClicked: overlay.onlineLyricsOpen = false
        }

        // Plugin Online Lyrics candidate picker (FEATURE_MATRIX §8)
        Spring {
            id: onlineLyricsPop
            spec: Motion.snappy
            target: overlay.onlineLyricsOpen ? 1 : 0
        }

        Rectangle {
            opacity: overlay.onlineLyricsOpen ? 1.0 : 0.0
            visible: opacity > 0.01
            enabled: overlay.onlineLyricsOpen
            z: 15
            anchors.centerIn: parent
            width: Math.min(520, parent.width - Theme.spacing.s32)
            height: Math.min(520, onlineLyrCol.implicitHeight + 2 * Theme.spacing.s20)
            radius: Theme.radius.r16
            color: Theme.darkPalette.surfaceRaised
            border.width: 1
            border.color: Theme.darkPalette.separator
            transformOrigin: Item.Center
            scale: Motion.reduceMotion ? 1.0 : (0.95 + onlineLyricsPop.value * 0.05)
            transform: Translate { y: Motion.reduceMotion ? 0 : (1.0 - onlineLyricsPop.value) * 12 }

            Behavior on opacity {
                NumberAnimation {
                    duration: Motion.reduceMotion ? 0 : (overlay.onlineLyricsOpen ? Motion.durationShort : Motion.durationMicro)
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: overlay.onlineLyricsOpen ? Motion.easeStandard : Motion.easeExit
                }
            }

            Column {
                id: onlineLyrCol
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: Theme.spacing.s20
                spacing: Theme.spacing.s12

                Item {
                    width: parent.width
                    height: 28

                    Label {
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Online Lyrics Search")
                        textStyle: Theme.typography.headline
                        color: Theme.darkPalette.labelPrimary
                    }

                    IconButton {
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        width: 26
                        height: 26
                        iconSize: 14
                        iconName: "close"
                        iconColor: Theme.darkPalette.labelSecondary
                        accessibleName: qsTr("Close")
                        onClicked: overlay.onlineLyricsOpen = false
                    }
                }

                // Editable title / artist query bar so messy filenames can be refined immediately
                Row {
                    width: parent.width
                    spacing: Theme.spacing.s8

                    Rectangle {
                        width: Math.floor((parent.width - 78 - 2 * Theme.spacing.s8) * 0.56)
                        height: 32
                        radius: Theme.radius.r8
                        color: Theme.darkPalette.surfaceSunken
                        border.width: 1
                        border.color: onlineLyricsTitleInput.activeFocus ? overlay.stageAccent : Theme.darkPalette.separator

                        TextInput {
                            id: onlineLyricsTitleInput
                            anchors.fill: parent
                            anchors.leftMargin: Theme.spacing.s8
                            anchors.rightMargin: Theme.spacing.s8
                            verticalAlignment: TextInput.AlignVCenter
                            color: Theme.darkPalette.labelPrimary
                            selectionColor: Theme.darkPalette.fillSelected
                            selectedTextColor: Theme.darkPalette.labelPrimary
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.typography.callout.size
                            selectByMouse: true
                            clip: true
                            onAccepted: overlay.runCustomOnlineLyricsSearch()

                            Label {
                                anchors.fill: parent
                                verticalAlignment: Text.AlignVCenter
                                visible: onlineLyricsTitleInput.text.length === 0
                                text: qsTr("Song title")
                                textStyle: Theme.typography.callout
                                color: Theme.darkPalette.labelTertiary
                            }
                        }
                    }

                    Rectangle {
                        width: parent.width - 78 - 2 * Theme.spacing.s8 - Math.floor((parent.width - 78 - 2 * Theme.spacing.s8) * 0.56)
                        height: 32
                        radius: Theme.radius.r8
                        color: Theme.darkPalette.surfaceSunken
                        border.width: 1
                        border.color: onlineLyricsArtistInput.activeFocus ? overlay.stageAccent : Theme.darkPalette.separator

                        TextInput {
                            id: onlineLyricsArtistInput
                            anchors.fill: parent
                            anchors.leftMargin: Theme.spacing.s8
                            anchors.rightMargin: Theme.spacing.s8
                            verticalAlignment: TextInput.AlignVCenter
                            color: Theme.darkPalette.labelPrimary
                            selectionColor: Theme.darkPalette.fillSelected
                            selectedTextColor: Theme.darkPalette.labelPrimary
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.typography.callout.size
                            selectByMouse: true
                            clip: true
                            onAccepted: overlay.runCustomOnlineLyricsSearch()

                            Label {
                                anchors.fill: parent
                                verticalAlignment: Text.AlignVCenter
                                visible: onlineLyricsArtistInput.text.length === 0
                                text: qsTr("Artist")
                                textStyle: Theme.typography.callout
                                color: Theme.darkPalette.labelTertiary
                            }
                        }
                    }

                    Button {
                        width: 78
                        height: 32
                        variant: "primary"
                        enabled: onlineLyricsTitleInput.text.trim() !== "" || onlineLyricsArtistInput.text.trim() !== ""
                        text: OnlineEnrichmentClient.lyricsSearching ? qsTr("…") : qsTr("Search")
                        onClicked: overlay.runCustomOnlineLyricsSearch()
                    }
                }

                // User-selectable source chips (LRCLIB built-in open API + installed third-party plugins)
                Row {
                    width: parent.width
                    spacing: Theme.spacing.s8

                    Label {
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Sources:")
                        textStyle: Theme.typography.caption
                        color: Theme.darkPalette.labelTertiary
                    }

                    Rectangle {
                        height: 24
                        width: lrclibChipRow.implicitWidth + Theme.spacing.s16
                        radius: 12
                        color: AppSettings.onlineSourceLrclib
                            ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.24)
                            : Theme.darkPalette.surfaceSunken
                        border.width: AppSettings.onlineSourceLrclib ? 1 : 0
                        border.color: Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.48)

                        Row {
                            id: lrclibChipRow
                            anchors.centerIn: parent
                            spacing: Theme.spacing.s4

                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("LRCLIB")
                                textStyle: Theme.typography.captionStrong
                                color: AppSettings.onlineSourceLrclib ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                            }
                            Icon {
                                anchors.verticalCenter: parent.verticalCenter
                                visible: AppSettings.onlineSourceLrclib
                                name: "check"
                                size: 12
                                color: overlay.stageAccent
                            }
                        }
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                AppSettings.onlineSourceLrclib = !AppSettings.onlineSourceLrclib;
                                overlay.runCustomOnlineLyricsSearch();
                            }
                        }
                    }

                    Rectangle {
                        height: 24
                        width: plugLyrChipRow.implicitWidth + Theme.spacing.s16
                        radius: 12
                        color: AppSettings.onlineSourcePlugins
                            ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.24)
                            : Theme.darkPalette.surfaceSunken
                        border.width: AppSettings.onlineSourcePlugins ? 1 : 0
                        border.color: Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.48)

                        Row {
                            id: plugLyrChipRow
                            anchors.centerIn: parent
                            spacing: Theme.spacing.s4

                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Plugins (%1)").arg(PluginManager.enabledCount)
                                textStyle: Theme.typography.captionStrong
                                color: AppSettings.onlineSourcePlugins ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                            }
                            Icon {
                                anchors.verticalCenter: parent.verticalCenter
                                visible: AppSettings.onlineSourcePlugins
                                name: "check"
                                size: 12
                                color: overlay.stageAccent
                            }
                        }
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                AppSettings.onlineSourcePlugins = !AppSettings.onlineSourcePlugins;
                                overlay.runCustomOnlineLyricsSearch();
                            }
                        }
                    }
                }

                Label {
                    visible: OnlineEnrichmentClient.lyricsSearching || OnlineEnrichmentClient.lyricsError !== ""
                    width: parent.width
                    wrapMode: Text.WordWrap
                    elide: Text.ElideNone
                    text: OnlineEnrichmentClient.lyricsSearching
                        ? qsTr("Searching enabled sources…")
                        : OnlineEnrichmentClient.lyricsError
                    textStyle: Theme.typography.callout
                    color: Theme.darkPalette.labelSecondary
                }

                Rectangle {
                    visible: !OnlineEnrichmentClient.lyricsSearching && OnlineEnrichmentClient.lyricsNotice !== ""
                    width: parent.width
                    height: noticeLyrLbl.implicitHeight + Theme.spacing.s12
                    radius: Theme.radius.r8
                    color: Qt.rgba(0.95, 0.68, 0.22, 0.16)
                    border.width: 1
                    border.color: Qt.rgba(0.95, 0.68, 0.22, 0.40)

                    Label {
                        id: noticeLyrLbl
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: Theme.spacing.s8
                        anchors.rightMargin: Theme.spacing.s8
                        wrapMode: Text.WordWrap
                        elide: Text.ElideNone
                        text: OnlineEnrichmentClient.lyricsNotice
                        textStyle: Theme.typography.caption
                        color: "#F5C469"
                    }
                }

                Flickable {
                    visible: OnlineEnrichmentClient.lyricsResults.length > 0
                    width: parent.width
                    height: Math.min(310, onlineCandList.implicitHeight)
                    contentWidth: width
                    contentHeight: onlineCandList.implicitHeight
                    clip: true

                    Column {
                        id: onlineCandList
                        width: parent.width
                        spacing: Theme.spacing.s8

                        Repeater {
                            model: OnlineEnrichmentClient.lyricsResults

                            delegate: Rectangle {
                                id: candCard
                                required property var modelData
                                readonly property bool isLocalHit: String(candCard.modelData.sourceId ?? "") === "local"
                                width: parent.width
                                height: candTextCol.implicitHeight + Theme.spacing.s16
                                radius: Theme.radius.r12
                                color: candArea.containsMouse
                                    ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.22)
                                    : (candCard.isLocalHit ? Qt.rgba(0.24, 0.78, 0.52, 0.12) : Theme.darkPalette.surfaceSunken)
                                border.width: candCard.isLocalHit ? 1 : 0
                                border.color: Qt.rgba(0.37, 0.84, 0.61, 0.38)

                                Column {
                                    id: candTextCol
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    anchors.leftMargin: Theme.spacing.s12
                                    anchors.rightMargin: Theme.spacing.s12
                                    spacing: Theme.spacing.s2

                                    Label {
                                        width: parent.width
                                        text: String(candCard.modelData.title ?? PlaybackController.title)
                                        textStyle: Theme.typography.body
                                        color: Theme.darkPalette.labelPrimary
                                        elide: Text.ElideRight
                                    }
                                    Label {
                                        width: parent.width
                                        text: {
                                            let parts = [];
                                            const a = String(candCard.modelData.artist ?? "");
                                            if (a !== "") parts.push(a);
                                            if (Boolean(candCard.modelData.artistMismatch))
                                                parts.push(qsTr("Different artist"));
                                            const al = String(candCard.modelData.album ?? "");
                                            if (al !== "") parts.push(al);
                                            const src = String(candCard.modelData.source ?? "");
                                            if (src !== "") parts.push(src);
                                            if (candCard.modelData.synced) parts.push(qsTr("Synced"));
                                            else if (candCard.modelData.instrumental) parts.push(qsTr("Instrumental"));
                                            else parts.push(qsTr("Plain"));
                                            const delta = Number(candCard.modelData.durationDeltaSec ?? -1);
                                            if (delta >= 0) parts.push("±" + delta.toFixed(1) + "s");
                                            return parts.join(" · ");
                                        }
                                        textStyle: Theme.typography.captionStrong
                                        color: Boolean(candCard.modelData.artistMismatch)
                                            ? "#F5C469"
                                            : (candCard.isLocalHit
                                                ? "#5FD69B"
                                                : (candCard.modelData.synced ? overlay.stageAccent : Theme.darkPalette.labelSecondary))
                                        elide: Text.ElideRight
                                    }
                                    Label {
                                        visible: String(candCard.modelData.preview ?? "") !== ""
                                        width: parent.width
                                        wrapMode: Text.WordWrap
                                        maximumLineCount: 2
                                        text: String(candCard.modelData.preview ?? "")
                                        textStyle: Theme.typography.caption
                                        color: Theme.darkPalette.labelTertiary
                                        elide: Text.ElideRight
                                    }
                                }

                                MouseArea {
                                    id: candArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        const text = String(candCard.modelData.lyrics ?? "");
                                        if (text !== "" && LyricsModel.saveAndBindLyricsText(text)) {
                                            overlay.onlineLyricsOpen = false;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        // Immersive full-stage Beat Orb (osu! main-menu-inspired giant pulsing orb over fluid/video backdrop)
        Spring {
            id: orbStagePop
            spec: Motion.smooth
            target: overlay.orbStageMode ? 1 : 0
        }

        Item {
            id: orbStage
            anchors.fill: parent
            z: 2
            opacity: overlay.orbStageMode ? 1.0 : 0.0
            visible: opacity > 0.01
            enabled: overlay.orbStageMode
            transformOrigin: Item.Center
            scale: Motion.reduceMotion ? 1.0 : (0.90 + orbStagePop.value * 0.10)

            readonly property bool orbitalLyricsActive: overlay.orbStageMode
                && AppSettings.orbOrbitalLyrics && !Motion.reduceMotion
                && overlay.hasLyrics && LyricsModel.synced && AppSettings.nowPlayingLyricsOpen
            // Compensate for the 3D orbital cylinder's 180-deg spring travel time (~0.30 s beyond
            // LyricsModel's 0.12 s 2D lead at omega=6.2) so each incoming lyric clears the Beat Orb's
            // silhouette and arrives in crisp front-stage reading position right on the vocal downbeat.
            // Uses cinemaSubtitle's base line duration (strict DAG, zero binding loop) and scales
            // with playback speed since the spring runs in wall-clock seconds.
            readonly property real orbitalExtraLeadSec: {
                if (!orbitalLyricsActive || (!PlaybackController.playing && stage.smoothPosition < 0.05))
                    return 0.0;
                const rate = Math.max(0.25, PlaybackController.speed);
                let baseDur = 3.0;
                if (cinemaSubtitle.activeLineIdx >= 0) {
                    const s0 = Number(cinemaSubtitle.activeLine.startSeconds ?? 0);
                    let s1 = Number(cinemaSubtitle.activeLine.endSeconds ?? 0);
                    if (s1 <= s0 + 0.05 && cinemaSubtitle.activeLineIdx + 1 < LyricsModel.count)
                        s1 = Number(LyricsModel.lineAt(cinemaSubtitle.activeLineIdx + 1).startSeconds ?? 0);
                    if (s1 > s0 + 0.05)
                        baseDur = Math.max(0.20, (s1 - s0) / rate);
                }
                const urgency = Math.max(0.0, Math.min(1.0, (0.65 - baseDur) / 0.35));
                return 0.30 * (1.0 - urgency * 0.52) * rate;
            }
            readonly property int orbitalLineIdx: orbitalLyricsActive
                ? LyricsModel.lineIndexAt(stage.smoothPosition + orbitalExtraLeadSec)
                : cinemaSubtitle.activeLineIdx
            readonly property var orbitalLine: orbitalLineIdx >= 0 ? LyricsModel.lineAt(orbitalLineIdx) : ({})
            readonly property string orbitalPrimaryText: String(orbitalLine.text ?? "")
            readonly property string orbitalTransText: AppSettings.showLyricsTranslation ? String(orbitalLine.translation ?? "") : ""
            readonly property string orbitalRomajiText: AppSettings.showRomajiLyrics ? String(orbitalLine.romaji ?? "") : ""
            readonly property bool currentIsVocal: orbitalLineIdx >= 0
                && orbitalPrimaryText !== "" && !Boolean(orbitalLine.isInterlude)
            readonly property int upcomingLineIdx: {
                if (!overlay.immersiveStage || !overlay.hasLyrics || !LyricsModel.synced || LyricsModel.count <= 0)
                    return -1;
                const startRow = orbitalLineIdx >= 0 ? (orbitalLineIdx + 1) : 0;
                for (let r = startRow; r < LyricsModel.count && r < startRow + 6; ++r) {
                    const rowData = LyricsModel.lineAt(r);
                    if (!Boolean(rowData.isInterlude) && String(rowData.text ?? "").trim() !== "")
                        return r;
                }
                return -1;
            }
            readonly property var upcomingLine: upcomingLineIdx >= 0 ? LyricsModel.lineAt(upcomingLineIdx) : ({})

            Behavior on opacity {
                NumberAnimation {
                    duration: Motion.reduceMotion ? 0 : Motion.durationMedium
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: Motion.easeStandard
                }
            }

            MouseArea {
                anchors.fill: parent
                z: 11
                visible: overlay.chartPickerOpen
                onClicked: overlay.chartPickerOpen = false
            }

            // Left-side translucent scrolling rhythm-game Chart Note Highway (osu!/lazer/Malody/Quaver/SM)
            Item {
                id: orbChartLaneHost
                z: overlay.chartPickerOpen ? 12 : 1
                readonly property real maxAvailW: Math.max(0, orbStage.width * 0.5 - giantBeatOrb.width * 0.52 - 56)
                readonly property bool shown: AppSettings.orbShowChartNotes && orbChartNotes.hasNotes
                    && maxAvailW >= 120 && !Motion.reduceMotion
                opacity: shown ? 1.0 : 0.0
                visible: opacity > 0.01
                anchors.left: parent.left
                anchors.leftMargin: Theme.spacing.s32
                anchors.top: parent.top
                anchors.topMargin: 74
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 108
                width: Math.min(maxAvailW, Math.max(172, Math.min(280, orbChartNotes.laneCount * 46)))

                Behavior on opacity {
                    NumberAnimation {
                        duration: Motion.reduceMotion ? 0 : Motion.durationMedium
                        easing.type: Easing.BezierSpline
                        easing.bezierCurve: Motion.easeStandard
                    }
                }

                ChartNotesItem {
                    id: orbChartNotes
                    anchors.fill: parent
                    active: overlay.visible && overlay.orbStageMode && AppSettings.orbShowChartNotes && !Motion.reduceMotion
                    audioPath: (overlay.orbStageMode && AppSettings.orbShowChartNotes) ? PlaybackController.currentPath : ""
                    companionAudioPath: (overlay.orbStageMode && AppSettings.orbShowChartNotes) ? PlaybackController.companionAudioPath : ""
                    companionOffsetMs: PlaybackController.companionChartOffsetMs
                    trackPositionMs: stage.smoothPosition * 1000.0
                    playbackRate: PlaybackController.speed
                    scrollSpeed: AppSettings.orbChartScrollSpeed
                    visualOpacity: AppSettings.orbChartOpacity
                    accentColor: overlay.stageAccent
                    playing: PlaybackController.playing
                    kiai: PlaybackController.kiaiActive
                }

                // Sleek translucent difficulty selector pill under the chart highway
                Rectangle {
                    id: chartDiffPill
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: -28
                    height: 24
                    width: Math.min(parent.width + 36, chartDiffRow.implicitWidth + Theme.spacing.s12)
                    radius: Theme.radius.r12
                    opacity: (orbChartNotes.chartCount > 1 && (chartDiffHover.hovered || overlay.chartPickerOpen))
                        ? 0.96 : Math.max(0.45, AppSettings.orbChartOpacity * 0.85)
                    color: overlay.chartPickerOpen
                        ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.24)
                        : Qt.rgba(0.08, 0.09, 0.13, orbChartNotes.chartCount > 1 ? 0.62 : 0.36)
                    border.width: orbChartNotes.chartCount > 1 ? 1 : 0
                    border.color: overlay.chartPickerOpen
                        ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.60)
                        : Qt.rgba(1, 1, 1, 0.14)

                    HoverHandler {
                        id: chartDiffHover
                    }

                    Row {
                        id: chartDiffRow
                        anchors.centerIn: parent
                        spacing: Theme.spacing.s4

                        Item {
                            visible: orbChartNotes.chartCount > 1
                            width: 18
                            height: 20
                            Label {
                                anchors.centerIn: parent
                                text: "‹"
                                textStyle: Theme.typography.captionStrong
                                color: prevChartArea.containsMouse ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                            }
                            MouseArea {
                                id: prevChartArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: orbChartNotes.cycleChart(-1)
                            }
                        }

                        Item {
                            width: Math.min(orbChartLaneHost.width - (orbChartNotes.chartCount > 1 ? 26 : 0),
                                            chartDiffText.implicitWidth)
                            height: 20
                            Label {
                                id: chartDiffText
                                anchors.verticalCenter: parent.verticalCenter
                                width: parent.width
                                horizontalAlignment: Text.AlignHCenter
                                text: {
                                    const base = orbChartNotes.modeLabel
                                        + (orbChartNotes.difficultyName !== "" ? (" · " + orbChartNotes.difficultyName) : "");
                                    if (orbChartNotes.chartCount > 1) {
                                        // "▼", not "▾": no UI face has "▾" (DESIGN_SYSTEM §3.1).
                                        return base + " (" + (orbChartNotes.selectedChartIndex + 1) + "/" + orbChartNotes.chartCount + ") ▼";
                                    }
                                    return base + " · " + Math.round(AppSettings.orbChartScrollSpeed);
                                }
                                textStyle: Theme.typography.caption
                                color: overlay.chartPickerOpen ? overlay.stageAccent : Theme.darkPalette.labelPrimary
                                elide: Text.ElideRight
                            }
                            MouseArea {
                                anchors.fill: parent
                                enabled: orbChartNotes.chartCount > 1
                                cursorShape: orbChartNotes.chartCount > 1 ? Qt.PointingHandCursor : Qt.ArrowCursor
                                onClicked: overlay.chartPickerOpen = !overlay.chartPickerOpen
                            }
                        }

                        Item {
                            visible: orbChartNotes.chartCount > 1
                            width: 18
                            height: 20
                            Label {
                                anchors.centerIn: parent
                                text: "›"
                                textStyle: Theme.typography.captionStrong
                                color: nextChartArea.containsMouse ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                            }
                            MouseArea {
                                id: nextChartArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: orbChartNotes.cycleChart(1)
                            }
                        }
                    }
                }

                // Compact floating chart difficulty picker list above the pill
                Rectangle {
                    id: chartPickerCard
                    readonly property bool shown: overlay.chartPickerOpen && orbChartNotes.chartCount > 1
                    opacity: shown ? 1.0 : 0.0
                    visible: opacity > 0.01
                    enabled: shown
                    anchors.left: parent.left
                    anchors.bottom: chartDiffPill.top
                    anchors.bottomMargin: Theme.spacing.s8
                    width: Math.max(parent.width + 24, 224)
                    height: Math.min(260, chartPickerList.implicitHeight + Theme.spacing.s16)
                    radius: Theme.radius.r12
                    color: Qt.rgba(0.08, 0.09, 0.13, 0.94)
                    border.width: 1
                    border.color: Theme.darkPalette.separator
                    transformOrigin: Item.BottomLeft
                    scale: Motion.reduceMotion ? 1.0 : (0.94 + 0.06 * chartPickerPop.value)
                    transform: Translate { y: Motion.reduceMotion ? 0 : (1.0 - chartPickerPop.value) * 8 }

                    Spring {
                        id: chartPickerPop
                        spec: Motion.snappy
                        target: chartPickerCard.shown ? 1 : 0
                    }

                    Behavior on opacity {
                        NumberAnimation {
                            duration: Motion.reduceMotion ? 0 : (chartPickerCard.shown ? Motion.durationShort : Motion.durationMicro)
                            easing.type: Easing.BezierSpline
                            easing.bezierCurve: chartPickerCard.shown ? Motion.easeStandard : Motion.easeExit
                        }
                    }

                    Flickable {
                        anchors.fill: parent
                        anchors.margins: Theme.spacing.s8
                        contentWidth: width
                        contentHeight: chartPickerList.implicitHeight
                        clip: true

                        Column {
                            id: chartPickerList
                            width: parent.width
                            spacing: Theme.spacing.s4

                            Repeater {
                                model: orbChartNotes.availableCharts

                                delegate: Rectangle {
                                    id: chartRow
                                    required property int index
                                    required property var modelData
                                    readonly property bool active: orbChartNotes.selectedChartIndex === chartRow.index
                                    width: parent.width
                                    height: 30
                                    radius: Theme.radius.r8
                                    color: chartRow.active
                                        ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.24)
                                        : chartRowArea.containsMouse ? Theme.darkPalette.fillHover : "transparent"
                                    border.width: chartRow.active ? 1 : 0
                                    border.color: Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.45)

                                    Label {
                                        anchors.left: parent.left
                                        anchors.leftMargin: Theme.spacing.s8
                                        anchors.right: chartRowCount.left
                                        anchors.rightMargin: Theme.spacing.s8
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: String(chartRow.modelData.label ?? "")
                                        textStyle: chartRow.active ? Theme.typography.captionStrong : Theme.typography.caption
                                        color: chartRow.active ? overlay.stageAccent : Theme.darkPalette.labelPrimary
                                        elide: Text.ElideRight
                                    }

                                    Label {
                                        id: chartRowCount
                                        anchors.right: parent.right
                                        anchors.rightMargin: Theme.spacing.s8
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: String(chartRow.modelData.noteCount ?? 0)
                                        textStyle: Theme.typography.caption
                                        tabularNumbers: true
                                        color: Theme.darkPalette.labelTertiary
                                    }

                                    MouseArea {
                                        id: chartRowArea
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: {
                                            orbChartNotes.selectedChartIndex = chartRow.index;
                                            overlay.chartPickerOpen = false;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // Back hemisphere (behind giantBeatOrb): holds next lyric line with optical DoF bokeh,
            // and drives the shared continuous rightward 3D planetary carousel.
            OrbitalLyricsRing {
                id: orbitalLyricsBack
                anchors.fill: parent
                z: 1
                frontPass: false
                active: overlay.visible && orbStage.orbitalLyricsActive
                currentLineIndex: orbStage.currentIsVocal ? orbStage.orbitalLineIdx : -1
                currentText: orbStage.currentIsVocal ? orbStage.orbitalPrimaryText : ""
                currentTrans: {
                    if (!orbStage.currentIsVocal)
                        return "";
                    const r = orbStage.orbitalRomajiText;
                    const t = orbStage.orbitalTransText;
                    if (r !== "" && t !== "")
                        return r + "  ·  " + t;
                    return r !== "" ? r : t;
                }
                currentFontFamily: String(orbStage.orbitalLine.textFont ?? Theme.fontFamily)
                currentTransFontFamily: String(orbStage.orbitalLine.translationFont ?? Theme.fontFamily)
                currentLineStartSec: orbStage.currentIsVocal ? Number(orbStage.orbitalLine.startSeconds ?? 0) : 0
                currentLineEndSec: orbStage.currentIsVocal ? Number(orbStage.orbitalLine.endSeconds ?? 0) : 0
                wordSynced: LyricsModel.wordSynced
                nextLineIndex: orbStage.upcomingLineIdx
                nextText: orbStage.upcomingLineIdx >= 0 ? String(orbStage.upcomingLine.text ?? "") : ""
                nextTrans: {
                    if (orbStage.upcomingLineIdx < 0)
                        return "";
                    const r = AppSettings.showRomajiLyrics ? String(orbStage.upcomingLine.romaji ?? "") : "";
                    const t = AppSettings.showLyricsTranslation ? String(orbStage.upcomingLine.translation ?? "") : "";
                    if (r !== "" && t !== "")
                        return r + "  ·  " + t;
                    return r !== "" ? r : t;
                }
                nextFontFamily: String(orbStage.upcomingLine.textFont ?? Theme.fontFamily)
                nextTransFontFamily: String(orbStage.upcomingLine.translationFont ?? Theme.fontFamily)
                nextLineStartSec: orbStage.upcomingLineIdx >= 0 ? Number(orbStage.upcomingLine.startSeconds ?? 0) : 0
                lyricPositionSec: stage.smoothPosition + LyricsModel.offsetMs / 1000.0
                orbVisualDiameter: giantBeatOrb.orbDiameter
                accentColor: overlay.stageAccent
                beatPulse: giantBeatOrb.beatGlow
                playbackRate: PlaybackController.speed
                playing: PlaybackController.playing
                glideDirection: AppSettings.orbLyricsDirection
                driftSpeed: AppSettings.orbLyricsDriftSpeed
                orbitRadiusFactor: AppSettings.orbLyricsRadius
                textScale: AppSettings.orbLyricsFontScale
                pitchDeg: AppSettings.orbLyricsPitch
                rollDeg: AppSettings.orbLyricsRoll
                floatAmplitude: AppSettings.orbLyricsFloat
                frontOpacity: AppSettings.orbLyricsOpacity
                backOpacity: AppSettings.orbLyricsBackOpacity
                glowStrength: AppSettings.orbLyricsGlow
                showRails: AppSettings.orbLyricsShowRails
            }

            BeatOrb {
                id: giantBeatOrb
                z: 2
                readonly property real baseStageSize: Math.max(260, Math.min(parent.width - 2 * Theme.spacing.s48, parent.height - 150, 620))
                readonly property real maxStageBound: Math.max(260, Math.min(parent.width - 2 * Theme.spacing.s20, parent.height - 76))
                anchors.centerIn: parent
                anchors.verticalCenterOffset: (!orbStage.orbitalLyricsActive && cinemaSubtitle.shown) ? -28 : 0
                width: Math.round(Math.max(190, Math.min(maxStageBound, baseStageSize * AppSettings.orbStageScale)))
                height: width
                active: overlay.visible && overlay.orbStageMode
                source: PlaybackController.artwork
                trackPositionMs: stage.smoothPosition * 1000.0
                timingPoints: PlaybackController.beatTimingPoints
                playbackRate: PlaybackController.speed
                bands: PlaybackController.spectrum
                peakLevel: Math.max(PlaybackController.meterLeftPeak, PlaybackController.meterRightPeak)
                rmsLevel: (PlaybackController.meterLeftRms + PlaybackController.meterRightRms) * 0.5
                accentColor: overlay.stageAccent
                playing: PlaybackController.playing
                kiaiBoost: PlaybackController.kiaiActive
                stageMode: true
                spectrumScale: AppSettings.orbSpectrumScale
                beatIntensity: AppSettings.orbBeatIntensity
                beatSync: AppSettings.orbBeatSync
                rotationSpeed: 1.0
                outerRotationSpeed: AppSettings.orbOuterRingSpeed
                outerRotationDirection: AppSettings.orbOuterRingDirection
                innerRotationSpeed: AppSettings.orbInnerRingSpeed
                innerRotationDirection: AppSettings.orbInnerRingDirection
                coverRotationSpeed: AppSettings.orbCoverRotationSpeed
                coverRotationDirection: AppSettings.orbCoverRotationDirection
                colorSaturation: AppSettings.visualSaturation
                barCount: AppSettings.orbBarCount
                beatOffsetMs: AppSettings.beatVisualOffsetMs
                arcsEnabled: AppSettings.orbShowArcs
                peaksEnabled: AppSettings.orbShowPeaks
                particlesEnabled: AppSettings.orbShowParticles
                rippleEnabled: AppSettings.orbShowRipple
                onClicked: {
                    if (PlaybackController.hasTrack)
                        PlaybackController.togglePlay();
                }

                Behavior on width {
                    NumberAnimation {
                        duration: Motion.reduceMotion ? 0 : Motion.durationMicro
                        easing.type: Easing.BezierSpline
                        easing.bezierCurve: Motion.easeStandard
                    }
                }

                Behavior on anchors.verticalCenterOffset {
                    NumberAnimation {
                        duration: Motion.reduceMotion ? 0 : Motion.durationMedium
                        easing.type: Easing.BezierSpline
                        easing.bezierCurve: Motion.easeStandard
                    }
                }
            }

            // Front hemisphere (in front of giantBeatOrb): mirrors orbitalLyricsBack in pixel-locked 3D.
            OrbitalLyricsRing {
                id: orbitalLyricsFront
                anchors.fill: parent
                z: 3
                frontPass: true
                hostRing: orbitalLyricsBack
                active: overlay.visible && orbStage.orbitalLyricsActive
                orbVisualDiameter: giantBeatOrb.orbDiameter
                accentColor: overlay.stageAccent
                beatPulse: giantBeatOrb.beatGlow
            }
        }

        // Clean movie-style 1-line synced lyric subtitle in Cinema Mode or when 3D Orbital Lyrics is off
        Item {
            id: cinemaSubtitle
            readonly property int activeLineIdx: (overlay.immersiveStage && overlay.hasLyrics
                && LyricsModel.synced && AppSettings.nowPlayingLyricsOpen)
                ? LyricsModel.lineIndexAt(stage.smoothPosition) : -1
            readonly property var activeLine: activeLineIdx >= 0 ? LyricsModel.lineAt(activeLineIdx) : ({})
            readonly property string primaryText: String(activeLine.text ?? "")
            readonly property string transText: AppSettings.showLyricsTranslation ? String(activeLine.translation ?? "") : ""
            readonly property string romajiText: AppSettings.showRomajiLyrics ? String(activeLine.romaji ?? "") : ""
            readonly property var romajiSegments: (AppSettings.showRomajiLyrics && AppSettings.romajiAligned && activeLine.romajiSegments)
                ? activeLine.romajiSegments : []
            readonly property bool useAlignedCinemaRuby: romajiSegments.length > 0

            readonly property bool hasActiveLine: overlay.immersiveStage && primaryText !== ""
                && !Boolean(activeLine.isInterlude) && !orbitalLyricsBack.currentLineExpired
            readonly property bool shown: hasActiveLine && !orbStage.orbitalLyricsActive

            opacity: shown ? 1.0 : 0.0
            visible: opacity > 0.01
            z: 4
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.leftMargin: Theme.spacing.s48
            anchors.rightMargin: Theme.spacing.s48
            anchors.bottom: parent.bottom
            anchors.bottomMargin: overlay.chromeVisible ? 114 : Theme.spacing.s32
            height: cinemaSubCol.implicitHeight
            transform: Translate { y: Motion.reduceMotion ? 0 : (1.0 - cinemaSubtitle.opacity) * 6 }

            Behavior on opacity {
                NumberAnimation {
                    duration: Motion.reduceMotion ? 0 : Motion.durationMedium
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: Motion.easeStandard
                }
            }

            Behavior on anchors.bottomMargin {
                NumberAnimation { duration: Motion.reduceMotion ? 0 : Motion.durationMedium; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
            }

            Column {
                id: cinemaSubCol
                width: parent.width
                spacing: Theme.spacing.s4

                Item {
                    visible: cinemaSubtitle.useAlignedCinemaRuby
                    width: parent.width
                    height: cinemaRubyRow.implicitHeight

                    Flow {
                        id: cinemaRubyRow
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: Math.min(parent.width, implicitWidth)
                        spacing: 6

                        Repeater {
                            model: cinemaSubtitle.useAlignedCinemaRuby ? cinemaSubtitle.romajiSegments : []

                            delegate: Column {
                                id: cRuby
                                required property var modelData
                                readonly property string segText: String(cRuby.modelData.text ?? "")
                                readonly property string segRomaji: String(cRuby.modelData.romaji ?? "")
                                width: Math.min(cinemaSubCol.width, Math.max(cRubyTop.implicitWidth, cRubyBot.implicitWidth))
                                spacing: 1

                                Text {
                                    id: cRubyTop
                                    width: parent.width
                                    horizontalAlignment: Text.AlignHCenter
                                    wrapMode: Text.Wrap
                                    text: cRuby.segRomaji !== "" ? cRuby.segRomaji : " "
                                    font.family: Theme.fontFamily
                                    font.pixelSize: 12
                                    font.weight: Font.Medium
                                    font.letterSpacing: 0.25
                                    color: Qt.rgba(1, 1, 1, cRuby.segRomaji !== "" ? 0.84 : 0.0)
                                }
                                Text {
                                    id: cRubyBot
                                    width: parent.width
                                    horizontalAlignment: Text.AlignHCenter
                                    wrapMode: Text.Wrap
                                    text: cRuby.segText
                                    font.family: String(cinemaSubtitle.activeLine.textFont ?? Theme.fontFamily)
                                    font.pixelSize: 22
                                    font.weight: Font.DemiBold
                                    color: "#FFFFFF"
                                }
                            }
                        }
                    }
                }

                Item {
                    visible: !cinemaSubtitle.useAlignedCinemaRuby && cinemaSubtitle.romajiText !== ""
                    width: parent.width
                    height: subRomajiText.implicitHeight

                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.horizontalCenterOffset: 1
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.verticalCenterOffset: 1
                        width: parent.width
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        text: cinemaSubtitle.romajiText
                        font.family: Theme.fontFamily
                        font.pixelSize: 13
                        font.weight: Font.Medium
                        font.letterSpacing: 0.3
                        color: Qt.rgba(0, 0, 0, 0.80)
                    }
                    Text {
                        id: subRomajiText
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        text: cinemaSubtitle.romajiText
                        font.family: Theme.fontFamily
                        font.pixelSize: 13
                        font.weight: Font.Medium
                        font.letterSpacing: 0.3
                        color: Qt.rgba(1, 1, 1, 0.82)
                    }
                }

                Item {
                    visible: !cinemaSubtitle.useAlignedCinemaRuby
                    width: parent.width
                    height: subPrimaryText.implicitHeight

                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.horizontalCenterOffset: 1
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.verticalCenterOffset: 2
                        width: parent.width
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        text: cinemaSubtitle.primaryText
                        font.family: String(cinemaSubtitle.activeLine.textFont ?? Theme.fontFamily)
                        font.pixelSize: 22
                        font.weight: Font.DemiBold
                        color: Qt.rgba(0, 0, 0, 0.82)
                    }
                    Text {
                        id: subPrimaryText
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        text: cinemaSubtitle.primaryText
                        font.family: String(cinemaSubtitle.activeLine.textFont ?? Theme.fontFamily)
                        font.pixelSize: 22
                        font.weight: Font.DemiBold
                        color: "#FFFFFF"
                    }
                }

                Item {
                    visible: cinemaSubtitle.transText !== ""
                    width: parent.width
                    height: subTransText.implicitHeight

                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.horizontalCenterOffset: 1
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.verticalCenterOffset: 1
                        width: parent.width
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        text: cinemaSubtitle.transText
                        font.family: String(cinemaSubtitle.activeLine.translationFont ?? Theme.fontFamily)
                        font.pixelSize: 15
                        font.weight: Font.Medium
                        color: Qt.rgba(0, 0, 0, 0.80)
                    }
                    Text {
                        id: subTransText
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        text: cinemaSubtitle.transText
                        font.family: String(cinemaSubtitle.activeLine.translationFont ?? Theme.fontFamily)
                        font.pixelSize: 15
                        font.weight: Font.Medium
                        color: Qt.rgba(1, 1, 1, 0.86)
                    }
                }
            }
        }

        // Luxury floating Liquid-Glass Audio Capsule Dock for ALL immersive stage modes
        // (Beat Orb Stage + Storyboard + Video Cinema — replaces the old video-player bottom banner
        // with a compact Hi-Fi micro-waveform island and quick Love / Add-to-Playlist controls).
        Item {
            id: orbCapsuleDock
            z: 5
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: Theme.spacing.s20
            width: Math.min(640, Math.max(340, parent.width - 2 * Theme.spacing.s24))
            height: 78
            opacity: (overlay.immersiveStage && overlay.chromeVisible) ? 1.0 : 0.0
            visible: overlay.immersiveStage && opacity > 0.01
            enabled: overlay.immersiveStage && overlay.chromeVisible
            scale: Motion.reduceMotion ? 1.0 : (0.96 + opacity * 0.04)
            transform: Translate { y: Motion.reduceMotion ? 0 : (1.0 - orbCapsuleDock.opacity) * 18 }

            Behavior on opacity {
                NumberAnimation {
                    duration: Motion.reduceMotion ? 0 : Motion.durationMedium
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: Motion.easeStandard
                }
            }

            // Soft ambient glow halo hugging the liquid-glass capsule seamlessly
            Rectangle {
                anchors.fill: parent
                anchors.margins: -1
                radius: 27
                color: "transparent"
                border.width: 1
                border.color: Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.22)
            }

            // Smoked translucent liquid-glass pill body
            Rectangle {
                id: orbDockGlass
                anchors.fill: parent
                radius: 26
                clip: true
                color: Qt.rgba(12 / 255, 14 / 255, 22 / 255, 0.62)
                border.width: 1
                border.color: Qt.rgba(1, 1, 1, 0.15)

                // Subtle accent sheen across the liquid glass (rounded to match pill silhouette!)
                Rectangle {
                    anchors.fill: parent
                    radius: parent.radius
                    gradient: Gradient {
                        orientation: Gradient.Horizontal
                        GradientStop { position: 0.0; color: Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.10) }
                        GradientStop { position: 0.5; color: Qt.rgba(1, 1, 1, 0.04) }
                        GradientStop { position: 1.0; color: Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.08) }
                    }
                }

                // Whisper-thin top specular light-catch hairline
                Rectangle {
                    anchors.top: parent.top
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.leftMargin: 24
                    anchors.rightMargin: 24
                    anchors.topMargin: 1
                    height: 1
                    gradient: Gradient {
                        orientation: Gradient.Horizontal
                        GradientStop { position: 0.0; color: "transparent" }
                        GradientStop { position: 0.5; color: Qt.rgba(1, 1, 1, 0.28) }
                        GradientStop { position: 1.0; color: "transparent" }
                    }
                }
            }

            // Keep HUD awake while hovering anywhere on the capsule
            MouseArea {
                anchors.fill: parent
                hoverEnabled: true
                acceptedButtons: Qt.NoButton
                onPositionChanged: {
                    overlay.chromeVisible = true;
                    chromeIdleTimer.restart();
                }
            }

            Column {
                anchors.fill: parent
                anchors.leftMargin: Theme.spacing.s20
                anchors.rightMargin: Theme.spacing.s20
                anchors.topMargin: Theme.spacing.s8
                anchors.bottomMargin: Theme.spacing.s8
                spacing: Theme.spacing.s4

                // Upper row: compact track identity | tactile glass jewel transport | tabular time + fullscreen
                Item {
                    width: parent.width
                    height: 36

                    // Left: crisp 2-line track title & artist
                    Column {
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        width: Math.max(80, (parent.width - orbTransportRow.width) * 0.5 - Theme.spacing.s12)
                        spacing: 1
                        opacity: overlay.dockMetaOpacity
                        transform: Translate { y: overlay.dockMetaSlideY }

                        Label {
                            width: parent.width
                            text: PlaybackController.title
                            family: PlaybackController.titleFont
                            textStyle: Theme.typography.captionStrong
                            color: Theme.darkPalette.labelPrimary
                            elide: Text.ElideRight
                        }

                        Row {
                            width: parent.width
                            spacing: Theme.spacing.s4
                            visible: PlaybackController.artist !== "" || overlay.liveBpm > 0.5

                            Label {
                                visible: PlaybackController.artist !== ""
                                width: Math.min(implicitWidth, Math.max(0, parent.width - (orbDockBpmPill.visible ? (orbDockBpmPill.width + Theme.spacing.s4) : 0)))
                                anchors.verticalCenter: parent.verticalCenter
                                text: PlaybackController.artist
                                family: PlaybackController.artistFont
                                textStyle: Theme.typography.caption
                                color: Theme.darkPalette.labelTertiary
                                elide: Text.ElideRight
                            }

                            Rectangle {
                                id: orbDockBpmPill
                                visible: overlay.liveBpm > 0.5
                                anchors.verticalCenter: parent.verticalCenter
                                width: orbDockBpmLbl.implicitWidth + Theme.spacing.s8
                                height: 16
                                radius: height / 2
                                color: orbDockBpmArea.containsMouse
                                    ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.30)
                                    : (PlaybackController.hasManualBeatOverride
                                        ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.22)
                                        : Qt.rgba(1, 1, 1, 0.10))
                                border.width: 1
                                border.color: PlaybackController.hasManualBeatOverride || orbDockBpmArea.containsMouse
                                    ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.52)
                                    : Qt.rgba(1, 1, 1, 0.14)

                                Label {
                                    id: orbDockBpmLbl
                                    anchors.centerIn: parent
                                    text: Math.round(overlay.liveBpm) + " BPM"
                                    textStyle: Theme.typography.micro
                                    tabularNumbers: true
                                    color: PlaybackController.hasManualBeatOverride || orbDockBpmArea.containsMouse
                                        ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                                }

                                MouseArea {
                                    id: orbDockBpmArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: overlay.visualMenuOpen = !overlay.visualMenuOpen
                                }
                            }
                        }
                    }

                    // Center: symmetrical transport controls with glowing Play/Pause jewel
                    Row {
                        id: orbTransportRow
                        anchors.centerIn: parent
                        spacing: Theme.spacing.s8

                        IconButton {
                            anchors.verticalCenter: parent.verticalCenter
                            width: 30
                            height: 30
                            iconName: "previous"
                            iconSize: 16
                            iconColor: Theme.darkPalette.labelPrimary
                            hoverColor: Qt.rgba(1, 1, 1, 0.12)
                            accessibleName: qsTr("Previous")
                            onClicked: PlaybackController.previous()
                        }

                        Rectangle {
                            anchors.verticalCenter: parent.verticalCenter
                            width: 34
                            height: 34
                            radius: 17
                            scale: orbPlayScale.value
                            color: orbPlayArea.pressed
                                ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.45)
                                : orbPlayArea.containsMouse
                                    ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.34)
                                    : Qt.rgba(1, 1, 1, 0.14)
                            border.width: 1
                            border.color: orbPlayArea.containsMouse
                                ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.65)
                                : Qt.rgba(1, 1, 1, 0.22)

                            Spring {
                                id: orbPlayScale
                                spec: Motion.snappy
                                target: orbPlayArea.pressed ? 0.91 : (orbPlayArea.containsMouse ? 1.04 : 1.0)
                            }

                            Behavior on color {
                                ColorAnimation {
                                    duration: Motion.reduceMotion ? 0 : Motion.durationMicro
                                    easing.type: Easing.BezierSpline
                                    easing.bezierCurve: Motion.easeStandard
                                }
                            }
                            Behavior on border.color {
                                ColorAnimation {
                                    duration: Motion.reduceMotion ? 0 : Motion.durationMicro
                                    easing.type: Easing.BezierSpline
                                    easing.bezierCurve: Motion.easeStandard
                                }
                            }

                            Icon {
                                anchors.centerIn: parent
                                anchors.horizontalCenterOffset: PlaybackController.playing ? 0 : 1
                                name: PlaybackController.playing ? "pause" : "play"
                                size: 17
                                color: "#FFFFFF"
                            }

                            MouseArea {
                                id: orbPlayArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: PlaybackController.togglePlay()
                            }
                        }

                        IconButton {
                            anchors.verticalCenter: parent.verticalCenter
                            width: 30
                            height: 30
                            iconName: "next"
                            iconSize: 16
                            iconColor: Theme.darkPalette.labelPrimary
                            hoverColor: Qt.rgba(1, 1, 1, 0.12)
                            accessibleName: qsTr("Next")
                            onClicked: PlaybackController.next()
                        }
                    }

                    // Right: clean tabular time + Love + Add to Playlist + Fullscreen
                    Row {
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s4

                        Row {
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 4

                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: orbWaveScrub.dockLive
                                    ? overlay.formatTime(orbWaveScrub.hovering ? orbWaveScrub.hoverSec : stage.smoothPosition)
                                    : "0:00"
                                textStyle: Theme.typography.captionStrong
                                tabularNumbers: true
                                color: orbWaveScrub.hovering ? overlay.stageAccent : Theme.darkPalette.labelPrimary
                            }

                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: "/ " + overlay.formatTime(PlaybackController.duration)
                                textStyle: Theme.typography.caption
                                tabularNumbers: true
                                color: Theme.darkPalette.labelTertiary
                            }
                        }

                        LoveButton {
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
                            anchors.verticalCenter: parent.verticalCenter
                            width: 28
                            height: 28
                            iconSize: 15
                            enabled: PlaybackController.hasTrack && (useCloudLike || !isEphemeralPath)
                            iconColor: Theme.darkPalette.labelSecondary
                            hoverColor: Qt.rgba(1, 1, 1, 0.12)
                            loved: useCloudLike
                                ? (PluginManager.cloudLikesVersion >= 0 && PluginManager.isCloudTrackLiked(cloudPluginId, cloudTrackId))
                                : (PlaybackController.hasTrack && !isEphemeralPath && UserLibrary.revision >= 0 && UserLibrary.isLoved(PlaybackController.currentPath))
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
                            readonly property bool canAddToPlaylist: PlaybackController.hasTrack
                                && (PluginManager.activeOnlineTrackKey !== ""
                                    || (!PlaybackController.currentPath.startsWith("http://")
                                        && !PlaybackController.currentPath.startsWith("https://")))
                            readonly property bool inAnyPlaylist: canAddToPlaylist
                                && UserLibrary.revision >= 0
                                && UserLibrary.trackPlaylistCount(canonicalPath) > 0
                            anchors.verticalCenter: parent.verticalCenter
                            width: 28
                            height: 28
                            enabled: canAddToPlaylist
                            iconName: "playlist"
                            iconSize: 15
                            iconColor: inAnyPlaylist ? overlay.stageAccent : Theme.darkPalette.labelSecondary
                            hoverColor: Qt.rgba(1, 1, 1, 0.12)
                            accessibleName: qsTr("Add to Playlist")
                            onClicked: overlay.addToPlaylistRequested()
                        }

                        IconButton {
                            anchors.verticalCenter: parent.verticalCenter
                            width: 28
                            height: 28
                            iconName: overlay.fullScreen ? "exitFullscreen" : "fullscreen"
                            iconSize: 15
                            iconColor: Theme.darkPalette.labelSecondary
                            hoverColor: Qt.rgba(1, 1, 1, 0.12)
                            accessibleName: overlay.fullScreen ? qsTr("Exit Full Screen") : qsTr("Full Screen")
                            onClicked: overlay.fullScreenToggled()
                        }
                    }
                }

                // Lower ribbon: Hi-Fi interactive micro-waveform scrubber (56 fine needles + glowing needle playhead)
                Item {
                    id: orbWaveScrub
                    width: parent.width
                    height: 22

                    readonly property bool dockLive: overlay.visible && overlay.immersiveStage && overlay.chromeVisible
                    readonly property real progress: !dockLive ? 0.0
                        : orbScrubArea.pressed ? hoverFrac
                        : (PlaybackController.duration > 0
                            ? Math.max(0.0, Math.min(1.0, stage.smoothPosition / PlaybackController.duration))
                            : 0.0)
                    readonly property bool hasWave: PlaybackController.duration > 0 && PlaybackController.trackWaveform.length > 0
                    readonly property bool hovering: orbScrubArea.containsMouse || orbScrubArea.pressed
                    readonly property real hoverFrac: width > 0 ? Math.max(0.0, Math.min(1.0, orbScrubArea.mouseX / width)) : 0.0
                    readonly property real hoverSec: hoverFrac * Math.max(0.0, PlaybackController.duration)
                    readonly property int needleCount: 56
                    readonly property color previewTint: Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.52)
                    readonly property color unplayedTint: Qt.rgba(1, 1, 1, 0.20)

                    // 56 crisp audio micro-waveform needles downsampled cleanly from 96-bar trackWaveform
                    Row {
                        id: orbWaveRow
                        visible: orbWaveScrub.hasWave
                        anchors.fill: parent
                        spacing: 3

                        Repeater {
                            model: orbWaveScrub.needleCount

                            delegate: Item {
                                id: orbNeedle
                                required property int index
                                readonly property real frac: (index + 0.5) / orbWaveScrub.needleCount
                                readonly property bool played: frac <= orbWaveScrub.progress
                                readonly property bool inPreview: orbWaveScrub.hovering && frac <= orbWaveScrub.hoverFrac
                                readonly property real amp: {
                                    const wf = PlaybackController.trackWaveform;
                                    if (!wf || wf.length === 0)
                                        return 0.25;
                                    const idx = Math.min(wf.length - 1, Math.floor(frac * wf.length));
                                    return Math.max(0.10, Math.min(1.0, Number(wf[idx])));
                                }

                                width: Math.max(2, (orbWaveRow.width - (orbWaveScrub.needleCount - 1) * orbWaveRow.spacing) / orbWaveScrub.needleCount)
                                height: orbWaveRow.height

                                Rectangle {
                                    anchors.centerIn: parent
                                    width: parent.width
                                    height: Math.max(3, Math.round(orbNeedle.height * (0.18 + 0.78 * orbNeedle.amp)))
                                    radius: width / 2
                                    color: orbNeedle.played
                                        ? (Math.abs(orbNeedle.frac - orbWaveScrub.progress) < 0.025 ? "#FFFFFF" : overlay.stageAccent)
                                        : orbNeedle.inPreview
                                            ? orbWaveScrub.previewTint
                                            : orbWaveScrub.unplayedTint
                                    opacity: orbNeedle.played ? 0.95 : 0.85
                                }
                            }
                        }
                    }

                    // Fallback ultra-sleek luminous hairline before waveform extraction finishes
                    Rectangle {
                        visible: !orbWaveScrub.hasWave
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        height: orbWaveScrub.hovering ? 4 : 2
                        radius: height / 2
                        color: Qt.rgba(1, 1, 1, 0.18)

                        Behavior on height {
                            NumberAnimation {
                                duration: Motion.reduceMotion ? 0 : Motion.durationMicro
                                easing.type: Easing.BezierSpline
                                easing.bezierCurve: Motion.easeStandard
                            }
                        }

                        Rectangle {
                            width: parent.width * orbWaveScrub.progress
                            height: parent.height
                            radius: parent.radius
                            color: overlay.stageAccent
                        }
                    }

                    // Subtle Kiai climax bands along the bottom edge of the micro-waveform scrubber
                    Repeater {
                        model: PlaybackController.duration > 0 ? PlaybackController.kiaiIntervals : []

                        delegate: Rectangle {
                            id: orbKiaiBand
                            required property var modelData
                            readonly property real sFrac: Math.max(0, Math.min(1, Number(modelData.start) / Math.max(0.01, PlaybackController.duration)))
                            readonly property real eFrac: Math.max(sFrac, Math.min(1, Number(modelData.end) / Math.max(0.01, PlaybackController.duration)))
                            anchors.bottom: parent.bottom
                            height: 2
                            radius: 1
                            x: sFrac * orbWaveScrub.width
                            width: Math.max(3, (eFrac - sFrac) * orbWaveScrub.width)
                            color: overlay.stageAccent
                            opacity: PlaybackController.kiaiSource === "custom" ? 0.90 : 0.68
                        }
                    }

                    // Live in-progress custom Kiai range preview on the micro-waveform
                    Rectangle {
                        visible: PlaybackController.duration > 0 && PlaybackController.kiaiMarkStart >= 0
                        readonly property real sSec: Math.min(PlaybackController.kiaiMarkStart, stage.smoothPosition)
                        readonly property real eSec: Math.max(PlaybackController.kiaiMarkStart, stage.smoothPosition)
                        readonly property real sFrac: Math.max(0, Math.min(1, sSec / Math.max(0.01, PlaybackController.duration)))
                        readonly property real eFrac: Math.max(sFrac, Math.min(1, eSec / Math.max(0.01, PlaybackController.duration)))
                        anchors.bottom: parent.bottom
                        height: 3
                        radius: 1.5
                        x: sFrac * orbWaveScrub.width
                        width: Math.max(4, (eFrac - sFrac) * orbWaveScrub.width)
                        color: "#FFFFFF"
                        opacity: 0.90
                    }

                    // Glowing playhead cursor needle
                    Rectangle {
                        visible: PlaybackController.duration > 0
                        x: Math.round(orbWaveScrub.width * orbWaveScrub.progress) - 1
                        anchors.verticalCenter: parent.verticalCenter
                        width: 2
                        height: orbWaveScrub.hovering ? 18 : 14
                        radius: 1
                        color: "#FFFFFF"
                        opacity: 0.92

                        Behavior on height {
                            NumberAnimation {
                                duration: Motion.reduceMotion ? 0 : Motion.durationMicro
                                easing.type: Easing.BezierSpline
                                easing.bezierCurve: Motion.easeStandard
                            }
                        }
                    }

                    // Floating liquid-glass hover timestamp pill right above cursor
                    Rectangle {
                        id: orbHoverTimePill
                        readonly property bool shown: orbWaveScrub.hovering && PlaybackController.duration > 0
                        opacity: shown ? 1.0 : 0.0
                        visible: opacity > 0.01
                        x: Math.max(0, Math.min(orbWaveScrub.width - width, orbScrubArea.mouseX - width * 0.5))
                        y: -30
                        width: hoverTimeText.implicitWidth + 14
                        height: 22
                        radius: 11
                        color: Qt.rgba(14 / 255, 16 / 255, 24 / 255, 0.88)
                        border.width: 1
                        border.color: Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.50)
                        transform: Translate { y: Motion.reduceMotion ? 0 : (1.0 - orbHoverTimePill.opacity) * 4 }

                        Behavior on opacity {
                            NumberAnimation {
                                duration: Motion.reduceMotion ? 0 : Motion.durationMicro
                                easing.type: Easing.BezierSpline
                                easing.bezierCurve: Motion.easeStandard
                            }
                        }

                        Label {
                            id: hoverTimeText
                            anchors.centerIn: parent
                            text: overlay.formatTime(orbWaveScrub.hoverSec)
                            textStyle: Theme.typography.captionStrong
                            tabularNumbers: true
                            color: "#FFFFFF"
                        }
                    }

                    MouseArea {
                        id: orbScrubArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        function commitSeekAt(mx: real): void {
                            if (PlaybackController.duration <= 0)
                                return;
                            const frac = Math.max(0.0, Math.min(1.0, mx / Math.max(1, width)));
                            PlaybackController.seek(frac * PlaybackController.duration);
                            overlay.chromeVisible = true;
                            chromeIdleTimer.restart();
                        }
                        onPressed: {
                            overlay.chromeVisible = true;
                            chromeIdleTimer.restart();
                        }
                        onPositionChanged: {
                            if (pressed) {
                                overlay.chromeVisible = true;
                                chromeIdleTimer.restart();
                            }
                        }
                        onReleased: mouse => commitSeekAt(mouse.x)
                    }
                }
            }
        }

        // Opus-exclusive interactive Tap-to-Sync Lyrics Studio
        LyricsStudioPanel {
            anchors.fill: parent
            z: 18
            open: overlay.lyricsStudioOpen
            stageAccent: overlay.stageAccent
            onClosed: overlay.lyricsStudioOpen = false
        }

        // Cloud account action toast inside Now Playing (like / collect feedback)
        Rectangle {
            visible: overlay.open && PluginManager.cloudActionMessage !== ""
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: parent.top
            anchors.topMargin: Theme.spacing.s20
            z: 24
            height: 36
            width: Math.min(parent.width - 48, npCloudToastLbl.implicitWidth + 56)
            radius: 18
            color: Qt.rgba(0.11, 0.11, 0.14, 0.90)
            border.width: 1
            border.color: PluginManager.cloudActionOk
                ? Qt.rgba(overlay.stageAccent.r, overlay.stageAccent.g, overlay.stageAccent.b, 0.55)
                : Qt.rgba(Theme.color.danger.r, Theme.color.danger.g, Theme.color.danger.b, 0.65)

            Label {
                id: npCloudToastLbl
                anchors.left: parent.left
                anchors.leftMargin: Theme.spacing.s16
                anchors.right: npCloudToastClose.left
                anchors.rightMargin: Theme.spacing.s8
                anchors.verticalCenter: parent.verticalCenter
                text: PluginManager.cloudActionMessage
                textStyle: Theme.typography.captionStrong
                color: PluginManager.cloudActionOk ? Theme.darkPalette.labelPrimary : Theme.color.danger
                elide: Text.ElideRight
            }

            IconButton {
                id: npCloudToastClose
                anchors.right: parent.right
                anchors.rightMargin: Theme.spacing.s8
                anchors.verticalCenter: parent.verticalCenter
                visible: !PluginManager.cloudActionRunning
                width: 24
                height: 24
                iconSize: 12
                iconName: "close"
                iconColor: Theme.darkPalette.labelSecondary
                accessibleName: qsTr("Dismiss")
                onClicked: PluginManager.clearCloudActionStatus()
            }
        }

        // Dark-glass Cloud Playlist Picker Modal inside Now Playing
        Rectangle {
            id: npCloudCollectModal
            visible: overlay.open && overlay.cloudCollectOpen
            anchors.fill: parent
            z: 22
            color: Qt.rgba(0, 0, 0, 0.56)

            readonly property string targetPluginId: String(PluginManager.activeOnlineTrack.pluginId ?? "")
            readonly property var targetPlaylists: {
                void PluginManager.accountPlaylists;
                return targetPluginId !== "" ? PluginManager.editableAccountPlaylists(targetPluginId) : [];
            }

            MouseArea {
                anchors.fill: parent
                onClicked: overlay.cloudCollectOpen = false
            }

            Rectangle {
                anchors.centerIn: parent
                width: Math.min(430, parent.width - 48)
                height: Math.min(480, parent.height - 96)
                radius: Theme.radius.r16
                color: Qt.rgba(0.11, 0.11, 0.14, 0.96)
                border.width: 1
                border.color: Qt.rgba(1, 1, 1, 0.14)

                MouseArea { anchors.fill: parent }

                Column {
                    anchors.fill: parent
                    anchors.margins: Theme.spacing.s16
                    spacing: Theme.spacing.s12

                    Item {
                        width: parent.width
                        height: 30

                        Label {
                            anchors.left: parent.left
                            anchors.right: npCollectClose.left
                            anchors.rightMargin: Theme.spacing.s8
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("Add to Cloud Playlist")
                            textStyle: Theme.typography.headline
                            color: Theme.darkPalette.labelPrimary
                            elide: Text.ElideRight
                        }

                        IconButton {
                            id: npCollectClose
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            width: 28
                            height: 28
                            iconSize: 14
                            iconName: "close"
                            iconColor: Theme.darkPalette.labelSecondary
                            accessibleName: qsTr("Close")
                            onClicked: overlay.cloudCollectOpen = false
                        }
                    }

                    Label {
                        width: parent.width
                        text: PlaybackController.title
                            + (PlaybackController.artist !== "" ? (" — " + PlaybackController.artist) : "")
                        textStyle: Theme.typography.caption
                        color: Theme.darkPalette.labelSecondary
                        elide: Text.ElideRight
                    }

                    Label {
                        width: parent.width
                        visible: PluginManager.accountPlaylistsLoading
                        text: qsTr("Loading your cloud playlists…")
                        textStyle: Theme.typography.caption
                        color: Theme.darkPalette.labelTertiary
                    }

                    Label {
                        width: parent.width
                        visible: !PluginManager.accountPlaylistsLoading && npCloudCollectModal.targetPlaylists.length === 0
                        wrapMode: Text.WordWrap
                        text: qsTr("No editable cloud playlists found. Configure your account Cookie in Settings → Plugins.")
                        textStyle: Theme.typography.caption
                        color: Theme.darkPalette.labelTertiary
                    }

                    Flickable {
                        id: npCollectFlick
                        width: parent.width
                        height: Math.max(80, parent.height - 96)
                        contentWidth: width
                        contentHeight: npCollectCol.implicitHeight
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds

                        WheelScroller { flickable: npCollectFlick }

                        Column {
                            id: npCollectCol
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Repeater {
                                model: npCloudCollectModal.targetPlaylists

                                delegate: Rectangle {
                                    id: npCollectRow
                                    required property var modelData
                                    width: parent.width
                                    height: 48
                                    radius: Theme.radius.r10
                                    color: npCollectRowArea.containsMouse
                                        ? Qt.rgba(1, 1, 1, 0.12) : Qt.rgba(1, 1, 1, 0.05)

                                    Artwork {
                                        id: npCollectCov
                                        anchors.left: parent.left
                                        anchors.leftMargin: Theme.spacing.s8
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: 32
                                        height: 32
                                        radius: Theme.radius.r6
                                        source: String(npCollectRow.modelData.coverUrl ?? "")
                                    }

                                    Column {
                                        anchors.left: npCollectCov.right
                                        anchors.leftMargin: Theme.spacing.s12
                                        anchors.right: npCollectFav.visible ? npCollectFav.left : parent.right
                                        anchors.rightMargin: Theme.spacing.s12
                                        anchors.verticalCenter: parent.verticalCenter
                                        spacing: 1

                                        Label {
                                            width: parent.width
                                            text: String(npCollectRow.modelData.name ?? "")
                                            textStyle: Theme.typography.body
                                            color: Theme.darkPalette.labelPrimary
                                            elide: Text.ElideRight
                                        }

                                        Label {
                                            width: parent.width
                                            text: qsTr("%1 tracks").arg(Number(npCollectRow.modelData.trackCount ?? 0))
                                            textStyle: Theme.typography.micro
                                            color: Theme.darkPalette.labelTertiary
                                        }
                                    }

                                    Icon {
                                        id: npCollectFav
                                        visible: Boolean(npCollectRow.modelData.isFavorite)
                                        anchors.right: parent.right
                                        anchors.rightMargin: Theme.spacing.s12
                                        anchors.verticalCenter: parent.verticalCenter
                                        name: "heartFilled"
                                        size: 14
                                        color: Theme.color.danger
                                    }

                                    MouseArea {
                                        id: npCollectRowArea
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: {
                                            overlay.cloudCollectOpen = false;
                                            PluginManager.addTrackToCloudPlaylist(
                                                PluginManager.activeOnlineTrack, npCollectRow.modelData);
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
