// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Effects

/// Slowly drifting, heavily blurred cover backdrop for Now Playing (DESIGN_SYSTEM §9.4).
/// Always ends with a dark contrast scrim so white foreground lyrics and controls stay >= 4.5:1.
Item {
    id: bg

    property url source
    /// Pause ambient motion while off screen so the GPU stays idle.
    property bool active: true
    /// Optional vivid OKLab accent extracted from the current cover art.
    property color accentColor: Theme.darkPalette.accentFill
    /// Real-time low-frequency audio energy [0..1] for subtle bass-reactive ambient breathing.
    property real audioEnergy: 0.0
    /// True while playing inside an osu! Kiai Time climax section (gently warms backdrop vibrancy).
    property bool kiaiActive: false
    readonly property real effectiveEnergy: (!active || Motion.reduceMotion)
        ? 0.0 : Math.max(0.0, Math.min(1.0, audioEnergy))
    readonly property real effectiveKiai: (!active || Motion.reduceMotion || !kiaiActive) ? 0.0 : 1.0
    property bool activeIsA: true
    property bool hasArt: false
    property real driftSeconds: 0

    function activeArt(): Image { return bg.activeIsA ? artA : artB; }
    function standbyArt(): Image { return bg.activeIsA ? artB : artA; }

    function resolveBackdropUrl(raw: string): string {
        if (raw.startsWith("http://") || raw.startsWith("https://")) {
            return "image://cover/u:" + Qt.btoa(encodeURIComponent(raw))
                .replace(/\+/g, "-")
                .replace(/\//g, "_")
                .replace(/=+$/, "");
        }
        return raw;
    }

    readonly property string resolvedSource: bg.resolveBackdropUrl(bg.source.toString())

    function applySource(): void {
        const next = bg.resolvedSource;
        const cur = activeArt();
        if (next === cur.source.toString() && cur.status === Image.Ready)
            return;
        if (next === "") {
            backdropCrossfade.stop();
            artA.source = "";
            artB.source = "";
            artA.opacity = 0.0;
            artB.opacity = 0.0;
            bg.hasArt = false;
            return;
        }
        backdropCrossfade.stop();
        if (bg.hasArt && cur.status === Image.Ready) {
            cur.opacity = 1.0;
        }
        const nextBuf = standbyArt();
        nextBuf.z = 2;
        cur.z = 1;
        nextBuf.opacity = 0.0;
        nextBuf.source = next;
        if (nextBuf.status === Image.Ready && nextBuf.source.toString() === next)
            bg.commitStandby();
    }

    function commitStandby(): void {
        const prevBuf = activeArt();
        const nextBuf = standbyArt();
        bg.activeIsA = !bg.activeIsA;
        bg.hasArt = true;
        nextBuf.z = 2;
        prevBuf.z = 1;
        backdropCrossfade.stop();
        if (Motion.reduceMotion || prevBuf.opacity < 0.05) {
            nextBuf.opacity = 1.0;
            prevBuf.opacity = 0.0;
            return;
        }
        prevBuf.opacity = 1.0;
        backdropCrossfade.outgoing = prevBuf;
        backdropCrossfade.target = nextBuf;
        backdropCrossfade.restart();
    }

    function handleArtStatus(buf: Image, isA: bool): void {
        const want = bg.resolvedSource;
        if (isA === bg.activeIsA) {
            if (buf.status === Image.Ready && buf.source.toString() === want) {
                buf.opacity = 1.0;
                bg.hasArt = true;
            } else if (buf.status === Image.Null || buf.status === Image.Error) {
                buf.opacity = 0.0;
                bg.hasArt = false;
            }
        } else {
            if (buf.source.toString() !== want)
                return;
            if (buf.status === Image.Ready) {
                bg.commitStandby();
            } else if (buf.status === Image.Error) {
                backdropCrossfade.stop();
                const cur = activeArt();
                cur.opacity = 0.0;
                buf.opacity = 0.0;
                bg.hasArt = false;
            }
        }
    }

    Component.onCompleted: {
        artA.source = bg.resolvedSource;
        if (artA.status === Image.Ready) {
            artA.opacity = 1.0;
            bg.hasArt = true;
        }
    }
    onResolvedSourceChanged: bg.applySource()

    // Single GUI-thread FrameAnimation drives all 3 slow drift layers without Qt Quick
    // render-thread RotationAnimator (which halves refresh rate under Qt 6.11 D3D11
    // QSGThreadedRenderLoop when paired with GUI animations / FrameAnimation).
    FrameAnimation {
        running: bg.active && bg.hasArt && !Motion.reduceMotion
        onTriggered: bg.driftSeconds += Math.min(frameTime, 0.05)
    }

    clip: true

    // Never pure black (DESIGN_SYSTEM §12).
    Rectangle {
        anchors.fill: parent
        color: Theme.darkPalette.bgWindow
    }

    // Fallback atmospheric gradient when the track has no cover image (zero hard circular edges).
    Rectangle {
        anchors.fill: parent
        opacity: bg.hasArt ? 0 : 1
        visible: opacity > 0.01

        gradient: Gradient {
            GradientStop { position: 0.0; color: Qt.rgba(bg.accentColor.r, bg.accentColor.g, bg.accentColor.b, 0.20) }
            GradientStop { position: 0.55; color: Qt.rgba(bg.accentColor.r, bg.accentColor.g, bg.accentColor.b, 0.06) }
            GradientStop { position: 1.0; color: "transparent" }
        }

        Behavior on opacity {
            NumberAnimation { duration: Motion.durationColor; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
        }
    }

    // Decode the cover at 64×64 once into a ping-pong pair (DESIGN_SYSTEM §9.4); all 3 drifting
    // layers share this composite texture so track switches melt seamlessly like oil paint with
    // zero hard cut and zero extra MultiEffect blur cost.
    Item {
        id: artComposite
        width: 64
        height: 64
        visible: false

        Image {
            id: artA
            anchors.fill: parent
            asynchronous: true
            cache: true
            smooth: true
            fillMode: Image.PreserveAspectCrop
            sourceSize: Qt.size(64, 64)
            opacity: 0.0
            onStatusChanged: bg.handleArtStatus(artA, true)
        }

        Image {
            id: artB
            anchors.fill: parent
            asynchronous: true
            cache: true
            smooth: true
            fillMode: Image.PreserveAspectCrop
            sourceSize: Qt.size(64, 64)
            opacity: 0.0
            onStatusChanged: bg.handleArtStatus(artB, false)
        }
    }

    NumberAnimation {
        id: backdropCrossfade
        property Image outgoing: null
        target: artB
        property: "opacity"
        from: 0.0
        to: 1.0
        duration: 760
        easing.type: Easing.BezierSpline
        easing.bezierCurve: Motion.easeStandard
        onFinished: {
            if (outgoing)
                outgoing.opacity = 0.0;
        }
    }

    // Aspect-matched low-resolution (256 px wide) swirl composite blurred live by a single MultiEffect.
    // Keeping the source FBO ~256×144 makes the blur cost <0.2 ms/frame (full 165-240 Hz vsync)
    // while updating reliably on every cover change with zero stale live:false snapshot bugs.
    Item {
        id: swirl
        width: 256
        height: Math.max(64, Math.round(256 * bg.height / Math.max(1, bg.width)))
        visible: false
        scale: 1.0 + 0.045 * bg.effectiveEnergy

        Behavior on scale {
            enabled: !Motion.reduceMotion
            NumberAnimation { duration: 130; easing.type: Easing.OutCubic }
        }

        ShaderEffectSource {
            sourceItem: artComposite
            anchors.centerIn: parent
            anchors.horizontalCenterOffset: -swirl.width * 0.16
            anchors.verticalCenterOffset: -swirl.height * 0.12
            width: Math.max(swirl.width, swirl.height) * 1.55
            height: width
            smooth: true
            rotation: (bg.driftSeconds * (360.0 / 54.0)) % 360.0
        }

        ShaderEffectSource {
            sourceItem: artComposite
            anchors.centerIn: parent
            anchors.horizontalCenterOffset: swirl.width * 0.18
            anchors.verticalCenterOffset: swirl.height * 0.14
            width: Math.max(swirl.width, swirl.height) * 1.70
            height: width
            opacity: 0.72
            smooth: true
            rotation: 360.0 - ((bg.driftSeconds * (360.0 / 72.0)) % 360.0)
        }

        ShaderEffectSource {
            sourceItem: artComposite
            anchors.centerIn: parent
            width: Math.max(swirl.width, swirl.height) * 1.45
            height: width
            opacity: 0.50
            smooth: true
            rotation: (90.0 + bg.driftSeconds * (360.0 / 88.0)) % 360.0
        }
    }

    // One live GPU blur pass over the low-res swirl composite (stays well within the <= 3 blur budget).
    MultiEffect {
        anchors.fill: parent
        source: swirl
        opacity: bg.hasArt ? 1.0 : 0.0
        visible: opacity > 0.01
        autoPaddingEnabled: false
        blurEnabled: true
        blur: 1.0
        blurMax: 48
        saturation: 0.25 + 0.18 * bg.effectiveKiai
        brightness: -0.18 + 0.05 * bg.effectiveKiai

        Behavior on saturation {
            enabled: !Motion.reduceMotion
            NumberAnimation { duration: 360; easing.type: Easing.OutCubic }
        }
        Behavior on brightness {
            enabled: !Motion.reduceMotion
            NumberAnimation { duration: 360; easing.type: Easing.OutCubic }
        }

        Behavior on opacity {
            NumberAnimation { duration: Motion.durationColor; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
        }
    }

    // Subtle bass-reactive & Kiai ambient bloom (soft full-bleed wash without hard circular edges)
    Rectangle {
        anchors.fill: parent
        color: bg.accentColor
        opacity: 0.10 * bg.effectiveEnergy + 0.055 * bg.effectiveKiai
        visible: opacity > 0.005

        Behavior on opacity {
            enabled: !Motion.reduceMotion
            NumberAnimation { duration: 120; easing.type: Easing.OutCubic }
        }
    }

    // Adaptive iOS-style contrast scrim: stays rich & open on dark covers (~0.40) and gently deepens
    // on bright/pastel covers (up to ~0.58) so white lyrics always retain effortless legibility.
    readonly property real accentLuma: 0.2126 * accentColor.r + 0.7152 * accentColor.g + 0.0722 * accentColor.b
    Rectangle {
        anchors.fill: parent
        color: Theme.darkPalette.bgWindow
        opacity: bg.hasArt ? (0.40 + Math.max(0.0, bg.accentLuma - 0.35) * 0.28) : 0.30

        Behavior on opacity {
            NumberAnimation { duration: Motion.durationColor; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
        }
    }
}
