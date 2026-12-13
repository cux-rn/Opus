// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import Opus.Design

/// Audiophile double-blind ABX listening test panel (FEATURE_MATRIX §12).
/// Lets the listener compare A, B, and hidden X live during playback and computes
/// the exact one-tailed binomial p-value upon completion without mutating saved settings.
Item {
    id: panel

    required property Item backdrop
    property bool open: false
    property string selectedMode: "stretch"
    property int selectedTrials: 10
    property bool copiedFeedback: false

    readonly property var abx: PlaybackController.abxState
    readonly property bool testActive: Boolean(abx.active)
    readonly property bool testFinished: Boolean(abx.finished)
    readonly property string activeChoice: String(abx.choice ?? "X")

    visible: sheet.opacity > 0.005 || slide.value < 0.995
    focus: open
    Keys.onEscapePressed: panel.open = false

    onOpenChanged: {
        if (!open && testActive)
            PlaybackController.stopAbx();
    }

    function modeDescription(mode: string): string {
        if (mode === "dsp")
            return qsTr("A: Current DSP chain · B: Pure bit-perfect bypass");
        if (mode === "dither")
            return qsTr("A: 16-bit truncation (Off) · B: Psychoacoustic noise-shaped dither");
        if (mode === "upsample")
            return qsTr("A: Native sample rate · B: 64-bit soxr VHQ 2× upsampling");
        return qsTr("A: Rubber Band R3 · B: Signalsmith Stretch (pitch-preserved)");
    }

    function labelA(mode: string): string {
        if (mode === "dsp")
            return qsTr("Current DSP");
        if (mode === "dither")
            return qsTr("Off (Truncate)");
        if (mode === "upsample")
            return qsTr("Native Rate");
        return "Rubber Band R3";
    }

    function labelB(mode: string): string {
        if (mode === "dsp")
            return qsTr("Bit-Perfect Bypass");
        if (mode === "dither")
            return qsTr("Shaped Dither");
        if (mode === "upsample")
            return qsTr("2× soxr VHQ");
        return "Signalsmith";
    }

    Timer {
        id: copyResetTimer
        interval: 1600
        onTriggered: panel.copiedFeedback = false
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

        Item {
            id: header
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: Theme.spacing.s20
            height: 32

            Label {
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("ABX Blind Test")
                textStyle: Theme.typography.title2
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

        Flickable {
            anchors.top: header.bottom
            anchors.topMargin: Theme.spacing.s12
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.leftMargin: Theme.spacing.s20
            anchors.rightMargin: Theme.spacing.s20
            anchors.bottomMargin: Theme.spacing.s20
            contentHeight: bodyCol.implicitHeight
            clip: true

            Column {
                id: bodyCol
                width: parent.width
                spacing: Theme.spacing.s16

                // Now playing context banner
                Rectangle {
                    width: parent.width
                    height: trackCol.implicitHeight + Theme.spacing.s16 * 2
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: trackCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.margins: Theme.spacing.s16
                        spacing: Theme.spacing.s4

                        Label {
                            text: qsTr("Audition Track")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelSecondary
                        }

                        Label {
                            width: parent.width
                            text: PlaybackController.title !== ""
                                ? (PlaybackController.artist !== ""
                                    ? PlaybackController.title + " — " + PlaybackController.artist
                                    : PlaybackController.title)
                                : qsTr("Start playing any song to run a live blind test")
                            textStyle: Theme.typography.calloutStrong
                            elide: Text.ElideRight
                        }
                    }
                }

                // --- State 1: Setup ---
                Column {
                    visible: !panel.testActive
                    width: parent.width
                    spacing: Theme.spacing.s16

                    Column {
                        width: parent.width
                        spacing: Theme.spacing.s8

                        Label {
                            text: qsTr("Comparison Mode")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelSecondary
                        }

                        Flow {
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Repeater {
                                model: [
                                    { id: "stretch", label: qsTr("R3 vs Signalsmith") },
                                    { id: "dsp", label: qsTr("DSP vs Bypass") },
                                    { id: "dither", label: qsTr("Off vs Shaped Dither") },
                                    { id: "upsample", label: qsTr("Native vs 2× soxr") }
                                ]

                                delegate: Button {
                                    required property var modelData
                                    variant: panel.selectedMode === modelData.id ? "primary" : "secondary"
                                    text: modelData.label
                                    onClicked: panel.selectedMode = modelData.id
                                }
                            }
                        }

                        Label {
                            width: parent.width
                            text: panel.modeDescription(panel.selectedMode)
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                            wrapMode: Text.WordWrap
                        }
                    }

                    Column {
                        width: parent.width
                        spacing: Theme.spacing.s8

                        Label {
                            text: qsTr("Number of Trials")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelSecondary
                        }

                        Row {
                            spacing: Theme.spacing.s8

                            Repeater {
                                model: [8, 10, 16]

                                delegate: Button {
                                    required property int modelData
                                    variant: panel.selectedTrials === modelData ? "primary" : "secondary"
                                    text: qsTr("%1 trials").arg(modelData)
                                    onClicked: panel.selectedTrials = modelData
                                }
                            }
                        }
                    }

                    Label {
                        width: parent.width
                        text: qsTr("Listen to A, B, and the randomized hidden X, then decide whether X matches A or B. Your audio settings are automatically restored when the test ends.")
                        textStyle: Theme.typography.caption
                        color: Theme.color.labelTertiary
                        wrapMode: Text.Wrap
                    }

                    Button {
                        width: parent.width
                        variant: "primary"
                        text: qsTr("Start ABX Blind Test")
                        onClicked: PlaybackController.startAbx(panel.selectedMode, panel.selectedTrials)
                    }
                }

                // --- State 2: Active Blind Trials ---
                Column {
                    visible: panel.testActive && !panel.testFinished
                    width: parent.width
                    spacing: Theme.spacing.s16

                    Row {
                        width: parent.width
                        spacing: Theme.spacing.s8

                        Label {
                            text: qsTr("Trial %1 of %2")
                                .arg(Number(panel.abx.currentTrial ?? 1))
                                .arg(Number(panel.abx.totalTrials ?? 10))
                            textStyle: Theme.typography.headline
                        }

                        Label {
                            anchors.verticalCenter: parent.verticalCenter
                            text: "· " + panel.labelA(String(panel.abx.mode ?? "stretch"))
                                + " / " + panel.labelB(String(panel.abx.mode ?? "stretch"))
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelSecondary
                        }
                    }

                    // Progress track
                    Rectangle {
                        width: parent.width
                        height: 6
                        radius: 3
                        color: Theme.color.fillTrack

                        Rectangle {
                            height: parent.height
                            radius: 3
                            color: Theme.color.accent
                            width: parent.width * (Number(panel.abx.completedTrials ?? 0)
                                / Math.max(1, Number(panel.abx.totalTrials ?? 1)))
                        }
                    }

                    Column {
                        width: parent.width
                        spacing: Theme.spacing.s8

                        Label {
                            text: qsTr("1. Switch Live Audition Slot")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelSecondary
                        }

                        Row {
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Button {
                                width: (parent.width - Theme.spacing.s8 * 2) / 3
                                variant: panel.activeChoice === "A" ? "primary" : "secondary"
                                text: qsTr("Play A")
                                onClicked: PlaybackController.selectAbxChoice("A")
                            }

                            Button {
                                width: (parent.width - Theme.spacing.s8 * 2) / 3
                                variant: panel.activeChoice === "B" ? "primary" : "secondary"
                                text: qsTr("Play B")
                                onClicked: PlaybackController.selectAbxChoice("B")
                            }

                            Button {
                                width: (parent.width - Theme.spacing.s8 * 2) / 3
                                variant: panel.activeChoice === "X" ? "primary" : "secondary"
                                text: qsTr("Play X")
                                onClicked: PlaybackController.selectAbxChoice("X")
                            }
                        }

                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            text: panel.activeChoice === "A"
                                ? qsTr("Now hearing A: %1").arg(panel.labelA(String(panel.abx.mode ?? "stretch")))
                                : panel.activeChoice === "B"
                                    ? qsTr("Now hearing B: %1").arg(panel.labelB(String(panel.abx.mode ?? "stretch")))
                                    : qsTr("Now hearing hidden X — compare against A and B")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    Column {
                        width: parent.width
                        spacing: Theme.spacing.s8

                        Label {
                            text: qsTr("2. Submit Blind Verdict")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelSecondary
                        }

                        Row {
                            width: parent.width
                            spacing: Theme.spacing.s12

                            Button {
                                width: (parent.width - Theme.spacing.s12) / 2
                                variant: "secondary"
                                text: qsTr("X is A")
                                onClicked: PlaybackController.submitAbxGuess(false)
                            }

                            Button {
                                width: (parent.width - Theme.spacing.s12) / 2
                                variant: "secondary"
                                text: qsTr("X is B")
                                onClicked: PlaybackController.submitAbxGuess(true)
                            }
                        }
                    }

                    Button {
                        width: parent.width
                        variant: "secondary"
                        text: qsTr("Cancel Test & Restore Settings")
                        onClicked: PlaybackController.stopAbx()
                    }
                }

                // --- State 3: Finished Statistical Results ---
                Column {
                    visible: panel.testFinished
                    width: parent.width
                    spacing: Theme.spacing.s16

                    Rectangle {
                        width: parent.width
                        height: resultCol.implicitHeight + Theme.spacing.s16 * 2
                        radius: Theme.radius.r12
                        color: Theme.color.surfaceSunken

                        Column {
                            id: resultCol
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.margins: Theme.spacing.s16
                            spacing: Theme.spacing.s8

                            Label {
                                text: qsTr("%1 / %2 Correct")
                                    .arg(Number(panel.abx.correctCount ?? 0))
                                    .arg(Number(panel.abx.totalTrials ?? 0))
                                textStyle: Theme.typography.title1
                            }

                            Label {
                                text: qsTr("Probability of guessing: p = %1")
                                    .arg(Number(panel.abx.pValue ?? 1.0).toFixed(4))
                                textStyle: Theme.typography.calloutStrong
                                color: Theme.color.labelSecondary
                            }

                            Label {
                                width: parent.width
                                text: Boolean(panel.abx.significant)
                                    ? qsTr("Statistically significant difference detected (p < 0.05)")
                                    : qsTr("No statistically significant difference (consistent with chance)")
                                textStyle: Theme.typography.callout
                                color: Boolean(panel.abx.significant) ? Theme.color.accent : Theme.color.labelSecondary
                                wrapMode: Text.WordWrap
                            }
                        }
                    }

                    // Trial breakdown badges
                    Flow {
                        width: parent.width
                        spacing: Theme.spacing.s8

                        Repeater {
                            model: panel.abx.trials ?? []

                            delegate: Rectangle {
                                id: trialBadge
                                required property int index
                                required property var modelData
                                width: badgeRow.implicitWidth + Theme.spacing.s12
                                height: 24
                                radius: Theme.radius.r8
                                color: Boolean(trialBadge.modelData.correct)
                                    ? Theme.color.fillSelected
                                    : Theme.color.surfaceSunken

                                // Icons, not "✓"/"✗" characters: the CJK faces lack them (DESIGN_SYSTEM §3.1).
                                Row {
                                    id: badgeRow
                                    anchors.centerIn: parent
                                    spacing: Theme.spacing.s4

                                    Label {
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: "#" + (trialBadge.index + 1) + " "
                                            + (Boolean(trialBadge.modelData.xIsB) ? "B" : "A")
                                        textStyle: Theme.typography.captionStrong
                                        color: Boolean(trialBadge.modelData.correct)
                                            ? Theme.color.accent
                                            : Theme.color.labelSecondary
                                    }
                                    Icon {
                                        anchors.verticalCenter: parent.verticalCenter
                                        name: Boolean(trialBadge.modelData.correct) ? "check" : "close"
                                        size: 12
                                        color: Boolean(trialBadge.modelData.correct)
                                            ? Theme.color.accent
                                            : Theme.color.labelSecondary
                                    }
                                }
                            }
                        }
                    }

                    Row {
                        width: parent.width
                        spacing: Theme.spacing.s8

                        Button {
                            width: (parent.width - Theme.spacing.s8) / 2
                            variant: "secondary"
                            text: panel.copiedFeedback ? qsTr("Copied") : qsTr("Copy Report")
                            onClicked: {
                                PlaybackController.copyAbxReport();
                                panel.copiedFeedback = true;
                                copyResetTimer.restart();
                            }
                        }

                        Button {
                            width: (parent.width - Theme.spacing.s8) / 2
                            variant: "primary"
                            text: qsTr("New Test")
                            onClicked: PlaybackController.stopAbx()
                        }
                    }
                }
            }
        }
    }
}
