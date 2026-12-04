// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import Opus.Design

/// GPU GLSL Shader visual theme ("Prism Shader"): hardware-accelerated iridescent audio-reactive
/// polar-wave plasma corona (`prism_aura.frag.qsb`) framing a floating circular album artwork with
/// independent rotation speed & CW/CCW direction. Respects Motion.reduceMotion cleanly.
Item {
    id: prism

    property url source
    property color accentColor: Theme.darkPalette.accent
    property bool playing: false
    property bool active: true
    property real playbackRate: 1.0
    property var bands: []
    property real rmsLevel: 0.0
    property real beatPulse: 0.0
    property real beatIntensity: 1.0
    property real colorSaturation: 1.0
    property real outerRotationSpeed: 1.0
    property int outerRotationDirection: -1
    property real coverRotationSpeed: 0.0
    property int coverRotationDirection: 1

    signal clicked()
    signal doubleClicked()

    readonly property real artDiameter: Math.max(120, Math.round(Math.min(width, height) * 0.72))

    property real shaderTime: 0.0
    property real bassVal: 0.0
    property real midVal: 0.0
    property real highVal: 0.0
    property real coverAngle: 0.0
    property real coverVel: 0.0

    FrameAnimation {
        running: prism.active && prism.visible && !Motion.reduceMotion
        onTriggered: {
            const dt = Math.min(0.05, Math.max(0.001, frameTime));
            const outerDir = prism.outerRotationDirection >= 0 ? 1.0 : -1.0;
            const speedMul = Math.max(0.0, prism.outerRotationSpeed);
            const flow = prism.playing ? (1.15 * Math.max(0.25, prism.playbackRate) * speedMul) : (0.18 * speedMul);
            prism.shaderTime += dt * flow * outerDir;

            let b = prism.rmsLevel;
            let m = prism.rmsLevel * 0.8;
            let h = prism.rmsLevel * 0.5;
            const arr = prism.bands;
            if (prism.playing && arr && arr.length >= 24) {
                b = (Number(arr[0]) + Number(arr[1]) + Number(arr[2]) + Number(arr[3])) * 0.25;
                m = (Number(arr[8]) + Number(arr[9]) + Number(arr[10]) + Number(arr[11])) * 0.25;
                h = (Number(arr[18]) + Number(arr[19]) + Number(arr[20]) + Number(arr[21])) * 0.25;
            } else if (!prism.playing) {
                b = 0.0;
                m = 0.0;
                h = 0.0;
            }
            const k = 1.0 - Math.exp(-dt * 12.0);
            prism.bassVal += (Math.max(0.0, Math.min(1.0, b)) - prism.bassVal) * k;
            prism.midVal += (Math.max(0.0, Math.min(1.0, m)) - prism.midVal) * k;
            prism.highVal += (Math.max(0.0, Math.min(1.0, h)) - prism.highVal) * k;

            const cDir = prism.coverRotationDirection < 0 ? -1.0 : 1.0;
            const targetVel = (prism.playing && prism.coverRotationSpeed > 0.005)
                ? (18.0 * Math.max(0.25, prism.playbackRate) * prism.coverRotationSpeed * cDir)
                : 0.0;
            prism.coverVel += (targetVel - prism.coverVel) * (1.0 - Math.exp(-dt * 3.6));
            if (Math.abs(targetVel) < 0.01 && Math.abs(prism.coverVel) < 0.12)
                prism.coverVel = 0.0;
            if (prism.coverVel !== 0.0) {
                let a = (prism.coverAngle + prism.coverVel * dt) % 360.0;
                if (a < 0.0)
                    a += 360.0;
                prism.coverAngle = a;
            } else if (prism.coverRotationSpeed <= 0.005 && prism.coverAngle !== 0.0) {
                const delta = prism.coverAngle > 180.0 ? (360.0 - prism.coverAngle) : -prism.coverAngle;
                prism.coverAngle = Math.abs(delta) < 0.25
                    ? 0.0
                    : (prism.coverAngle + delta * (1.0 - Math.exp(-dt * 6.5)) + 360.0) % 360.0;
            }
        }
    }

    Spring {
        id: playSpring
        spec: Motion.smooth
        target: prism.playing ? 1.0 : 0.0
    }

    // Hardware-accelerated GPU GLSL fragment shader plasma & harmonic prism ring
    ShaderEffect {
        anchors.centerIn: parent
        width: Math.round(prism.artDiameter * 1.92)
        height: width
        visible: !Motion.reduceMotion
        fragmentShader: "qrc:/opus/shaders/prism_aura.frag.qsb"

        property real uTime: prism.shaderTime
        property real uBass: prism.bassVal
        property real uMid: prism.midVal
        property real uHigh: prism.highVal
        property real uBeat: Math.min(1.4, prism.beatPulse * Math.max(0.0, prism.beatIntensity))
        property real uSaturation: prism.colorSaturation
        property color uAccent: prism.accentColor
    }

    // Floating circular album artwork core
    Item {
        anchors.centerIn: parent
        width: prism.artDiameter
        height: prism.artDiameter
        transformOrigin: Item.Center
        scale: Motion.reduceMotion
            ? 1.0
            : ((0.94 + playSpring.value * 0.06) * (1.0 + prism.beatPulse * 0.022 * Math.min(1.5, prism.beatIntensity)))

        Artwork {
            anchors.fill: parent
            radius: width / 2
            crossfade: true
            forceDarkPlaceholder: true
            source: prism.source
            transformOrigin: Item.Center
            rotation: Motion.reduceMotion ? 0 : prism.coverAngle
        }

        Rectangle {
            anchors.fill: parent
            radius: width / 2
            antialiasing: true
            color: "transparent"
            border.width: 2
            border.color: Qt.rgba(1, 1, 1, 0.24 + (Motion.reduceMotion ? 0.0 : prism.beatPulse * 0.30))
        }

        MouseArea {
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            onClicked: prism.clicked()
            onDoubleClicked: prism.doubleClicked()
        }
    }
}
