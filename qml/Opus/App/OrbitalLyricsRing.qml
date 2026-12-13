// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import Opus.Design

/// Floating 3D translucent orbital lyrics ring wrapping around the fullscreen Beat Orb.
/// Front hemisphere displays the current lyric line while gliding continuously rightward
/// (or leftward / still, configurable); back hemisphere (behind the Beat Orb, with optical
/// depth-of-field blur) pre-stages the next lyric line. On every line change, the cylinder
/// accelerates seamlessly in the same orbital direction by 180 degrees so the next line
/// emerges from behind the Beat Orb while the finished line curves away behind it.
Item {
    id: root

    /// Active lyric state (only read on the primary/back host; front pass mirrors `hostRing`).
    property int currentLineIndex: -1
    property string currentText: ""
    property string currentTrans: ""
    property string currentFontFamily: Theme.fontFamily
    property string currentTransFontFamily: Theme.fontFamily
    property real currentLineStartSec: 0.0
    property real currentLineEndSec: 0.0
    property bool wordSynced: false

    /// Upcoming non-interlude lyric line pre-staged on the back hemisphere (including line 0 during intro!).
    property int nextLineIndex: -1
    property string nextText: ""
    property string nextTrans: ""
    property string nextFontFamily: Theme.fontFamily
    property string nextTransFontFamily: Theme.fontFamily
    property real nextLineStartSec: 0.0

    /// High-frequency lyric-aligned playback position (seconds, including lyric sync offset).
    property real lyricPositionSec: 0.0

    /// Layout & visual synchronization with the centered Beat Orb.
    property real orbVisualDiameter: 360.0
    property color accentColor: Theme.darkPalette.accent
    property real beatPulse: 0.0
    property real playbackRate: 1.0
    property bool playing: false
    property bool active: false

    /// Tunable 3D Orbital Ring parameters (wired from AppSettings on host, mirrored on front pass).
    property int glideDirection: -1         // -1 = Leftward (default, natural reading flow), 0 = Still, 1 = Rightward
    property real driftSpeed: 1.0           // 0.0 .. 2.5 continuous glide span/speed multiplier
    property real orbitRadiusFactor: 2.02   // 1.35 .. 2.80 multiple of Beat Orb radius
    property real textScale: 1.0            // 0.65 .. 1.60 vector text size multiplier
    property real pitchDeg: 8.5             // -35 .. +35 ring pitch angle (degrees)
    property real rollDeg: 0.0              // -35 .. +35 ring roll angle (degrees)
    property real floatAmplitude: 1.0       // 0.0 .. 2.0 zero-gravity pitch/roll sway amplitude
    property real frontOpacity: 0.78        // 0.25 .. 1.00 front hemisphere glass opacity
    property real backOpacity: 0.34         // 0.00 .. 1.00 back hemisphere preview opacity
    property real glowStrength: 1.0         // 0.00 .. 2.00 halo glow & beat shimmer multiplier
    property bool showRails: true           // luminous top/bottom orbital rail hairlines

    /// Pass selection: `false` = back hemisphere (z < orb, host), `true` = front hemisphere (z >= orb, mirror).
    property bool frontPass: false
    /// When acting as the front pass, mirror all animation & texture state from the back host.
    property var hostRing: null
    /// Optional manual override turns (for deterministic screenshot inspection; < 0 disables).
    property real debugOrbitTurns: -1.0

    readonly property bool isHost: hostRing === null

    // Shared GPU texture & animation state read by both passes.
    readonly property alias slotATexture: slotASource
    readonly property alias slotBTexture: slotBSource

    property int activeSlot: 0 // 0 = Slot A in front (slotBaseTurns = 0.25 + k), 1 = Slot B in front (0.75 + k)
    property int lastLineIndex: -999
    property bool initialized: false
    property real slotBaseTurns: 0.25
    property real currentTurns: 0.25
    property real turnVelocity: 0.0
    property real swayTime: 0.0

    // Independent slot content & smooth fade alphas (0..1)
    property string slotAText: ""
    property string slotATrans: ""
    property string slotAFont: Theme.fontFamily
    property string slotATransFont: Theme.fontFamily
    property real slotAlphaA: 0.0
    property real targetAlphaA: 0.0

    property string slotBText: ""
    property string slotBTrans: ""
    property string slotBFont: Theme.fontFamily
    property string slotBTransFont: Theme.fontFamily
    property real slotAlphaB: 0.0
    property real targetAlphaB: 0.0

    // Pending back-slot swap (waits for the old front line to curve behind the orb before crossfading)
    property bool backSwapPending: false
    property int backSwapStage: 0 // 0 = idle, 1 = waiting for spin, 2 = fading back slot out

    // Whole-ring organic entrance/exit presence (0..1).
    // Automatically dissolves the ring once the final vocal line finishes (or during a long
    // unmarked >= 18 s instrumental solo in plain .lrc) so lyrics never hang over an outro.
    readonly property real effectiveVocalEndSec: {
        if (currentLineIndex < 0)
            return 0.0;
        const txt = currentText.trim();
        if (txt === "")
            return 0.0;

        let units = 0.0;
        for (let i = 0; i < txt.length; ++i)
            units += (txt.charCodeAt(i) > 0x2E80) ? 1.0 : 0.35;
        const estDur = Math.max(4.2, Math.min(9.0, 2.5 + units * 0.28));

        // Final lyric line (no upcoming vocal line):
        if (nextLineIndex < 0 || nextText.trim() === "") {
            if (currentLineEndSec > currentLineStartSec + 0.15) {
                if (wordSynced)
                    return currentLineEndSec + 1.4;
                // Plain .lrc caps the final line at start+5s by default, OR uses an explicit
                // trailing blank timestamp when present: allow generous singing time without
                // ever lingering into a 20-60s instrumental outro.
                const hasDefaultTail = Math.abs((currentLineEndSec - currentLineStartSec) - 5.0) < 0.05;
                const endSec = hasDefaultTail
                    ? Math.max(currentLineEndSec, currentLineStartSec + estDur)
                    : currentLineEndSec;
                return endSec + 1.2;
            }
            return currentLineStartSec + estDur + 1.2;
        }

        // Non-final plain .lrc line before an unmarked long instrumental solo (>= 18 s gap where
        // endSeconds was auto-filled to nextLineStartSec): rest cleanly during the solo and wake
        // back up 6.5 s before the next vocal line arrives.
        const gapToNext = nextLineStartSec - currentLineStartSec;
        if (!wordSynced && gapToNext >= 18.0 && Math.abs(currentLineEndSec - nextLineStartSec) < 0.35) {
            const soloHideAt = currentLineStartSec + Math.max(6.0, estDur + 1.6);
            if (soloHideAt < nextLineStartSec - 5.5)
                return soloHideAt;
        }
        return 0.0;
    }
    readonly property bool currentLineExpired: effectiveVocalEndSec > 0.0
        && lyricPositionSec > effectiveVocalEndSec
    readonly property bool hasLiveCurrent: currentText.trim() !== "" && !currentLineExpired
    // During long instrumental intros or mid-song solos (no active vocal line), keep the Beat Orb
    // completely pure and only bloom the ring ~5.5 s before the next vocal line arrives.
    readonly property bool hasUpcomingSoon: nextText.trim() !== ""
        && (hasLiveCurrent || nextLineStartSec <= 0.0 || (nextLineStartSec - lyricPositionSec) <= 5.5)
    readonly property bool wantsVisible: active && (hasLiveCurrent || hasUpcomingSoon)
    property real presence: 0.0

    // Pixel-locked mirrored visual parameters (read from hostRing on front pass)
    readonly property real effRadiusFactor: isHost ? orbitRadiusFactor : Number(hostRing.orbitRadiusFactor)
    readonly property real effPitchDeg: isHost ? pitchDeg : Number(hostRing.pitchDeg)
    readonly property real effRollDeg: isHost ? rollDeg : Number(hostRing.rollDeg)
    readonly property real effFloatAmp: isHost ? floatAmplitude : Number(hostRing.floatAmplitude)
    readonly property real effFrontOpacity: isHost ? frontOpacity : Number(hostRing.frontOpacity)
    readonly property real effBackOpacity: isHost ? backOpacity : Number(hostRing.backOpacity)
    readonly property real effGlowStrength: isHost ? glowStrength : Number(hostRing.glowStrength)
    readonly property bool effShowRails: isHost ? showRails : Boolean(hostRing.showRails)

    // World-space camera & floating equatorial 3D geometry
    readonly property real camDist: 3.25
    readonly property real fovScale: 0.42
    readonly property real aspectRatio: height > 0 ? (width / height) : 1.7777
    readonly property real orbWorldRadius: height > 0
        ? Math.max(0.24, Math.min(0.68, (orbVisualDiameter * 0.5 / (height * 0.5)) * camDist * fovScale))
        : 0.44
    // Clamp below camDist - 1.10 so even max radius never clips the virtual camera.
    readonly property real baseRingRadius: Math.min(2.12, orbWorldRadius * Math.max(1.35, Math.min(2.80, effRadiusFactor)))
    // Gentle inward scale breath on entrance/exit so lyrics bloom organically instead of popping in.
    readonly property real effectivePresence: isHost ? presence : Number(hostRing.presence)
    readonly property real liveRingRadius: baseRingRadius * (0.91 + 0.09 * effectivePresence)
    // Exact 1:1 aspect-ratio half-height for each 2048x320 (6.4:1) hemisphere wrapping pi*R arc length.
    readonly property real ringHalfHeight: (Math.PI * liveRingRadius) / (2.0 * 6.4)

    // Effective real-time duration of the active line (accounts for playbackRate). All normal and
    // upbeat lines (>= 0.65 s) remain 100% untouched at the original floating omega=6.2; only
    // extreme rapid-fire bursts (< 0.65 s, e.g. 0.33-0.59 s countdown chants) gently tighten the
    // spring & back-slot staging so each word still lands dead-front-center with clear dwell time.
    readonly property real activeLineRealDurSec: {
        let effEnd = currentLineEndSec;
        if (effEnd <= currentLineStartSec + 0.05 && nextLineStartSec > currentLineStartSec + 0.05)
            effEnd = nextLineStartSec;
        const rawDur = (effEnd > currentLineStartSec + 0.05) ? (effEnd - currentLineStartSec) : 3.5;
        return Math.max(0.20, rawDur / Math.max(0.25, playbackRate));
    }
    // Strictly 0.0 for every line >= 0.65 s; ramps smoothly to 1.0 at <= 0.30 s.
    readonly property real paceUrgency: Math.max(0.0, Math.min(1.0, (0.65 - activeLineRealDurSec) / 0.35))

    // Floating zero-gravity pitch & roll (centered symmetrically around user-tuned pitchDeg / rollDeg)
    readonly property real liveSwayTime: isHost ? swayTime : Number(hostRing.swayTime)
    readonly property real livePitch: (effPitchDeg * Math.PI / 180.0) + Math.sin(liveSwayTime * 0.42) * 0.045 * effFloatAmp
    readonly property real liveRoll: (effRollDeg * Math.PI / 180.0) + Math.sin(liveSwayTime * 0.31) * 0.024 * effFloatAmp
    readonly property real liveOrbitPhase: {
        if (debugOrbitTurns >= 0.0)
            return debugOrbitTurns;
        return isHost ? currentTurns : Number(hostRing.currentTurns);
    }

    // Increasing uPhase moves the front hemisphere right -> left (-theta, natural reading flow);
    // decreasing uPhase moves the front hemisphere left -> right (+theta).
    function orbitalDirSign(): real {
        return glideDirection > 0 ? -1.0 : 1.0;
    }

    // Computes continuous smooth drift offset (in turns) around `slotBaseTurns` for the active lyric.
    // Rightward (default, dirSign = -1): starts front-left (+span) at line start, glides steadily
    // across front-center (0) to front-right (-span) at line end, then continues in the EXACT same
    // rightward direction (-0.5 turns) when rolling in the next lyric from behind the left rim!
    function computeDriftOffset(): real {
        if (glideDirection === 0 || driftSpeed <= 0.001)
            return 0.0;

        const dirSign = orbitalDirSign();
        const speedMul = Math.max(0.0, Math.min(2.5, driftSpeed));

        // Active vocal line: smooth rightward (or leftward) glide synced to the line's timeline.
        if (currentLineIndex >= 0 && currentText.trim() !== "") {
            let effEnd = currentLineEndSec;
            if (effEnd <= currentLineStartSec + 0.15) {
                effEnd = (nextLineStartSec > currentLineStartSec + 0.15)
                    ? nextLineStartSec
                    : (currentLineStartSec + 4.5);
            }
            const dur = Math.max(0.25, Math.min(14.0, effEnd - currentLineStartSec));
            const rawP = (lyricPositionSec - currentLineStartSec) / dur;
            const p = Math.max(0.0, Math.min(1.0, rawP));

            // Half-sweep angle: normal/upbeat lines keep the exact original +/-18..34 deg arc;
            // only ultra-rapid < 0.65 s bursts narrow slightly so short words stay centered.
            const minSpan = 0.050 * (1.0 - paceUrgency * 0.44);
            const baseSpan = Math.min(0.095, Math.max(minSpan, 0.032 * dur));
            const span = Math.min(0.165, baseSpan * speedMul);
            let offset = -dirSign * (1.0 - 2.0 * p) * span;

            // Gentle bounded tail creep if the vocal lingers past `effEnd` (never freezes abruptly).
            if (rawP > 1.0) {
                const tailSec = Math.max(0.0, lyricPositionSec - effEnd);
                offset += dirSign * Math.min(0.038, tailSec * 0.009 * speedMul);
            }
            return offset;
        }

        // Intro / interlude with upcoming line pre-staged on the back hemisphere:
        // gently drift in anticipation so the back preview feels alive rather than frozen.
        if (nextLineIndex >= 0 && nextText.trim() !== "" && nextLineStartSec > 0.0) {
            const leadWindow = 8.0;
            const timeToNext = Math.max(0.0, nextLineStartSec - lyricPositionSec);
            const approach = 1.0 - Math.min(1.0, timeToNext / leadWindow);
            return dirSign * approach * Math.min(0.055, 0.032 * speedMul);
        }

        return 0.0;
    }

    function setSlotContent(slot: int, txt: string, trans: string, fnt: string, trFnt: string): void {
        if (slot === 0) {
            slotAText = txt;
            slotATrans = trans;
            slotAFont = fnt !== "" ? fnt : Theme.fontFamily;
            slotATransFont = trFnt !== "" ? trFnt : Theme.fontFamily;
            slotASource.scheduleUpdate();
        } else {
            slotBText = txt;
            slotBTrans = trans;
            slotBFont = fnt !== "" ? fnt : Theme.fontFamily;
            slotBTransFont = trFnt !== "" ? trFnt : Theme.fontFamily;
            slotBSource.scheduleUpdate();
        }
    }

    function setSlotTargetAlpha(slot: int, a: real): void {
        if (slot === 0)
            targetAlphaA = a;
        else
            targetAlphaB = a;
    }

    function getSlotText(slot: int): string {
        return slot === 0 ? slotAText : slotBText;
    }

    function getSlotTrans(slot: int): string {
        return slot === 0 ? slotATrans : slotBTrans;
    }

    function scheduleBackSlotUpdate(delayMs: int): void {
        backSwapPending = true;
        backSwapStage = 1;
        backSwapTimer.interval = Math.max(40, delayMs);
        backSwapTimer.restart();
    }

    function applyBackSlotNow(): void {
        const backSlot = 1 - activeSlot;
        const nTxt = nextText.trim();
        const nTr = nextTrans.trim();
        if (getSlotText(backSlot) === nTxt && getSlotTrans(backSlot) === nTr) {
            setSlotTargetAlpha(backSlot, nTxt !== "" ? 1.0 : 0.0);
            backSwapPending = false;
            backSwapStage = 0;
            return;
        }
        // Fade back slot out softly behind the Beat Orb before swapping its texture!
        backSwapStage = 2;
        setSlotTargetAlpha(backSlot, 0.0);
        backSwapCommitTimer.restart();
    }

    function syncLyrics(): void {
        if (!isHost || !initialized || !active)
            return;
        const cTxt = currentText.trim();
        const cTr = currentTrans.trim();
        const nTxt = nextText.trim();
        const nTr = nextTrans.trim();

        const frontSlot = activeSlot;
        const backSlot = 1 - activeSlot;

        // Track reset / empty lyrics: clear cached slot strings too so Repeat One or lyric reloads
        // cannot match stale text with targetAlpha still stuck at 0.0.
        if (cTxt === "" && nTxt === "") {
            lastLineIndex = -999;
            backSwapPending = false;
            backSwapStage = 0;
            backSwapTimer.stop();
            backSwapCommitTimer.stop();
            slotAText = "";
            slotATrans = "";
            slotBText = "";
            slotBTrans = "";
            targetAlphaA = 0.0;
            targetAlphaB = 0.0;
            return;
        }

        // First-time initialization (song just opened or orbital mode just turned on):
        // Place current line at front (at its exact current drift angle) and next line on back arc.
        if (lastLineIndex === -999 && slotAText === "" && slotBText === "") {
            activeSlot = 0;
            slotBaseTurns = 0.25;
            currentTurns = slotBaseTurns + computeDriftOffset();
            turnVelocity = 0.0;
            setSlotContent(0, cTxt, cTr, currentFontFamily, currentTransFontFamily);
            setSlotContent(1, nTxt, nTr, nextFontFamily, nextTransFontFamily);
            targetAlphaA = cTxt !== "" ? 1.0 : 0.0;
            targetAlphaB = nTxt !== "" ? 1.0 : 0.0;
            lastLineIndex = currentLineIndex;
            return;
        }

        // Already showing this exact current line on the front slot -> ensure front visible & keep back fresh!
        if (cTxt === getSlotText(frontSlot) && cTr === getSlotTrans(frontSlot)) {
            setSlotTargetAlpha(frontSlot, cTxt !== "" ? 1.0 : 0.0);
            if (nTxt !== getSlotText(backSlot) || nTr !== getSlotTrans(backSlot)) {
                scheduleBackSlotUpdate(80);
            } else {
                setSlotTargetAlpha(backSlot, nTxt !== "" ? 1.0 : 0.0);
            }
            lastLineIndex = currentLineIndex;
            return;
        }

        // Orbital 180-deg step matches the continuous glide direction (-0.5 rightward, +0.5 leftward);
        // seeking backward (including back into an instrumental intro where currentLineIndex < 0)
        // smoothly rewinds in the opposite direction.
        const isBackwardSeek = (lastLineIndex >= 0 && (currentLineIndex < 0 || currentLineIndex < lastLineIndex));
        const forwardStep = orbitalDirSign() * 0.5;
        const stepTurns = isBackwardSeek ? -forwardStep : forwardStep;

        // Bound accumulated pending rotation to <= 0.75 turns so rapid scrubbing/seeking never
        // winds the cylinder into a multi-revolution centrifuge.
        function advanceSlotBase(step: real): void {
            const proposed = slotBaseTurns + step;
            if (Math.abs(proposed - currentTurns) > 0.75) {
                const nearestBase = Math.round(currentTurns - 0.25) + 0.25;
                slotBaseTurns = nearestBase + (activeSlot === 1 ? 0.5 : 0.0);
            } else {
                slotBaseTurns = proposed;
            }
        }

        // GOLDEN PATH: The new active lyric is ALREADY waiting on the back hemisphere!
        // Accelerate smoothly in the SAME direction by 180 deg so it emerges seamlessly to front-left
        // and continues gliding rightward across the Beat Orb!
        const adaptiveSwapDelay = Math.round(380 - paceUrgency * 300);
        if (cTxt !== "" && cTxt === getSlotText(backSlot) && cTr === getSlotTrans(backSlot)) {
            activeSlot = backSlot;
            advanceSlotBase(stepTurns);
            setSlotTargetAlpha(activeSlot, 1.0);
            lastLineIndex = currentLineIndex;
            scheduleBackSlotUpdate(adaptiveSwapDelay);
            return;
        }

        // INTERLUDE / VOCAL END: Current line became empty while an upcoming line exists.
        // Sweep the finished line away behind the Beat Orb in the appropriate orbital direction.
        if (cTxt === "") {
            backSwapTimer.stop();
            backSwapCommitTimer.stop();
            setSlotContent(backSlot, "", "", Theme.fontFamily, Theme.fontFamily);
            setSlotTargetAlpha(backSlot, 0.0);
            activeSlot = backSlot;
            advanceSlotBase(stepTurns);
            lastLineIndex = currentLineIndex;
            scheduleBackSlotUpdate(isBackwardSeek ? 100 : adaptiveSwapDelay);
            return;
        }

        // SEEK / TRACK JUMP: Load new active line into back slot and orbit it smoothly into front!
        backSwapTimer.stop();
        backSwapCommitTimer.stop();
        setSlotContent(backSlot, cTxt, cTr, currentFontFamily, currentTransFontFamily);
        setSlotTargetAlpha(backSlot, 1.0);
        activeSlot = backSlot;
        advanceSlotBase(stepTurns);
        lastLineIndex = currentLineIndex;
        scheduleBackSlotUpdate(adaptiveSwapDelay);
    }

    property bool syncQueued: false

    function requestSyncLyrics(): void {
        if (!isHost || !initialized || syncQueued)
            return;
        syncQueued = true;
        Qt.callLater(function() {
            syncQueued = false;
            syncLyrics();
        });
    }

    onCurrentLineIndexChanged: requestSyncLyrics()
    onCurrentTextChanged: requestSyncLyrics()
    onCurrentTransChanged: requestSyncLyrics()
    onNextLineIndexChanged: requestSyncLyrics()
    onNextTextChanged: requestSyncLyrics()
    onNextTransChanged: requestSyncLyrics()
    onTextScaleChanged: {
        if (isHost) {
            slotASource.scheduleUpdate();
            slotBSource.scheduleUpdate();
        }
    }
    onActiveChanged: {
        if (isHost && active)
            requestSyncLyrics();
    }

    Component.onCompleted: {
        initialized = true;
        if (isHost)
            requestSyncLyrics();
    }

    Timer {
        id: backSwapTimer
        repeat: false
        onTriggered: root.applyBackSlotNow()
    }

    Timer {
        id: backSwapCommitTimer
        interval: Motion.reduceMotion ? 10 : Math.round(180 - root.paceUrgency * 140)
        repeat: false
        onTriggered: {
            const backSlot = 1 - root.activeSlot;
            const nTxt = root.nextText.trim();
            const nTr = root.nextTrans.trim();
            root.setSlotContent(backSlot, nTxt, nTr, root.nextFontFamily, root.nextTransFontFamily);
            root.setSlotTargetAlpha(backSlot, nTxt !== "" ? 1.0 : 0.0);
            root.backSwapPending = false;
            root.backSwapStage = 0;
        }
    }

    // Critically damped continuous 3D orbital glide physics + zero-gravity sway + organic presence fade.
    readonly property bool physicsSettled: !root.playing && !root.backSwapPending
        && Math.abs(root.turnVelocity) < 0.0005
        && Math.abs(root.currentTurns - (root.slotBaseTurns + root.computeDriftOffset())) < 0.0005
        && Math.abs(root.presence - (root.wantsVisible ? 1.0 : 0.0)) < 0.005
        && Math.abs(root.slotAlphaA - ((root.activeSlot === 0 && root.currentLineExpired) ? 0.0 : root.targetAlphaA)) < 0.005
        && Math.abs(root.slotAlphaB - ((root.activeSlot === 1 && root.currentLineExpired) ? 0.0 : root.targetAlphaB)) < 0.005

    FrameAnimation {
        running: root.isHost && (root.active || root.presence > 0.005) && !root.physicsSettled
        onTriggered: {
            const dt = Math.min(0.05, Math.max(0.001, frameTime));
            const rate = Math.max(0.25, root.playbackRate);

            // 1. Continuous target = slot hemisphere center + real-time rightward/leftward lyric glide.
            const desiredTurns = root.slotBaseTurns + root.computeDriftOffset();
            if (Motion.reduceMotion) {
                root.currentTurns = desiredTurns;
                root.turnVelocity = 0.0;
            } else {
                // Critically damped spring: 100% untouched omega=6.2 for all lines >= 0.65 s;
                // smoothly tightens up to omega=12.6 only during extreme < 0.65 s rapid-fire bursts.
                const omega = 6.2 + root.paceUrgency * 6.4;
                const x = root.currentTurns - desiredTurns;
                const exp = Math.exp(-omega * dt);
                const newX = (x + (root.turnVelocity + omega * x) * dt) * exp;
                root.turnVelocity = (root.turnVelocity - omega * (root.turnVelocity + omega * x) * dt) * exp;
                root.currentTurns = desiredTurns + newX;
            }

            // 2. Organic floating pitch/roll sway (only advances gently when playing or gliding)
            if (!Motion.reduceMotion && (root.playing || Math.abs(root.currentTurns - desiredTurns) > 0.002)) {
                root.swayTime = (root.swayTime + dt * Math.min(1.5, rate)) % 628.3185;
            }

            // 3. Smooth per-slot fades & whole-ring entrance/exit presence
            const fadeBoost = 1.0 + root.paceUrgency * 0.9;
            const kIn = 1.0 - Math.exp(-dt * 4.2 * fadeBoost);
            const kOut = 1.0 - Math.exp(-dt * 6.5 * fadeBoost);
            const kExpire = 1.0 - Math.exp(-dt * 2.2);
            const expA = (root.activeSlot === 0 && root.currentLineExpired);
            const expB = (root.activeSlot === 1 && root.currentLineExpired);
            const effTargetA = expA ? 0.0 : root.targetAlphaA;
            const effTargetB = expB ? 0.0 : root.targetAlphaB;
            root.slotAlphaA += (effTargetA - root.slotAlphaA) * (effTargetA > root.slotAlphaA ? kIn : (expA ? kExpire : kOut));
            root.slotAlphaB += (effTargetB - root.slotAlphaB) * (effTargetB > root.slotAlphaB ? kIn : (expB ? kExpire : kOut));

            const targetPres = root.wantsVisible ? 1.0 : 0.0;
            const kPres = 1.0 - Math.exp(-dt * (targetPres > root.presence ? 2.8 : 1.9));
            root.presence += (targetPres - root.presence) * kPres;
            if (targetPres === 0.0 && root.presence < 0.004)
                root.presence = 0.0;
        }
    }

    // Reusable high-DPI 2048x320 hemisphere ribbon renderer (one for Slot A, one for Slot B)
    component RibbonCanvas: Item {
        id: rc
        property string primaryStr: ""
        property string transStr: ""
        property string primaryFnt: Theme.fontFamily
        property string transFnt: Theme.fontFamily
        property real fontScale: 1.0

        width: 2048
        height: 320
        enabled: false

        readonly property bool hasSub: transStr.trim() !== ""
        readonly property int lenEst: Math.max(1, primaryStr.length)
        readonly property real clampedScale: Math.max(0.65, Math.min(1.60, fontScale))
        readonly property int basePx: hasSub
            ? Math.max(48, Math.min(92, Math.round(1660 / Math.max(12, lenEst * 1.12))))
            : Math.max(56, Math.min(108, Math.round(1720 / Math.max(11, lenEst * 1.12))))
        readonly property int pxSize: Math.max(30, Math.min(148, Math.round(basePx * clampedScale)))
        readonly property int subPxSize: Math.max(20, Math.min(54, Math.round(34 * clampedScale)))

        Column {
            anchors.centerIn: parent
            spacing: Math.round(10 * rc.clampedScale)
            width: parent.width - 120
            visible: rc.primaryStr.trim() !== ""

            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: Math.round(36 * rc.clampedScale)

                // Icons, not "✦" characters: no UI face has that glyph (DESIGN_SYSTEM §3.1).
                Icon {
                    anchors.verticalCenter: parent.verticalCenter
                    name: "sparkle"
                    size: Math.round(rc.pxSize * 0.42)
                    color: Qt.rgba(1, 1, 1, 0.50)
                }

                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: rc.primaryStr
                    font.family: rc.primaryFnt !== "" ? rc.primaryFnt : Theme.fontFamily
                    font.pixelSize: rc.pxSize
                    fontSizeMode: Text.HorizontalFit
                    minimumPixelSize: 22
                    font.weight: Font.Bold
                    font.letterSpacing: 1.5
                    color: "#FFFFFF"
                    elide: Text.ElideRight
                    maximumLineCount: 1
                    width: Math.min(implicitWidth, rc.width - 260)
                    horizontalAlignment: Text.AlignHCenter
                }

                Icon {
                    anchors.verticalCenter: parent.verticalCenter
                    name: "sparkle"
                    size: Math.round(rc.pxSize * 0.42)
                    color: Qt.rgba(1, 1, 1, 0.50)
                }
            }

            Text {
                visible: rc.hasSub
                anchors.horizontalCenter: parent.horizontalCenter
                text: rc.transStr
                font.family: rc.transFnt !== "" ? rc.transFnt : Theme.fontFamily
                font.pixelSize: rc.subPxSize
                fontSizeMode: Text.HorizontalFit
                minimumPixelSize: 16
                font.weight: Font.Medium
                font.letterSpacing: 1.0
                color: Qt.rgba(1, 1, 1, 0.78)
                elide: Text.ElideRight
                maximumLineCount: 1
                width: Math.min(implicitWidth, rc.width - 240)
                horizontalAlignment: Text.AlignHCenter
            }
        }
    }

    RibbonCanvas {
        id: canvasA
        visible: root.isHost
        primaryStr: root.slotAText
        transStr: root.slotATrans
        primaryFnt: root.slotAFont
        transFnt: root.slotATransFont
        fontScale: root.textScale
    }

    RibbonCanvas {
        id: canvasB
        visible: root.isHost
        primaryStr: root.slotBText
        transStr: root.slotBTrans
        primaryFnt: root.slotBFont
        transFnt: root.slotBTransFont
        fontScale: root.textScale
    }

    ShaderEffectSource {
        id: slotASource
        sourceItem: root.isHost ? canvasA : null
        textureSize: Qt.size(2048, 320)
        smooth: true
        mipmap: true
        live: false
        hideSource: true
    }

    ShaderEffectSource {
        id: slotBSource
        sourceItem: root.isHost ? canvasB : null
        textureSize: Qt.size(2048, 320)
        smooth: true
        mipmap: true
        live: false
        hideSource: true
    }

    // True 3D ray-cast cylindrical orbital lyrics ring (Front = Current gliding right, Back = Next)
    ShaderEffect {
        id: orbitalShader
        anchors.fill: parent
        visible: root.effectivePresence > 0.005

        readonly property var uSourceA: root.isHost ? slotASource : root.hostRing.slotATexture
        readonly property var uSourceB: root.isHost ? slotBSource : root.hostRing.slotBTexture
        readonly property real uAspect: root.aspectRatio
        readonly property real uPhase: root.liveOrbitPhase
        readonly property real uRingRadius: root.liveRingRadius
        readonly property real uHalfHeight: root.ringHalfHeight
        readonly property real uPitch: root.livePitch
        readonly property real uRoll: root.liveRoll
        readonly property real uCamDist: root.camDist
        readonly property real uFovScale: root.fovScale
        readonly property real uPass: root.frontPass ? 1.0 : 0.0
        readonly property real uBeat: root.beatPulse
        readonly property real uAlphaA: root.isHost ? root.slotAlphaA : Number(root.hostRing.slotAlphaA)
        readonly property real uAlphaB: root.isHost ? root.slotAlphaB : Number(root.hostRing.slotAlphaB)
        readonly property real uPresence: root.effectivePresence
        readonly property real uFrontOpacity: root.effFrontOpacity
        readonly property real uBackOpacity: root.effBackOpacity
        readonly property real uGlowStrength: root.effGlowStrength
        readonly property real uShowRails: root.effShowRails ? 1.0 : 0.0
        readonly property color uAccent: root.accentColor

        fragmentShader: "qrc:/opus/shaders/orbital_lyrics.frag.qsb"
    }
}
