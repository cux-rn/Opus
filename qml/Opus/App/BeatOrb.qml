// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import Opus.Design

/// Beat-synchronised circular artwork orb modelled directly on osu!lazer's `BeatSyncedContainer`,
/// `OsuLogo`, and `LogoVisualisation` (ppy/osu, MIT):
/// - Locks onto exact `[TimingPoints]` red lines for osu! stable / osu! lazer tracks, or the
///   auto-estimated beat grid for local audio files, with 60 ms rate-adjusted early activation.
/// - Dual-container scale physics: inward beat kick (`Easing.Out` over 60 ms) -> `Easing.OutQuint`
///   rebound over 2x beatLength, combined with continuous loudness-damped amplitude compression.
/// - GPU-batched 200-bar x 5-round overlapping radial corona (`OrbVisualiserItem`).
/// - Interactive osu! feel: hover lift, press squeeze, elastic click flash/impact ring, and
///   rubber-band drag (`pow(len, 0.6)`) snapping back on release.
/// Respects Motion.reduceMotion cleanly.
Item {
    id: orb

    property url source
    property var bands: []
    /// Lock-free extrapolated playback position in milliseconds (driven at 60–240 Hz).
    property real trackPositionMs: 0.0
    /// Sorted list of `{ timeMs, beatLengthMs, meter }` control points from PlaybackController.
    property var timingPoints: []
    /// Active playback speed multiplier (scales early_activation identically to BeatSyncedContainer).
    property real playbackRate: 1.0
    property real peakLevel: 0.0
    property real rmsLevel: 0.0
    property color accentColor: Theme.darkPalette.accent
    property bool playing: false
    property bool active: true
    property bool kiaiBoost: false
    /// True in full-stage Beat Orb mode (larger radial corona, fuller orb diameter, wider ripples).
    property bool stageMode: false
    /// User-customizable visual knobs (persisted in AppSettings).
    property real spectrumScale: 1.0
    property real beatIntensity: 1.0
    /// True = pulse on BPM timing grid; false = calm organic breathing orb (ideal for ballads / ambient).
    property bool beatSync: true
    property real rotationSpeed: 1.0
    property real outerRotationSpeed: 1.0
    property int outerRotationDirection: -1
    property real innerRotationSpeed: 1.0
    property int innerRotationDirection: 1
    property real coverRotationSpeed: 0.0
    property int coverRotationDirection: 1
    property real colorSaturation: 1.0
    property int barCount: 64
    property real beatOffsetMs: 0.0
    property bool arcsEnabled: true
    property bool peaksEnabled: true
    property bool particlesEnabled: true
    property bool rippleEnabled: true

    readonly property real orbDiameter: Math.max(120, Math.round(Math.min(width, height) * (stageMode ? 0.52 : 0.82)))
    readonly property real maxBarLength: Math.max(18, Math.round(orbDiameter * (stageMode ? 0.46 : 0.34) * spectrumScale))
    readonly property bool hovered: hitArea.containsMouse
    readonly property Item coverArtworkItem: orbCore

    // osu!lazer BeatSyncedContainer + OsuLogo state
    property int lastBeatIndex: -999999
    property real lastTpTimeMs: -1e12
    property real beatElapsedMs: 1e9
    property real activeBeatLenMs: 500.0
    property real activeEarlyMs: 42.0
    property real beatAmpAdjust: 0.5
    property real beatScale: 1.0
    property real ampScale: 1.0

    // Deferred on-beat impact latch (fires shockwave, spectrum burst & orbital surge RIGHT AT the heard beat!)
    property bool pendingImpact: false
    property bool pendingImpactDownbeat: false
    property bool pendingImpactKiai: false
    property real pendingImpactAmp: 0.5

    // Smooth sub-bass / kick warmth tracker (adds punch weight without ever muting or double-triggering beats)
    property real kickWarmth: 0.0
    // Serene breathing mode oscillator phase (radians) & smoothed loudness envelope
    property real breathPhase: 0.0
    property real smoothBreathRms: 0.0

    // Beat ripple state (driven as a feathered additive light band inside OrbVisualiserItem)
    property real rippleElapsedMs: 1e9
    property real rippleDurationMs: 500.0
    property real rippleAmp: 0.0
    property real rippleProgress: -1.0
    property real rippleIntensity: 0.0
    property real beatGlow: 0.0

    // Kiai / click additive white flash layer (OsuLogo.flashLayer)
    property real flashAlpha: 0.0
    property real flashElapsedMs: 1e9
    property real flashDurationMs: 500.0
    property real flashPeakAlpha: 0.0

    // Click impact shockwave ring (OsuLogo.impactContainer)
    property real impactElapsedMs: 1e9

    // Visualizer brightness surge on Kiai beats (OsuLogo.visualizer.Alpha)
    property real visAlpha: 0.78

    // Inertia-damped center circular album cover rotation (when coverRotationSpeed > 0)
    property real coverAngle: 0.0
    property real coverDegPerSec: 0.0

    // Rubber-band drag offset (OsuLogo.OnDrag)
    property real dragTargetX: 0.0
    property real dragTargetY: 0.0
    property bool draggingOrb: false
    property real pressStartX: 0.0
    property real pressStartY: 0.0
    property bool draggedBeyondClick: false

    signal clicked()
    signal doubleClicked()

    function fireOnBeatImpact(overshootMs: real): void {
        orb.pendingImpact = false;
        const intensity = Math.max(0.0, orb.beatIntensity);
        if (intensity > 0.01) {
            visualiser.pulseParticles(orb.pendingImpactAmp * intensity);
        }
        if (orb.rippleEnabled && intensity > 0.01 && (orb.pendingImpactDownbeat || orb.pendingImpactKiai)) {
            orb.rippleElapsedMs = Math.max(0.0, overshootMs);
            orb.rippleDurationMs = orb.activeBeatLenMs * 1.40;
            orb.rippleAmp = Math.min(1.2, orb.pendingImpactAmp * intensity);
        }
        if (orb.pendingImpactKiai && intensity > 0.01 && orb.flashAlpha < 0.22) {
            orb.flashElapsedMs = Math.max(0.0, overshootMs);
            orb.flashDurationMs = orb.activeBeatLenMs * 0.88;
            orb.flashPeakAlpha = (orb.pendingImpactDownbeat ? 0.22 : 0.16) * orb.pendingImpactAmp * Math.min(1.3, intensity);
        }
    }

    function triggerBeat(beatLengthMs: real, earlyMs: real, timeSinceBeatMs: real, ampAdjust: real, kiai: bool, isDownbeat: bool): void {
        orb.activeBeatLenMs = Math.max(100.0, beatLengthMs);
        orb.activeEarlyMs = Math.max(18.0, earlyMs);
        orb.beatElapsedMs = Math.max(0.0, timeSinceBeatMs);
        orb.beatAmpAdjust = ampAdjust;

        orb.pendingImpact = true;
        orb.pendingImpactDownbeat = isDownbeat;
        orb.pendingImpactKiai = kiai;
        orb.pendingImpactAmp = ampAdjust;
        // If frame already stepped past the exact beat instant, fire immediately with zero lag.
        if (orb.beatElapsedMs >= orb.activeEarlyMs) {
            orb.fireOnBeatImpact(orb.beatElapsedMs - orb.activeEarlyMs);
        }
    }

    // Subtle elastic breath scale triggered cleanly on track switch for a silky orbital handoff.
    property real trackBreathScale: 1.0

    NumberAnimation {
        id: trackBreathAnim
        target: orb
        property: "trackBreathScale"
        from: 0.945
        to: 1.0
        duration: 380
        easing.type: Easing.BezierSpline
        easing.bezierCurve: Motion.easeStandard
    }

    function triggerTrackTransition(): void {
        if (Motion.reduceMotion)
            return;
        trackBreathAnim.restart();
        if (orb.rippleEnabled) {
            orb.rippleElapsedMs = 0.0;
            orb.rippleDurationMs = 680.0;
            orb.rippleAmp = 0.72;
        }
        orb.flashElapsedMs = 0.0;
        orb.flashDurationMs = 420.0;
        orb.flashPeakAlpha = 0.14;
        orb.flashAlpha = 0.14;
        visualiser.pulseParticles(0.85);
    }

    function triggerClickFeedback(): void {
        if (Motion.reduceMotion)
            return;
        orb.flashElapsedMs = 0.0;
        orb.flashDurationMs = 900.0;
        orb.flashPeakAlpha = 0.38;
        orb.flashAlpha = 0.38;
        orb.impactElapsedMs = 0.0;
        visualiser.pulseParticles(1.3);
    }

    onTimingPointsChanged: {
        orb.lastBeatIndex = -999999;
        orb.lastTpTimeMs = -1e12;
        orb.kickWarmth = 0.0;
    }

    onPlayingChanged: {
        if (!orb.playing) {
            orb.lastBeatIndex = -999999;
            orb.kickWarmth = 0.0;
        }
    }

    onKiaiBoostChanged: {
        if (orb.kiaiBoost && orb.playing && orb.active && !Motion.reduceMotion) {
            // Immediate osu!lazer Kiai drop ignition on the Beat Orb itself
            if (orb.rippleEnabled) {
                orb.rippleElapsedMs = 0.0;
                orb.rippleDurationMs = Math.max(420.0, orb.activeBeatLenMs * 1.65);
                orb.rippleAmp = 1.15;
            }
            orb.flashElapsedMs = 0.0;
            orb.flashDurationMs = 520.0;
            orb.flashPeakAlpha = 0.28;
            orb.flashAlpha = 0.28;
            visualiser.pulseParticles(1.35);
        }
    }

    // Play/pause breathing scale + hover/press elastic bounce (OsuLogo hover + bounce containers)
    Spring {
        id: playScale
        spec: Motion.smooth
        target: orb.playing ? 1.0 : 0.91
    }
    Spring {
        id: hoverScale
        spec: Motion.bouncy
        target: (!Motion.reduceMotion && orb.hovered && !hitArea.pressed) ? 1.045 : 1.0
    }
    Spring {
        id: pressScale
        spec: Motion.bouncy
        target: (!Motion.reduceMotion && hitArea.pressed) ? 0.91 : 1.0
    }
    Spring {
        id: dragSpringX
        spec: Motion.bouncy
        target: orb.dragTargetX
    }
    Spring {
        id: dragSpringY
        spec: Motion.bouncy
        target: orb.dragTargetY
    }

    readonly property real playLift: Math.max(0.0, Math.min(1.0, (playScale.value - 0.91) / 0.09))
    readonly property real combinedBeatScale: Motion.reduceMotion
        ? 1.0
        : playScale.value * hoverScale.value * pressScale.value * orb.ampScale * orb.beatScale

    // Native refresh-rate (60–240 Hz) BeatSyncedContainer + OsuLogo update loop
    FrameAnimation {
        id: beatTicker
        running: orb.active && orb.visible && !Motion.reduceMotion

        onTriggered: {
            const dtMs = Math.min(50.0, Math.max(0.5, frameTime * 1000.0));

            // 1. Advance osu!lazer 200-bar x 5-round GPU radial visualiser
            visualiser.step(dtMs);

            // 2. BeatSyncedContainer.Update() vs Calm Breathing Orb mode:
            if (!orb.beatSync) {
                // Organic 4.6-second breathing cycle with subtle RMS vocal warmth; zero erratic BPM kicks.
                orb.pendingImpact = false;
                orb.beatElapsedMs = 1e9;
                orb.rippleElapsedMs = 1e9;
                orb.rippleProgress = -1.0;
                orb.rippleIntensity = 0.0;
                orb.flashElapsedMs = 1e9;
                orb.flashAlpha = 0.0;

                const kRms = 1.0 - Math.exp(-dtMs / 320.0);
                orb.smoothBreathRms += ((orb.playing ? orb.rmsLevel : 0.0) - orb.smoothBreathRms) * kRms;

                const kEase = 1.0 - Math.exp(-dtMs / 180.0);
                if (orb.playing) {
                    orb.breathPhase = (orb.breathPhase + dtMs * 0.001 * (2.0 * Math.PI / 4.6)) % (2.0 * Math.PI);
                    const breathWave = 0.5 - 0.5 * Math.cos(orb.breathPhase);
                    const span = (orb.stageMode ? 0.044 : 0.034) * Math.max(0.35, Math.min(1.4, orb.beatIntensity));
                    const targetBeatScale = 1.0 + (breathWave - 0.5) * span;
                    const targetAmpScale = 1.0 + Math.min(0.018, orb.smoothBreathRms * 0.024);
                    const targetGlow = Math.min(0.85, 0.16 + breathWave * 0.36 + orb.smoothBreathRms * 0.24);
                    const targetVis = 0.62 + breathWave * 0.20;
                    orb.beatScale += (targetBeatScale - orb.beatScale) * kEase;
                    orb.ampScale += (targetAmpScale - orb.ampScale) * kEase;
                    orb.beatGlow += (targetGlow - orb.beatGlow) * kEase;
                    orb.visAlpha += (targetVis - orb.visAlpha) * kEase;
                } else {
                    orb.beatScale += (1.0 - orb.beatScale) * kEase;
                    orb.ampScale += (1.0 - orb.ampScale) * kEase;
                    orb.beatGlow += (0.12 - orb.beatGlow) * kEase;
                    orb.visAlpha += (0.64 - orb.visAlpha) * kEase;
                }
            } else {
                if (orb.playing) {
                    const rate = Math.max(0.25, orb.playbackRate);
                    const earlyMs = 42.0 * rate;
                    const currentTrackTime = orb.trackPositionMs + orb.beatOffsetMs + earlyMs;

                    let tpTime = 0.0;
                    let beatLen = 500.0; // TimingControlPoint.DEFAULT (120 BPM)
                    let meter = 4;
                    const pts = orb.timingPoints;
                    if (pts && pts.length > 0) {
                        let chosen = pts[0];
                        for (let i = 0; i < pts.length; ++i) {
                            if (Number(pts[i].timeMs) <= currentTrackTime)
                                chosen = pts[i];
                            else
                                break;
                        }
                        tpTime = Number(chosen.timeMs) || 0.0;
                        beatLen = Number(chosen.beatLengthMs) || 500.0;
                        meter = Math.max(1, Number(chosen.meter) || 4);
                    }
                    while (beatLen > 0.0 && beatLen < 50.0)
                        beatLen *= 2.0;
                    if (beatLen <= 0.0 || !isFinite(beatLen))
                        beatLen = 500.0;

                    let beatIdx = Math.floor((currentTrackTime - tpTime) / beatLen);
                    let timeSinceLastBeat = (currentTrackTime - tpTime) - beatIdx * beatLen;
                    if (timeSinceLastBeat < 0.0)
                        timeSinceLastBeat += beatLen;

                    // Measure low-end bass warmth (32-85 Hz) to add tactile weight to drum beats
                    // without ever spawning off-grid melody bounces or muting mastered drums.
                    let kickE = 0.0;
                    const spec = orb.bands;
                    if (spec && spec.length >= 5) {
                        kickE = (Number(spec[0]) * 1.2 + Number(spec[1]) * 1.3
                            + Number(spec[2]) * 1.1 + Number(spec[3]) * 0.8 + Number(spec[4]) * 0.6) / 5.0;
                    }
                    const kWarm = 1.0 - Math.exp(-dtMs / 65.0);
                    orb.kickWarmth += (kickE - orb.kickWarmth) * kWarm;

                    // Pure osu!lazer BeatSyncedContainer heartbeat: every grid beat triggers cleanly
                    // once per beat with authentic loudness + low-end punch scaling.
                    const sameTp = Math.abs(tpTime - orb.lastTpTimeMs) < 0.01;
                    if (!sameTp || beatIdx !== orb.lastBeatIndex) {
                        if (beatIdx >= 0 && timeSinceLastBeat < beatLen * 0.45) {
                            const maxAmp = Math.max(orb.peakLevel, orb.rmsLevel);
                            const bassLift = Math.min(0.24, orb.kickWarmth * 0.28);
                            const ampAdj = maxAmp < 0.015
                                ? 0.0
                                : Math.min(1.0, 0.42 + maxAmp * 0.68 + bassLift);
                            const isDownbeat = (beatIdx % meter) === 0;
                            if (ampAdj > 0.01) {
                                orb.triggerBeat(beatLen, earlyMs, timeSinceLastBeat, ampAdj, orb.kiaiBoost, isDownbeat);
                            }
                        }
                        orb.lastBeatIndex = beatIdx;
                        orb.lastTpTimeMs = tpTime;
                    }

                    // Continuous loudness-damped amplitude compression (OsuLogo.Update, line 373)
                    const maxAmp = Math.max(orb.peakLevel, orb.rmsLevel);
                    const targetAmpScale = 1.0 - Math.max(0.0, maxAmp - 0.40) * 0.038;
                    const damp = Math.pow(0.90, dtMs / 16.6667);
                    orb.ampScale = targetAmpScale + (orb.ampScale - targetAmpScale) * damp;
                } else {
                    const damp = Math.pow(0.88, dtMs / 16.6667);
                    orb.ampScale = 1.0 + (orb.ampScale - 1.0) * damp;
                }

                // 3. Evaluate OsuLogo.logoBeatContainer curve & fire on-beat radial explosion at exact beat instant:
                //    0..earlyMs -> inward compression to (1 - depth)
                //    earlyMs (EXACT BEAT) -> launch shockwave, bar burst, peak caps, orbital surge + OutQuint rebound!
                const depth = (orb.stageMode ? 0.068 : 0.056) * orb.beatAmpAdjust * Math.max(0.0, orb.beatIntensity) * (orb.kiaiBoost ? 1.22 : 1.0);
                if (orb.beatElapsedMs < orb.activeEarlyMs + orb.activeBeatLenMs * 2.0) {
                    orb.beatElapsedMs += dtMs;
                    if (orb.beatElapsedMs <= orb.activeEarlyMs) {
                        const u = Math.max(0.0, Math.min(1.0, orb.beatElapsedMs / orb.activeEarlyMs));
                        const easeOut = 1.0 - (1.0 - u) * (1.0 - u);
                        orb.beatScale = 1.0 - depth * easeOut;
                    } else {
                        if (orb.pendingImpact) {
                            orb.fireOnBeatImpact(orb.beatElapsedMs - orb.activeEarlyMs);
                        }
                        const u = Math.max(0.0, Math.min(1.0, (orb.beatElapsedMs - orb.activeEarlyMs) / (orb.activeBeatLenMs * 2.0)));
                        const easeOutQuint = 1.0 - Math.pow(1.0 - u, 5.0);
                        orb.beatScale = (1.0 - depth) + depth * easeOutQuint;
                    }
                } else {
                    if (orb.pendingImpact) {
                        orb.fireOnBeatImpact(0.0);
                    }
                    orb.beatScale = 1.0;
                }

                // 4. Evaluate feathered additive beat shockwave & continuous Gaussian beat glow
                if (orb.rippleElapsedMs < orb.rippleDurationMs) {
                    orb.rippleElapsedMs += dtMs;
                    const u = Math.max(0.0, Math.min(1.0, orb.rippleElapsedMs / orb.rippleDurationMs));
                    orb.rippleProgress = u;
                    orb.rippleIntensity = orb.rippleAmp;
                } else {
                    orb.rippleProgress = -1.0;
                    orb.rippleIntensity = 0.0;
                }

                const targetGlow = Math.min(1.0, Math.max(0.0, (1.0 - orb.beatScale) * 14.0) + orb.peakLevel * 0.45);
                orb.beatGlow += (targetGlow - orb.beatGlow) * (1.0 - Math.exp(-dtMs * 0.018));

                // 5. Evaluate Kiai / click additive white flash & visualiser Kiai alpha surge
                if (orb.flashElapsedMs < orb.flashDurationMs) {
                    orb.flashElapsedMs += dtMs;
                    const u = Math.max(0.0, Math.min(1.0, orb.flashElapsedMs / orb.flashDurationMs));
                    orb.flashAlpha = orb.flashPeakAlpha * Math.pow(1.0 - u, 2.4);
                } else {
                    orb.flashAlpha = 0.0;
                }

                const baseVisAlpha = orb.kiaiBoost ? 0.94 : 0.78;
                if (orb.kiaiBoost && orb.beatElapsedMs < orb.activeEarlyMs + orb.activeBeatLenMs) {
                    const peakVis = Math.min(1.0, 1.0 * orb.beatAmpAdjust);
                    if (orb.beatElapsedMs <= orb.activeEarlyMs) {
                        const u = Math.max(0.0, Math.min(1.0, orb.beatElapsedMs / orb.activeEarlyMs));
                        orb.visAlpha = baseVisAlpha + (peakVis - baseVisAlpha) * u;
                    } else {
                        const u = Math.max(0.0, Math.min(1.0, (orb.beatElapsedMs - orb.activeEarlyMs) / orb.activeBeatLenMs));
                        orb.visAlpha = peakVis + (baseVisAlpha - peakVis) * u;
                    }
                } else {
                    orb.visAlpha += (baseVisAlpha - orb.visAlpha) * (1.0 - Math.exp(-dtMs * 0.008));
                }
            }

            if (orb.impactElapsedMs < 260.0) {
                orb.impactElapsedMs += dtMs;
            }

            // 6. Optional inertia-damped center cover rotation (independent speed & CW/CCW direction).
            const dtSec = dtMs * 0.001;
            const dir = orb.coverRotationDirection < 0 ? -1.0 : 1.0;
            const targetCoverVel = (orb.playing && orb.coverRotationSpeed > 0.005)
                ? (18.0 * Math.max(0.25, orb.playbackRate) * orb.coverRotationSpeed * dir)
                : 0.0;
            const coverRateK = Math.abs(targetCoverVel) > Math.abs(orb.coverDegPerSec) ? 3.8 : 2.8;
            orb.coverDegPerSec += (targetCoverVel - orb.coverDegPerSec) * (1.0 - Math.exp(-dtSec * coverRateK));
            if (Math.abs(targetCoverVel) < 0.01 && Math.abs(orb.coverDegPerSec) < 0.12) {
                orb.coverDegPerSec = 0.0;
            }
            if (orb.coverDegPerSec !== 0.0) {
                let nextA = (orb.coverAngle + orb.coverDegPerSec * dtSec) % 360.0;
                if (nextA < 0.0)
                    nextA += 360.0;
                orb.coverAngle = nextA;
            } else if (orb.coverRotationSpeed <= 0.005 && orb.coverAngle !== 0.0) {
                // Smoothly settle back upright to 0 deg when cover spin is turned off.
                const delta = orb.coverAngle > 180.0 ? (360.0 - orb.coverAngle) : -orb.coverAngle;
                if (Math.abs(delta) < 0.25) {
                    orb.coverAngle = 0.0;
                } else {
                    let nextA = (orb.coverAngle + delta * (1.0 - Math.exp(-dtSec * 6.5))) % 360.0;
                    if (nextA < 0.0)
                        nextA += 360.0;
                    orb.coverAngle = nextA;
                }
            }
        }
    }

    // Main draggable / elastic container matching OsuLogo hierarchy
    Item {
        id: bounceRoot
        anchors.fill: parent
        transform: Translate {
            x: Motion.reduceMotion ? 0 : (orb.draggingOrb ? orb.dragTargetX : dragSpringX.value)
            y: Motion.reduceMotion ? 0 : (orb.draggingOrb ? orb.dragTargetY : dragSpringY.value)
        }

        // Single-draw-call GPU additive "Nova Core": aura + dual orbital arcs + 64 contrast bars + peak dots + shockwave + shards
        OrbVisualiserItem {
            id: visualiser
            anchors.fill: parent
            anchors.margins: orb.stageMode ? 0 : -Math.round(orb.orbDiameter * 0.44)
            visible: !Motion.reduceMotion
            transformOrigin: Item.Center
            scale: orb.combinedBeatScale * orb.trackBreathScale
            bands: orb.bands
            rmsLevel: orb.rmsLevel
            color: orb.accentColor
            innerRadius: orb.orbDiameter * 0.5
            maxBarLength: orb.maxBarLength
            intensityAlpha: orb.visAlpha
            beatGlow: orb.beatGlow
            rippleProgress: orb.rippleEnabled ? orb.rippleProgress : -1.0
            rippleIntensity: orb.rippleEnabled ? orb.rippleIntensity : 0.0
            particlesEnabled: orb.particlesEnabled
            arcsEnabled: orb.arcsEnabled
            peaksEnabled: orb.peaksEnabled
            rotationSpeed: orb.rotationSpeed
            outerRotationSpeed: orb.outerRotationSpeed
            outerRotationDirection: orb.outerRotationDirection
            innerRotationSpeed: orb.innerRotationSpeed
            innerRotationDirection: orb.innerRotationDirection
            colorSaturation: orb.colorSaturation
            barCount: orb.barCount
            stageMode: orb.stageMode
            playing: orb.playing
            kiai: orb.kiaiBoost
        }

        // Core circular album artwork orb (100% crisp, vibrant artwork — zero milky fog wash!)
        Item {
            id: orbCore
            anchors.centerIn: parent
            width: orb.orbDiameter
            height: orb.orbDiameter
            transformOrigin: Item.Center
            scale: orb.combinedBeatScale * orb.trackBreathScale

            // Soft contact elevation shadow beneath the orb
            Rectangle {
                anchors.fill: parent
                anchors.topMargin: Theme.spacing.s8 + orb.playLift * Theme.spacing.s8
                radius: width / 2
                color: Theme.darkPalette.shadow
                opacity: 0.34 + orb.playLift * 0.24
                scale: 0.96 + orb.playLift * 0.015
            }

            // Razor-sharp anti-aliased circular album artwork (optionally spins with independent speed & direction)
            Artwork {
                anchors.fill: parent
                radius: width / 2
                crossfade: true
                forceDarkPlaceholder: true
                source: orb.source
                transformOrigin: Item.Center
                rotation: Motion.reduceMotion ? 0 : orb.coverAngle
            }

            // Kiai beat & click additive white flash overlay (OsuLogo.flashLayer)
            Rectangle {
                anchors.fill: parent
                radius: width / 2
                antialiasing: true
                color: "#ffffff"
                opacity: orb.flashAlpha
                visible: opacity > 0.004
            }

            // Crisp osu!-signature luminous outer rim ring (warms to champagne-white glow in Kiai)
            Rectangle {
                anchors.fill: parent
                radius: width / 2
                antialiasing: true
                color: "transparent"
                border.width: (orb.stageMode ? 3.0 : 2.5) + (orb.kiaiBoost ? 0.8 : 0.0)
                border.color: Qt.rgba(
                    1.0,
                    orb.kiaiBoost ? 0.96 : 1.0,
                    orb.kiaiBoost ? 0.86 : 1.0,
                    Math.min(0.96, (orb.stageMode ? 0.68 : 0.56) + orb.flashAlpha * 0.85 + orb.beatGlow * 0.24 + (orb.kiaiBoost ? 0.18 : 0.0)))
            }

            // Click impact ring (OsuLogo.Impact())
            Rectangle {
                readonly property real u: Math.max(0.0, Math.min(1.0, orb.impactElapsedMs / 250.0))
                visible: orb.impactElapsedMs < 250.0 && !Motion.reduceMotion
                anchors.centerIn: parent
                width: parent.width
                height: parent.height
                radius: width / 2
                scale: 1.0 + u * 0.16
                color: "transparent"
                border.width: orb.stageMode ? 6 : 4
                border.color: "#ffffff"
                opacity: (1.0 - u * u) * 0.65
                antialiasing: true
            }

            // Interactive press / rubber-band drag / click / double-click (OsuLogo input model)
            MouseArea {
                id: hitArea
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor

                onPressed: mouse => {
                    orb.pressStartX = mouse.x;
                    orb.pressStartY = mouse.y;
                    orb.draggedBeyondClick = false;
                    orb.draggingOrb = true;
                }
                onPositionChanged: mouse => {
                    if (!pressed || Motion.reduceMotion)
                        return;
                    const dx = mouse.x - orb.pressStartX;
                    const dy = mouse.y - orb.pressStartY;
                    const dist = Math.hypot(dx, dy);
                    if (dist > 6)
                        orb.draggedBeyondClick = true;
                    // OsuLogo.cs rubber-band formula: change * pow(len, 0.6) / len
                    const scaleFactor = dist > 0.001 ? (Math.pow(dist, 0.6) / dist) : 0.0;
                    const cap = orb.stageMode ? 36.0 : 18.0;
                    const clamped = Math.min(cap, dist * scaleFactor);
                    const ratio = dist > 0.001 ? (clamped / dist) : 0.0;
                    orb.dragTargetX = dx * ratio;
                    orb.dragTargetY = dy * ratio;
                }
                onReleased: {
                    orb.draggingOrb = false;
                    orb.dragTargetX = 0.0;
                    orb.dragTargetY = 0.0;
                }
                onCanceled: {
                    orb.draggingOrb = false;
                    orb.dragTargetX = 0.0;
                    orb.dragTargetY = 0.0;
                }
                onClicked: {
                    if (!orb.draggedBeyondClick) {
                        orb.triggerClickFeedback();
                        orb.clicked();
                    }
                }
                onDoubleClicked: orb.doubleClicked()
            }
        }
    }
}
