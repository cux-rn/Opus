// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import Opus.Design

/// Hardware-accelerated quad-mode audio visualizer for the Now Playing stage:
/// - "spectrum": 32-band logarithmic FFT spectrum tinted with the OKLab cover accent color.
/// - "mirrored": 32-band symmetric vertical mirrored ribbon spectrum around a glowing center axis.
/// - "oscilloscope": 64-point trigger-stabilized real-time waveform trace from the wait-free audio tap.
/// - "vu": Studio dual-channel horizontal L/R RMS + peak-pip VU meter with live phase readout.
/// Click to cycle Spectrum -> Mirrored -> Oscilloscope -> Studio VU. Hides automatically on Reduce Motion.
Item {
    id: viz

    property var bands: []
    property var oscilloscope: []
    property real leftPeak: 0.0
    property real rightPeak: 0.0
    property real leftRms: 0.0
    property real rightRms: 0.0
    property real peakDb: -60.0
    property real correlation: 0.0
    property string mode: "spectrum"
    property color accentColor: Theme.darkPalette.accent
    property bool active: true
    property bool kiaiBoost: false

    visible: active && !Motion.reduceMotion
    implicitHeight: 32

    // Mode 1: 32-band logarithmic FFT spectrum
    Row {
        id: barRow
        visible: viz.mode === "spectrum"
        anchors.fill: parent
        spacing: Theme.spacing.s4

        Repeater {
            model: 32

            delegate: Item {
                id: slot
                required property int index
                readonly property real level: {
                    if (!viz.bands || slot.index >= viz.bands.length)
                        return 0.0;
                    const v = Number(viz.bands[slot.index]);
                    return isFinite(v) ? Math.max(0.0, Math.min(1.0, v)) : 0.0;
                }

                width: Math.max(2, (barRow.width - 31 * barRow.spacing) / 32)
                height: barRow.height

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    readonly property real boosted: viz.kiaiBoost ? Math.min(1.0, slot.level * 1.18 + 0.04) : slot.level
                    height: Math.max(3, Math.round(slot.height * (0.08 + 0.92 * boosted)))
                    radius: Math.min(width / 2, Theme.radius.r4)
                    opacity: (viz.kiaiBoost ? 0.42 : 0.30) + 0.58 * boosted

                    gradient: Gradient {
                        GradientStop { position: 0.0; color: Qt.lighter(viz.accentColor, viz.kiaiBoost ? 1.55 : 1.35) }
                        GradientStop { position: 1.0; color: viz.accentColor }
                    }
                }
            }
        }
    }

    // Mode 2: 32-band symmetric mirrored ribbon spectrum (Opus signature)
    Item {
        id: mirrorLayer
        visible: viz.mode === "mirrored"
        anchors.fill: parent

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            height: 1
            color: Qt.rgba(viz.accentColor.r, viz.accentColor.g, viz.accentColor.b, 0.32)
        }

        Row {
            id: mirrorRow
            anchors.fill: parent
            spacing: Theme.spacing.s4

            Repeater {
                model: 32

                delegate: Item {
                    id: mSlot
                    required property int index
                    readonly property real level: {
                        if (!viz.bands || mSlot.index >= viz.bands.length)
                            return 0.0;
                        const v = Number(viz.bands[mSlot.index]);
                        return isFinite(v) ? Math.max(0.0, Math.min(1.0, v)) : 0.0;
                    }

                    width: Math.max(2, (mirrorRow.width - 31 * mirrorRow.spacing) / 32)
                    height: mirrorRow.height

                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        readonly property real boosted: viz.kiaiBoost ? Math.min(1.0, mSlot.level * 1.18 + 0.05) : mSlot.level
                        height: Math.max(4, Math.round(mSlot.height * (0.12 + 0.88 * boosted)))
                        radius: Math.min(width / 2, Theme.radius.r4)
                        opacity: (viz.kiaiBoost ? 0.46 : 0.34) + 0.58 * boosted

                        gradient: Gradient {
                            GradientStop { position: 0.0; color: Qt.lighter(viz.accentColor, 1.5) }
                            GradientStop { position: 0.5; color: viz.accentColor }
                            GradientStop { position: 1.0; color: Qt.lighter(viz.accentColor, 1.5) }
                        }
                    }
                }
            }
        }
    }

    // Mode 3: 64-point trigger-stabilized time-domain oscilloscope (pure SceneGraph, 60 FPS GPU)
    Item {
        id: oscLayer
        visible: viz.mode === "oscilloscope"
        anchors.fill: parent

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            height: 1
            color: Qt.rgba(1, 1, 1, 0.14)
        }

        Row {
            id: oscRow
            anchors.fill: parent
            spacing: Theme.spacing.s2

            Repeater {
                model: 64

                delegate: Item {
                    id: oscSlot
                    required property int index
                    readonly property real sample: {
                        if (!viz.oscilloscope || oscSlot.index >= viz.oscilloscope.length)
                            return 0.0;
                        const v = Number(viz.oscilloscope[oscSlot.index]);
                        return isFinite(v) ? Math.max(-1.0, Math.min(1.0, v)) : 0.0;
                    }
                    readonly property real mag: Math.abs(sample)

                    width: Math.max(2, (oscRow.width - 63 * oscRow.spacing) / 64)
                    height: oscRow.height

                    Rectangle {
                        readonly property real midY: oscSlot.height * 0.5
                        readonly property real amp: Math.max(1.5, oscSlot.mag * (midY - 2) * (viz.kiaiBoost ? 1.18 : 1.0))
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: Math.max(2, oscSlot.width)
                        height: Math.max(3, Math.round(amp))
                        y: oscSlot.sample >= 0 ? Math.max(1, Math.round(midY - height)) : Math.round(midY)
                        radius: Math.min(width / 2, Theme.radius.r4)
                        color: Qt.lighter(viz.accentColor, 1.25)
                        opacity: 0.35 + 0.60 * Math.min(1.0, oscSlot.mag * 1.4)
                    }
                }
            }
        }
    }

    // Mode 4: Studio dual-channel horizontal L/R RMS + peak-pip VU meter (Opus signature)
    Item {
        id: vuLayer
        visible: viz.mode === "vu"
        anchors.fill: parent

        Column {
            anchors.left: parent.left
            anchors.right: vuReadout.left
            anchors.rightMargin: Theme.spacing.s8
            anchors.verticalCenter: parent.verticalCenter
            spacing: Theme.spacing.s4

            Repeater {
                model: [
                    { ch: "L", rms: viz.leftRms, peak: viz.leftPeak },
                    { ch: "R", rms: viz.rightRms, peak: viz.rightPeak }
                ]

                delegate: Item {
                    id: vuRow
                    required property var modelData
                    readonly property real rmsClamped: Math.max(0.0, Math.min(1.0, Number(vuRow.modelData.rms)))
                    readonly property real peakClamped: Math.max(0.0, Math.min(1.0, Number(vuRow.modelData.peak)))

                    width: parent.width
                    height: 11

                    Label {
                        id: chLbl
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        width: 12
                        text: vuRow.modelData.ch
                        textStyle: Theme.typography.micro
                        color: Theme.darkPalette.labelSecondary
                    }

                    Rectangle {
                        id: trackBg
                        anchors.left: chLbl.right
                        anchors.leftMargin: Theme.spacing.s4
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        height: 6
                        radius: 3
                        color: Qt.rgba(1, 1, 1, 0.14)

                        // RMS fill bar
                        Rectangle {
                            anchors.left: parent.left
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            width: Math.max(vuRow.rmsClamped > 0.005 ? 4 : 0, Math.round(parent.width * vuRow.rmsClamped))
                            radius: 3
                            gradient: Gradient {
                                orientation: Gradient.Horizontal
                                GradientStop { position: 0.0; color: viz.accentColor }
                                GradientStop { position: 0.85; color: Qt.lighter(viz.accentColor, 1.35) }
                                GradientStop { position: 1.0; color: Theme.darkPalette.warning }
                            }
                        }

                        // Peak-hold pip
                        Rectangle {
                            visible: vuRow.peakClamped > 0.01
                            anchors.verticalCenter: parent.verticalCenter
                            x: Math.max(0, Math.min(parent.width - width, Math.round(parent.width * vuRow.peakClamped) - 2))
                            width: 3
                            height: 8
                            radius: 1.5
                            color: vuRow.peakClamped >= 0.96
                                   ? Theme.darkPalette.danger
                                   : (vuRow.peakClamped >= 0.88 ? Theme.darkPalette.warning : "#ffffff")
                        }
                    }
                }
            }
        }

        Column {
            id: vuReadout
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            spacing: 0

            Label {
                anchors.right: parent.right
                text: viz.peakDb <= -59.5 ? "−∞ dB" : (viz.peakDb.toFixed(1) + " dB")
                textStyle: Theme.typography.micro
                tabularNumbers: true
                color: viz.peakDb >= -0.3 ? Theme.darkPalette.danger : Theme.darkPalette.labelPrimary
            }
            Label {
                anchors.right: parent.right
                text: "Φ " + (viz.correlation >= 0 ? "+" : "−") + Math.abs(viz.correlation).toFixed(2)
                textStyle: Theme.typography.micro
                tabularNumbers: true
                color: viz.correlation < 0 ? Theme.darkPalette.warning : Theme.darkPalette.labelSecondary
            }
        }
    }

    MouseArea {
        anchors.fill: parent
        cursorShape: Qt.PointingHandCursor
        onClicked: {
            if (viz.mode === "spectrum")
                viz.mode = "mirrored";
            else if (viz.mode === "mirrored")
                viz.mode = "oscilloscope";
            else if (viz.mode === "oscilloscope")
                viz.mode = "vu";
            else
                viz.mode = "spectrum";
        }
    }
}
