// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Shapes
import Opus.Design

/// Hi-Fi Vinyl Turntable cover presentation (optional Now Playing cover style alongside Rounded Square
/// and Beat Orb):
/// - 180g obsidian micro-grooved vinyl platter with fixed anisotropic satin light sheen.
/// - Smooth 33 1/3 RPM inertia-damped rotation (accelerates on play, coasts gently on pause).
/// - Spinning circular center record label (album artwork or Opus brand default emblem) + machined spindle.
/// - Articulated brushed-metal tonearm swinging gracefully onto the spinning record when playing.
/// Respects Motion.reduceMotion cleanly.
Item {
    id: vinyl

    property url source
    property color accentColor: Theme.darkPalette.accent
    property bool playing: false
    property bool active: true
    property real playbackRate: 1.0
    property real rotationSpeed: 1.0
    property int rotationDirection: 1
    property real beatPulse: 0.0
    property real beatIntensity: 1.0
    property real colorSaturation: 1.0

    signal clicked()
    signal doubleClicked()

    readonly property real discDiameter: Math.max(120, Math.round(Math.min(width, height) * 0.94))
    readonly property real labelDiameter: Math.round(discDiameter * 0.62)

    // Smooth inertia-damped turntable physics (~33 1/3 RPM felt at an elegant visual 20 deg/sec base)
    property real discAngle: 0.0
    property real currentDegPerSec: 0.0

    FrameAnimation {
        running: vinyl.active && vinyl.visible && !Motion.reduceMotion
            && (vinyl.playing || Math.abs(vinyl.currentDegPerSec) > 0.15)
        onTriggered: {
            const dtSec = Math.min(0.05, Math.max(0.001, frameTime));
            const dir = vinyl.rotationDirection < 0 ? -1.0 : 1.0;
            const targetSpeed = vinyl.playing
                ? (22.0 * Math.max(0.25, vinyl.playbackRate) * Math.max(0.0, vinyl.rotationSpeed) * dir)
                : 0.0;
            const rateK = Math.abs(targetSpeed) > Math.abs(vinyl.currentDegPerSec) ? 3.8 : 2.6;
            vinyl.currentDegPerSec += (targetSpeed - vinyl.currentDegPerSec) * (1.0 - Math.exp(-dtSec * rateK));
            if (!vinyl.playing && Math.abs(vinyl.currentDegPerSec) < 0.15) {
                vinyl.currentDegPerSec = 0.0;
            }
            let nextA = (vinyl.discAngle + vinyl.currentDegPerSec * dtSec) % 360.0;
            if (nextA < 0.0)
                nextA += 360.0;
            vinyl.discAngle = nextA;
        }
    }

    // Play/pause spring lift & articulated tonearm swing angle
    Spring {
        id: playSpring
        spec: Motion.smooth
        target: vinyl.playing ? 1.0 : 0.0
    }

    // Feathered radial ambient glow breathing softly beneath the vinyl platter (zero hard ring edge!).
    // Geometry stays static so Shape.CurveRenderer never re-tessellates on beat frames; beat pulse
    // drives cheap GPU scale & opacity transforms instead.
    Shape {
        id: vinylAura
        readonly property real pulseAmt: Motion.reduceMotion ? 0.0 : (vinyl.beatPulse * Math.min(1.5, vinyl.beatIntensity))
        readonly property color glowTint: Qt.hsla(
            vinyl.accentColor.hslHue >= 0 ? vinyl.accentColor.hslHue : 0.92,
            Math.min(1.0, Math.max(0.20, vinyl.accentColor.hslSaturation * vinyl.colorSaturation)),
            Math.min(0.70, Math.max(0.46, vinyl.accentColor.hslLightness)),
            1.0)

        anchors.centerIn: platterRoot
        width: Math.round(vinyl.discDiameter * 1.38)
        height: width
        transformOrigin: Item.Center
        scale: 1.0 + pulseAmt * 0.058
        opacity: Math.min(1.0, 0.35 + playSpring.value * 0.22 + pulseAmt * 0.36)
        preferredRendererType: Shape.CurveRenderer
        visible: !Motion.reduceMotion || playSpring.value > 0.01

        ShapePath {
            strokeColor: "transparent"
            fillGradient: RadialGradient {
                centerX: vinylAura.width * 0.5
                centerY: vinylAura.height * 0.5
                centerRadius: vinylAura.width * 0.5
                focalX: vinylAura.width * 0.5
                focalY: vinylAura.height * 0.5
                GradientStop { position: 0.62; color: Qt.rgba(vinylAura.glowTint.r, vinylAura.glowTint.g, vinylAura.glowTint.b, 0.46) }
                GradientStop { position: 0.80; color: Qt.rgba(vinylAura.glowTint.r, vinylAura.glowTint.g, vinylAura.glowTint.b, 0.19) }
                GradientStop { position: 1.00; color: Qt.rgba(vinylAura.glowTint.r, vinylAura.glowTint.g, vinylAura.glowTint.b, 0.0) }
            }
            PathAngleArc {
                centerX: vinylAura.width * 0.5
                centerY: vinylAura.height * 0.5
                radiusX: vinylAura.width * 0.5
                radiusY: vinylAura.height * 0.5
                startAngle: 0
                sweepAngle: 360
            }
        }
    }

    // Main turntable platter assembly
    Item {
        id: platterRoot
        anchors.centerIn: parent
        width: vinyl.discDiameter
        height: vinyl.discDiameter
        transformOrigin: Item.Center
        scale: Motion.reduceMotion
            ? 1.0
            : ((0.96 + playSpring.value * 0.04) * (1.0 + vinyl.beatPulse * 0.008 * Math.min(1.5, vinyl.beatIntensity)))

        // Deep contact shadow beneath the vinyl platter
        Rectangle {
            anchors.fill: parent
            anchors.topMargin: Theme.spacing.s8 + playSpring.value * Theme.spacing.s8
            radius: width / 2
            color: Theme.darkPalette.shadow
            opacity: 0.42 + playSpring.value * 0.24
            scale: 0.97
        }

        // 180g obsidian vinyl body (machined outer bevel + subtle dark radial depth)
        Rectangle {
            id: vinylBase
            anchors.fill: parent
            radius: width / 2
            antialiasing: true
            color: "#111116"
            border.width: 2
            border.color: Qt.rgba(1, 1, 1, 0.12)

            // Subtle concentric pressed vinyl micro-grooves
            Repeater {
                model: [0.95, 0.90, 0.85, 0.80, 0.75, 0.70]

                delegate: Rectangle {
                    required property real modelData
                    anchors.centerIn: parent
                    width: Math.round(vinylBase.width * modelData)
                    height: width
                    radius: width / 2
                    antialiasing: true
                    color: "transparent"
                    border.width: 1
                    border.color: Qt.rgba(1, 1, 1, modelData === 0.70 ? 0.10 : 0.045)
                }
            }
        }

        // Fixed anisotropic dual-wedge vinyl satin sheen (stays stationary in light while disc spins underneath)
        Item {
            anchors.fill: parent
            opacity: 0.22

            Shape {
                anchors.fill: parent
                preferredRendererType: Shape.CurveRenderer

                ShapePath {
                    strokeColor: "transparent"
                    fillGradient: RadialGradient {
                        centerX: platterRoot.width * 0.5
                        centerY: platterRoot.height * 0.5
                        centerRadius: platterRoot.width * 0.5
                        focalX: platterRoot.width * 0.5
                        focalY: platterRoot.height * 0.5
                        GradientStop { position: 0.58; color: "transparent" }
                        GradientStop { position: 0.78; color: Qt.rgba(1, 1, 1, 0.55) }
                        GradientStop { position: 0.98; color: Qt.rgba(1, 1, 1, 0.18) }
                        GradientStop { position: 1.00; color: "transparent" }
                    }
                    PathMove { x: platterRoot.width * 0.5; y: platterRoot.height * 0.5 }
                    PathAngleArc {
                        centerX: platterRoot.width * 0.5
                        centerY: platterRoot.height * 0.5
                        radiusX: platterRoot.width * 0.49
                        radiusY: platterRoot.height * 0.49
                        startAngle: -56
                        sweepAngle: 34
                    }
                    PathLine { x: platterRoot.width * 0.5; y: platterRoot.height * 0.5 }
                }

                ShapePath {
                    strokeColor: "transparent"
                    fillGradient: RadialGradient {
                        centerX: platterRoot.width * 0.5
                        centerY: platterRoot.height * 0.5
                        centerRadius: platterRoot.width * 0.5
                        focalX: platterRoot.width * 0.5
                        focalY: platterRoot.height * 0.5
                        GradientStop { position: 0.58; color: "transparent" }
                        GradientStop { position: 0.78; color: Qt.rgba(1, 1, 1, 0.45) }
                        GradientStop { position: 0.98; color: Qt.rgba(1, 1, 1, 0.14) }
                        GradientStop { position: 1.00; color: "transparent" }
                    }
                    PathMove { x: platterRoot.width * 0.5; y: platterRoot.height * 0.5 }
                    PathAngleArc {
                        centerX: platterRoot.width * 0.5
                        centerY: platterRoot.height * 0.5
                        radiusX: platterRoot.width * 0.49
                        radiusY: platterRoot.height * 0.49
                        startAngle: 124
                        sweepAngle: 34
                    }
                    PathLine { x: platterRoot.width * 0.5; y: platterRoot.height * 0.5 }
                }
            }
        }

        // Spinning center record label (album artwork or bespoke Opus default cover)
        Item {
            id: labelSpinner
            anchors.centerIn: parent
            width: vinyl.labelDiameter
            height: vinyl.labelDiameter
            transformOrigin: Item.Center
            rotation: Motion.reduceMotion ? 0 : vinyl.discAngle

            Artwork {
                anchors.fill: parent
                radius: width / 2
                crossfade: true
                forceDarkPlaceholder: true
                source: vinyl.source
            }

            // Crisp metallic label rim ring
            Rectangle {
                anchors.fill: parent
                radius: width / 2
                antialiasing: true
                color: "transparent"
                border.width: 2
                border.color: Qt.rgba(1, 1, 1, 0.24)
            }

            // Inner pressing ring around spindle
            Rectangle {
                anchors.centerIn: parent
                width: Math.max(22, Math.round(parent.width * 0.16))
                height: width
                radius: width / 2
                antialiasing: true
                color: "transparent"
                border.width: 1
                border.color: Qt.rgba(1, 1, 1, 0.22)
            }

            // Machined brushed-metal center turntable spindle
            Rectangle {
                anchors.centerIn: parent
                width: Math.max(10, Math.round(parent.width * 0.068))
                height: width
                radius: width / 2
                antialiasing: true
                color: "#18181f"
                border.width: 2
                border.color: Qt.rgba(0.92, 0.93, 0.97, 0.82)
            }
        }

        // Click / double-click interaction
        MouseArea {
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            onClicked: vinyl.clicked()
            onDoubleClicked: vinyl.doubleClicked()
        }
    }

    // Articulated Hi-Fi brushed-metal tonearm pivoted at top-right (swings onto record when playing)
    Item {
        id: tonearmPivot
        readonly property real armLen: Math.round(vinyl.discDiameter * 0.44)
        readonly property real pivotSize: Math.max(22, Math.round(vinyl.discDiameter * 0.10))
        x: Math.round(platterRoot.x + platterRoot.width - pivotSize * 0.42)
        y: Math.round(platterRoot.y - pivotSize * 0.05)
        width: pivotSize
        height: pivotSize
        z: 2

        // Rotating arm assembly (0 deg = parked neatly off the record; 24 deg = tracking vinyl grooves)
        Item {
            id: armSwing
            anchors.centerIn: parent
            width: 1
            height: 1
            rotation: Motion.reduceMotion ? (vinyl.playing ? 24 : 0) : (playSpring.value * 24.0)

            // Main brushed aluminum tonearm shaft
            Rectangle {
                x: -2.5
                y: 0
                width: 5
                height: Math.round(tonearmPivot.armLen * 0.76)
                radius: 2.5
                antialiasing: true
                gradient: Gradient {
                    orientation: Gradient.Horizontal
                    GradientStop { position: 0.0; color: "#a4a8b4" }
                    GradientStop { position: 0.45; color: "#f2f4fa" }
                    GradientStop { position: 1.0; color: "#767a86" }
                }
            }

            // Angled lower headshell neck & cartridge
            Item {
                x: 0
                y: Math.round(tonearmPivot.armLen * 0.74)
                rotation: 18

                Rectangle {
                    x: -2
                    y: -2
                    width: 4
                    height: Math.round(tonearmPivot.armLen * 0.24)
                    radius: 2
                    antialiasing: true
                    color: "#d4d8e4"
                }

                // Machined headshell cartridge body with subtle accent stylus indicator
                Rectangle {
                    x: -6
                    y: Math.round(tonearmPivot.armLen * 0.20)
                    width: 12
                    height: 20
                    radius: 3
                    antialiasing: true
                    color: "#22242c"
                    border.width: 1
                    border.color: Qt.rgba(1, 1, 1, 0.34)

                    Rectangle {
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.bottom: parent.bottom
                        anchors.bottomMargin: 3
                        width: 6
                        height: 3
                        radius: 1.5
                        color: vinyl.playing ? vinyl.accentColor : Theme.darkPalette.labelTertiary
                    }
                }
            }
        }

        // Machined metallic tonearm pivot bearing hub
        Rectangle {
            anchors.fill: parent
            radius: width / 2
            antialiasing: true
            color: "#24262f"
            border.width: 2
            border.color: Qt.rgba(0.90, 0.92, 0.98, 0.48)

            Rectangle {
                anchors.centerIn: parent
                width: Math.round(parent.width * 0.44)
                height: width
                radius: width / 2
                color: "#d9dde8"
            }
        }
    }
}
