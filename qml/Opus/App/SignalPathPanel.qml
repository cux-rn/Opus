// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import Opus.Design

/// Live audio signal chain (DESIGN_SYSTEM §9.7): source -> decoder -> active DSP -> output,
/// with an honest Bit-perfect / Processed status header.
Item {
    id: panel

    required property Item backdrop
    property bool open: false
    property var levelHistory: {
        const arr = [];
        for (let i = 0; i < 36; ++i)
            arr.push({ rms: 0.0, peak: 0.0 });
        return arr;
    }

    Timer {
        interval: 160
        repeat: true
        running: panel.open && PlaybackController.hasTrack && PlaybackController.playing
        onTriggered: {
            const rms = Math.max(0.0, Math.min(1.0, (PlaybackController.meterLeftRms + PlaybackController.meterRightRms) * 0.5));
            const peak = Math.max(0.0, Math.min(1.0, Math.max(PlaybackController.meterLeftPeak, PlaybackController.meterRightPeak)));
            const next = panel.levelHistory.slice(1);
            next.push({ rms: rms, peak: peak });
            panel.levelHistory = next;
        }
    }

    visible: sheet.opacity > 0.005 || slide.value < 0.995
    implicitHeight: content.implicitHeight + 2 * Theme.spacing.s20
    focus: open
    Keys.onEscapePressed: panel.open = false

    function nodeTitle(kind: string): string {
        if (kind === "source")
            return qsTr("Source");
        if (kind === "decoder")
            return qsTr("Decoder");
        if (kind === "hdcd")
            return qsTr("HDCD Decoder");
        if (kind === "silence")
            return qsTr("Auto Silence Trimmer");
        if (kind === "replaygain")
            return qsTr("ReplayGain");
        if (kind === "hitsound")
            return qsTr("osu! Hitsounds");
        if (kind === "speed")
            return PlaybackController.preservePitch ? qsTr("Time Stretch") : qsTr("Speed & Resampler");
        if (kind === "eq")
            return qsTr("Parametric Equalizer");
        if (kind === "convolver")
            return qsTr("Convolution (IR)");
        if (kind === "crossfeed")
            return qsTr("Headphone Crossfeed");
        if (kind === "resample")
            return qsTr("Output Resampler");
        if (kind === "dsd")
            return qsTr("PCM → DSD Modulator");
        if (kind === "limiter")
            return qsTr("True-Peak Limiter");
        if (kind === "dither")
            return qsTr("Output Dither");
        if (kind === "volume")
            return qsTr("Digital Volume");
        if (kind === "dualoutput")
            return qsTr("Secondary Output");
        return qsTr("Audio Output");
    }

    function nodeIcon(kind: string): string {
        if (kind === "source")
            return "songs";
        if (kind === "speed")
            return "speed";
        if (kind === "eq")
            return "eq";
        if (kind === "volume")
            return "volume";
        return "signal";
    }

    Spring {
        id: slide
        spec: Motion.smooth
        target: panel.open ? 0 : 1
    }

    Item {
        id: sheet
        anchors.fill: parent
        opacity: panel.open ? 1.0 : 0.0
        transformOrigin: Item.Right
        scale: Motion.reduceMotion ? 1.0 : (1.0 - slide.value * 0.028)
        transform: Translate { x: Motion.reduceMotion ? 0 : slide.value * Theme.spacing.s20 }

        Behavior on opacity {
            NumberAnimation {
                duration: Motion.reduceMotion ? 0 : (panel.open ? Motion.durationShort : Motion.durationMicro)
                easing.type: Easing.BezierSpline
                easing.bezierCurve: panel.open ? Motion.easeStandard : Motion.easeExit
            }
        }

        Material {
            anchors.fill: parent
            backdrop: panel.backdrop
            spec: Theme.material.thick
            radius: Theme.radius.r20
        }

        Flickable {
            id: sigFlick
            anchors.fill: parent
            anchors.margins: Theme.spacing.s20
            contentWidth: width
            contentHeight: content.implicitHeight
            clip: true
            interactive: false
            boundsBehavior: Flickable.StopAtBounds

            WheelScroller {
                flickable: sigFlick
            }

            Column {
                id: content
                width: sigFlick.width
                spacing: Theme.spacing.s16

            // Header + bit-perfect status + close button
            Column {
                width: parent.width
                spacing: Theme.spacing.s4

                Item {
                    width: parent.width
                    height: Math.max(sigTitleLbl.implicitHeight, 28)

                    Row {
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s8

                        Label {
                            id: sigTitleLbl
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("Signal Path")
                            textStyle: Theme.typography.title2
                        }

                        Rectangle {
                            anchors.verticalCenter: parent.verticalCenter
                            visible: PlaybackController.hasTrack
                            width: statusLabel.implicitWidth + 2 * Theme.spacing.s8
                            height: statusLabel.implicitHeight + Theme.spacing.s4
                            radius: Theme.radius.r4
                            color: Theme.color.surfaceSunken

                            Label {
                                id: statusLabel
                                anchors.centerIn: parent
                                text: PlaybackController.bitPerfect ? qsTr("Bit-perfect") : qsTr("Processed")
                                textStyle: Theme.typography.captionStrong
                                color: PlaybackController.bitPerfect ? Theme.color.success : Theme.color.labelSecondary
                            }
                        }
                    }

                    IconButton {
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        width: 28
                        height: 28
                        iconSize: 16
                        iconName: "close"
                        iconColor: Theme.color.labelSecondary
                        accessibleName: qsTr("Close")
                        onClicked: panel.open = false
                    }
                }

                Label {
                    width: parent.width
                    wrapMode: Text.WordWrap
                    elide: Text.ElideNone
                    text: !PlaybackController.hasTrack
                        ? qsTr("Play a song to inspect the live audio chain.")
                        : PlaybackController.bitPerfect
                        ? qsTr("No DSP or system mixing. Audio reaches the device bit-for-bit.")
                        : qsTr("Audio is processed by volume, speed, or the Windows mixer.")
                    textStyle: Theme.typography.callout
                    color: Theme.color.labelSecondary
                }
            }

            // Vertical chain of active nodes
            Column {
                width: parent.width
                visible: PlaybackController.hasTrack
                spacing: Theme.spacing.s4

                Repeater {
                    model: PlaybackController.signalPath

                    delegate: Item {
                        id: nodeRow
                        required property int index
                        required property var modelData
                        readonly property bool isLast: index === PlaybackController.signalPath.length - 1

                        width: parent.width
                        height: 48

                        // Vertical connector line to the next node
                        Rectangle {
                            visible: !nodeRow.isLast
                            x: 15
                            y: 30
                            width: 2
                            height: 22
                            radius: 1
                            color: Theme.color.fillTrack
                        }

                        // Node badge
                        Rectangle {
                            id: dot
                            x: 0
                            anchors.verticalCenter: parent.verticalCenter
                            width: 32
                            height: 32
                            radius: width / 2
                            color: nodeRow.modelData.processed ? Theme.color.fillSelected : Theme.color.surfaceSunken

                            Icon {
                                anchors.centerIn: parent
                                name: panel.nodeIcon(nodeRow.modelData.kind)
                                size: 16
                                color: nodeRow.modelData.processed
                                    ? Theme.color.accent
                                    : (nodeRow.isLast && PlaybackController.bitPerfect
                                        ? Theme.color.success : Theme.color.labelPrimary)
                            }
                        }

                        Column {
                            anchors.left: dot.right
                            anchors.leftMargin: Theme.spacing.s12
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: Theme.spacing.s2

                            Label {
                                width: parent.width
                                text: panel.nodeTitle(nodeRow.modelData.kind)
                                textStyle: Theme.typography.calloutStrong
                            }
                            Label {
                                width: parent.width
                                content: true
                                text: nodeRow.modelData.detail
                                textStyle: Theme.typography.caption
                                tabularNumbers: true
                                color: Theme.color.labelSecondary
                            }
                        }
                    }
                }
            }

            // Live wait-free stereo RMS & Peak level meter (-60..0 dBFS)
            Rectangle {
                width: parent.width
                visible: PlaybackController.hasTrack
                height: meterCol.implicitHeight + 2 * Theme.spacing.s12
                radius: Theme.radius.r12
                color: Theme.color.surfaceSunken

                Column {
                    id: meterCol
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.rightMargin: Theme.spacing.s12
                    spacing: Theme.spacing.s8

                    Item {
                        width: parent.width
                        height: meterTitle.implicitHeight

                        Label {
                            id: meterTitle
                            anchors.left: parent.left
                            text: qsTr("Output Level")
                            textStyle: Theme.typography.captionStrong
                            color: Theme.color.labelSecondary
                        }
                        Label {
                            anchors.right: parent.right
                            text: PlaybackController.meterPeakDb <= -59.5
                                ? "−∞ dBFS"
                                : (PlaybackController.meterPeakDb.toFixed(1) + " dBFS")
                            textStyle: Theme.typography.caption
                            tabularNumbers: true
                            color: PlaybackController.meterPeakDb >= -0.5
                                ? Theme.color.danger
                                : (PlaybackController.meterPeakDb >= -6.0
                                    ? Theme.color.warning : Theme.color.labelSecondary)
                        }
                    }

                    Repeater {
                        model: [
                            { ch: "L", rms: PlaybackController.meterLeftRms, peak: PlaybackController.meterLeftPeak },
                            { ch: "R", rms: PlaybackController.meterRightRms, peak: PlaybackController.meterRightPeak }
                        ]

                        delegate: Item {
                            id: chRow
                            required property var modelData
                            width: meterCol.width
                            height: 12

                            Label {
                                id: chTag
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                width: 14
                                text: chRow.modelData.ch
                                textStyle: Theme.typography.micro
                                color: Theme.color.labelTertiary
                            }

                            Rectangle {
                                id: trackBg
                                anchors.left: chTag.right
                                anchors.leftMargin: Theme.spacing.s4
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                height: 6
                                radius: 3
                                color: Theme.color.fillTrack

                                // Smooth RMS level bar
                                Rectangle {
                                    height: parent.height
                                    width: Math.max(0, Math.min(parent.width, parent.width * chRow.modelData.rms))
                                    radius: 3
                                    color: chRow.modelData.peak >= 0.99
                                        ? Theme.color.danger
                                        : (chRow.modelData.peak >= 0.90 ? Theme.color.warning : Theme.color.success)

                                    Behavior on width {
                                        NumberAnimation { duration: Motion.reduceMotion ? 0 : 70; easing.type: Easing.OutQuad }
                                    }
                                }

                                // Instantaneous peak marker tick
                                Rectangle {
                                    visible: chRow.modelData.peak > 0.02
                                    x: Math.max(0, Math.min(parent.width - width, parent.width * chRow.modelData.peak - 1))
                                    width: 2
                                    height: parent.height
                                    radius: 1
                                    color: chRow.modelData.peak >= 0.99
                                        ? Theme.color.danger : Theme.color.labelPrimary
                                }
                            }
                        }
                    }

                    // Mastering-grade bipolar Stereo Phase Correlation (-1 .. 0 .. +1) & Crest Factor
                    Rectangle {
                        width: parent.width
                        height: 1
                        color: Theme.color.separator
                    }

                    Item {
                        width: parent.width
                        height: corrTitle.implicitHeight

                        Label {
                            id: corrTitle
                            anchors.left: parent.left
                            text: qsTr("Phase Correlation")
                            textStyle: Theme.typography.captionStrong
                            color: Theme.color.labelSecondary
                        }
                        Label {
                            anchors.right: parent.right
                            text: (PlaybackController.meterCorrelation >= 0 ? "+" : "")
                                + PlaybackController.meterCorrelation.toFixed(2)
                                + (PlaybackController.meterCrestDb > 0.1
                                    ? ("  ·  " + qsTr("Crest %1 dB").arg(PlaybackController.meterCrestDb.toFixed(1)))
                                    : "")
                            textStyle: Theme.typography.caption
                            tabularNumbers: true
                            color: PlaybackController.meterCorrelation < -0.1
                                ? Theme.color.danger
                                : (PlaybackController.meterCorrelation >= 0.2
                                    ? Theme.color.success : Theme.color.labelSecondary)
                        }
                    }

                    Item {
                        width: parent.width
                        height: 14

                        Label {
                            id: negLbl
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            width: 16
                            text: "-1"
                            textStyle: Theme.typography.micro
                            color: Theme.color.labelTertiary
                        }

                        Label {
                            id: posLbl
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            width: 18
                            horizontalAlignment: Text.AlignRight
                            text: "+1"
                            textStyle: Theme.typography.micro
                            color: Theme.color.labelTertiary
                        }

                        Rectangle {
                            id: corrTrack
                            anchors.left: negLbl.right
                            anchors.leftMargin: Theme.spacing.s4
                            anchors.right: posLbl.left
                            anchors.rightMargin: Theme.spacing.s4
                            anchors.verticalCenter: parent.verticalCenter
                            height: 6
                            radius: 3
                            color: Theme.color.fillTrack

                            // Center zero reference tick
                            Rectangle {
                                x: Math.round(parent.width * 0.5)
                                width: 1
                                height: parent.height
                                color: Theme.color.labelTertiary
                                opacity: 0.6
                            }

                            // Bipolar correlation bar expanding from 0 toward +1 (green) or -1 (red)
                            Rectangle {
                                readonly property real c: Math.max(-1.0, Math.min(1.0, PlaybackController.meterCorrelation))
                                readonly property real halfW: corrTrack.width * 0.5
                                x: c >= 0 ? halfW : halfW + c * halfW
                                width: Math.abs(c) * halfW
                                height: parent.height
                                radius: 3
                                color: c < -0.1 ? Theme.color.danger
                                    : (c >= 0.2 ? Theme.color.success : Theme.color.accent)

                                Behavior on x {
                                    NumberAnimation { duration: Motion.reduceMotion ? 0 : 80; easing.type: Easing.OutQuad }
                                }
                                Behavior on width {
                                    NumberAnimation { duration: Motion.reduceMotion ? 0 : 80; easing.type: Easing.OutQuad }
                                }
                            }
                        }
                    }

                    // Studio quick monitoring toggles: Mono Check, Swap L/R, 180° Polarity Invert
                    Flow {
                        width: parent.width
                        spacing: Theme.spacing.s8

                        Repeater {
                            model: [
                                { id: "mono", label: qsTr("Mono Check"), active: PlaybackController.monoDownmix },
                                { id: "swap", label: qsTr("Swap L/R"), active: PlaybackController.swapChannels },
                                { id: "invert", label: qsTr("Invert 180°"), active: PlaybackController.monitorMode === "invert" }
                            ]

                            delegate: Rectangle {
                                id: monChip
                                required property var modelData
                                width: monLbl.implicitWidth + 2 * Theme.spacing.s8
                                height: 22
                                radius: height / 2
                                color: monChip.modelData.active ? Theme.color.fillSelected
                                    : monArea.containsMouse ? Theme.color.fillHover : Theme.color.bgWindow
                                border.width: 1
                                border.color: monChip.modelData.active ? Theme.color.accent : Theme.color.separator

                                Label {
                                    id: monLbl
                                    anchors.centerIn: parent
                                    text: monChip.modelData.label
                                    textStyle: monChip.modelData.active ? Theme.typography.captionStrong : Theme.typography.micro
                                    color: monChip.modelData.active ? Theme.color.accent : Theme.color.labelSecondary
                                }
                                MouseArea {
                                    id: monArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        if (monChip.modelData.id === "mono")
                                            PlaybackController.monoDownmix = !PlaybackController.monoDownmix;
                                        else if (monChip.modelData.id === "swap")
                                            PlaybackController.swapChannels = !PlaybackController.swapChannels;
                                        else
                                            PlaybackController.monitorMode = PlaybackController.monitorMode === "invert" ? "stereo" : "invert";
                                    }
                                }
                            }
                        }
                    }

                    // Rolling 6-second Loudness & Peak Dynamics History sparkline (Opus Exclusive)
                    Rectangle {
                        width: parent.width
                        height: 1
                        color: Theme.color.separator
                    }

                    Item {
                        width: parent.width
                        height: histTitle.implicitHeight

                        Label {
                            id: histTitle
                            anchors.left: parent.left
                            text: qsTr("Dynamics History")
                            textStyle: Theme.typography.captionStrong
                            color: Theme.color.labelSecondary
                        }
                        Label {
                            anchors.right: parent.right
                            text: qsTr("RMS · Peak")
                            textStyle: Theme.typography.micro
                            color: Theme.color.labelTertiary
                        }
                    }

                    Item {
                        id: histPlot
                        width: parent.width
                        height: 36

                        Rectangle {
                            anchors.fill: parent
                            radius: Theme.radius.r8
                            color: Theme.color.bgWindow
                            opacity: Theme.dark ? 0.5 : 0.7
                        }

                        // -6 dB subtle mid reference line
                        Rectangle {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.margins: Theme.spacing.s4
                            y: Math.round(parent.height * 0.4)
                            height: 1
                            color: Theme.color.separator
                        }

                        Row {
                            anchors.fill: parent
                            anchors.margins: Theme.spacing.s4
                            spacing: 2

                            Repeater {
                                model: panel.levelHistory

                                delegate: Item {
                                    id: histBar
                                    required property var modelData
                                    width: Math.max(2, (histPlot.width - 2 * Theme.spacing.s4 - 35 * 2) / 36)
                                    height: parent.height

                                    // RMS body
                                    Rectangle {
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.bottom: parent.bottom
                                        height: Math.max(1, Math.round(parent.height * Math.min(1, histBar.modelData.rms)))
                                        radius: 1
                                        color: histBar.modelData.peak >= 0.98
                                            ? Theme.color.danger
                                            : (histBar.modelData.peak >= 0.88 ? Theme.color.warning : Theme.color.accent)
                                        opacity: 0.78
                                    }

                                    // Instantaneous peak cap
                                    Rectangle {
                                        visible: histBar.modelData.peak > 0.04
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        y: Math.max(0, Math.round(parent.height * (1.0 - Math.min(1, histBar.modelData.peak))) - 1)
                                        height: 2
                                        radius: 1
                                        color: histBar.modelData.peak >= 0.98 ? Theme.color.danger : Theme.color.labelPrimary
                                        opacity: 0.85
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
