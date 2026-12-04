// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import Opus.Design

/// Floating glass popover for fine-grained playback speed (0.25x-4.00x, 0.01x steps) and
/// pitch mode / time-stretch engine selection (Nightcore vs Rubber Band R3 / Signalsmith).
Item {
    id: panel

    required property Item backdrop
    property bool open: false
    readonly property list<real> presets: [0.75, 1.0, 1.1, 1.25, 1.5]

    visible: sheet.opacity > 0.005 || slide.value < 0.995
    implicitHeight: content.implicitHeight + 2 * Theme.spacing.s20
    focus: open
    Keys.onEscapePressed: panel.open = false

    function formatNumber(speed: real): string {
        return speed.toFixed(2);
    }

    function speedToSlider(speed: real): real {
        // Logarithmic mapping: 0.25x -> 0.0, 0.50x -> 0.25, 1.00x -> 0.50, 2.00x -> 0.75, 4.00x -> 1.0
        const clamped = Math.max(0.25, Math.min(4.0, speed));
        return (Math.log(clamped) / Math.LN2 + 2.0) / 4.0;
    }

    function sliderToSpeed(t: real): real {
        const raw = Math.pow(2.0, Math.max(0.0, Math.min(1.0, t)) * 4.0 - 2.0);
        const snapped = Math.round(raw * 100.0) / 100.0;
        return Math.abs(snapped - 1.0) < 0.005 ? 1.0 : snapped;
    }

    function stepSpeed(delta: real) {
        const next = Math.round((PlaybackController.speed + delta) * 100.0) / 100.0;
        PlaybackController.speed = Math.max(0.25, Math.min(4.0, next));
    }

    function stepPitch(delta: real) {
        const next = Math.round((PlaybackController.pitchSemitones + delta) * 10.0) / 10.0;
        PlaybackController.pitchSemitones = Math.max(-12.0, Math.min(12.0, next));
    }

    function formatPitch(st: real): string {
        if (Math.abs(st) < 0.05)
            return "0.0 st";
        return (st > 0 ? "+" : "−") + Math.abs(st).toFixed(1) + " st";
    }

    function statusDescription(): string {
        const speedOff = Math.abs(PlaybackController.speed - 1.0) < 0.001;
        const pitchOff = Math.abs(PlaybackController.pitchSemitones) < 0.05;
        if (speedOff && pitchOff)
            return qsTr("Original speed & pitch · Bit-perfect bypass");
        if (!pitchOff)
            return qsTr("Independent pitch shift · %1").arg(formatPitch(PlaybackController.pitchSemitones));
        if (PlaybackController.preservePitch)
            return qsTr("Pitch preserved · Original key");
        const st = 12.0 * Math.log(PlaybackController.speed) / Math.LN2;
        const sign = st >= 0 ? "+" : "−";
        return qsTr("Pitch shifts by %1%2 semitones").arg(sign).arg(Math.abs(st).toFixed(1));
    }

    function engineDescription(): string {
        if (!PlaybackController.preservePitch && Math.abs(PlaybackController.pitchSemitones) < 0.05)
            return qsTr("soxr HQ variable-rate resampler. Pitch moves with speed.");
        if (PlaybackController.stretchAlgorithm === "signalsmith")
            return qsTr("Signalsmith Stretch. Lower latency and lighter CPU usage.");
        return qsTr("Rubber Band v3 Finer engine. Highest clarity for vocals and instruments.");
    }

    Spring {
        id: slide
        spec: Motion.snappy
        target: panel.open ? 0 : 1
    }

    Item {
        id: sheet
        anchors.fill: parent
        opacity: panel.open ? 1.0 : 0.0
        transformOrigin: Item.BottomRight
        scale: Motion.reduceMotion ? 1.0 : (1.0 - slide.value * 0.036)
        transform: Translate { y: Motion.reduceMotion ? 0 : slide.value * Theme.spacing.s16 }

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
            id: speedFlick
            anchors.fill: parent
            anchors.margins: Theme.spacing.s20
            contentWidth: width
            contentHeight: content.implicitHeight
            clip: true
            interactive: false
            boundsBehavior: Flickable.StopAtBounds

            WheelScroller {
                flickable: speedFlick
            }

            Column {
                id: content
                width: speedFlick.width
                spacing: Theme.spacing.s16

            // Header + Reset + Close button
            Item {
                width: parent.width
                height: Math.max(titleLabel.implicitHeight, resetButton.implicitHeight, 28)

                Label {
                    id: titleLabel
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Speed & Pitch")
                    textStyle: Theme.typography.title2
                }

                Row {
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.spacing.s4

                    Button {
                        id: resetButton
                        anchors.verticalCenter: parent.verticalCenter
                        variant: "plain"
                        text: qsTr("Reset")
                        visible: PlaybackController.speed !== 1.0 || Math.abs(PlaybackController.pitchSemitones) >= 0.05
                        onClicked: {
                            PlaybackController.speed = 1.0;
                            PlaybackController.pitchSemitones = 0.0;
                        }
                    }

                    IconButton {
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
            }

            // Fine-tuning stepper + editable 2-decimal readout
            Column {
                width: parent.width
                spacing: Theme.spacing.s8

                Row {
                    anchors.horizontalCenter: parent.horizontalCenter
                    spacing: Theme.spacing.s4

                    Repeater {
                        model: [
                            { label: "−.05", delta: -0.05, accessible: qsTr("Decrease speed by 0.05") },
                            { label: "−.01", delta: -0.01, accessible: qsTr("Decrease speed by 0.01") }
                        ]

                        delegate: Rectangle {
                            id: decBtn
                            required property var modelData
                            readonly property bool hovered: decArea.containsMouse

                            anchors.verticalCenter: parent.verticalCenter
                            width: 44
                            height: 32
                            radius: Theme.radius.r8
                            color: decArea.pressed ? Theme.color.fillPressed
                                : hovered ? Theme.color.fillHover : Theme.color.surfaceSunken

                            Label {
                                anchors.centerIn: parent
                                text: decBtn.modelData.label
                                textStyle: Theme.typography.captionStrong
                                tabularNumbers: true
                                color: Theme.color.labelSecondary
                            }

                            MouseArea {
                                id: decArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: panel.stepSpeed(decBtn.modelData.delta)
                            }
                        }
                    }

                    // Editable exact 2-decimal value
                    Rectangle {
                        id: speedField
                        anchors.verticalCenter: parent.verticalCenter
                        width: 96
                        height: 40
                        radius: Theme.radius.r12
                        color: Theme.color.surfaceSunken
                        border.width: speedInput.activeFocus ? 1.5 : 1
                        border.color: speedInput.activeFocus ? Theme.color.accent : Theme.color.separator

                        Row {
                            anchors.centerIn: parent
                            spacing: Theme.spacing.s2

                            TextInput {
                                id: speedInput
                                width: 52
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                                color: PlaybackController.speed !== 1.0 ? Theme.color.accent : Theme.color.labelPrimary
                                selectionColor: Theme.color.fillSelected
                                selectedTextColor: Theme.color.labelPrimary
                                font.family: Fonts.uiFamily
                                font.pixelSize: Theme.typography.title2.size
                                font.weight: Theme.typography.title2.weight
                                font.features: ({ "tnum": 1 })
                                selectByMouse: true
                                maximumLength: 5
                                text: panel.formatNumber(PlaybackController.speed)

                                function commitValue() {
                                    const parsed = parseFloat(text.replace(",", "."));
                                    if (!isNaN(parsed)) {
                                        PlaybackController.speed = parsed;
                                    }
                                    text = panel.formatNumber(PlaybackController.speed);
                                }

                                Connections {
                                    target: PlaybackController
                                    function onSpeedChanged() {
                                        if (!speedInput.activeFocus)
                                            speedInput.text = panel.formatNumber(PlaybackController.speed);
                                    }
                                }

                                Keys.onReturnPressed: {
                                    commitValue();
                                    panel.forceActiveFocus();
                                }
                                Keys.onEnterPressed: {
                                    commitValue();
                                    panel.forceActiveFocus();
                                }
                                Keys.onEscapePressed: {
                                    text = panel.formatNumber(PlaybackController.speed);
                                    panel.forceActiveFocus();
                                }
                                onActiveFocusChanged: {
                                    if (!activeFocus)
                                        commitValue();
                                }
                            }

                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: "×"
                                textStyle: Theme.typography.headline
                                color: Theme.color.labelSecondary
                            }
                        }
                    }

                    Repeater {
                        model: [
                            { label: "+.01", delta: 0.01, accessible: qsTr("Increase speed by 0.01") },
                            { label: "+.05", delta: 0.05, accessible: qsTr("Increase speed by 0.05") }
                        ]

                        delegate: Rectangle {
                            id: incBtn
                            required property var modelData
                            readonly property bool hovered: incArea.containsMouse

                            anchors.verticalCenter: parent.verticalCenter
                            width: 44
                            height: 32
                            radius: Theme.radius.r8
                            color: incArea.pressed ? Theme.color.fillPressed
                                : hovered ? Theme.color.fillHover : Theme.color.surfaceSunken

                            Label {
                                anchors.centerIn: parent
                                text: incBtn.modelData.label
                                textStyle: Theme.typography.captionStrong
                                tabularNumbers: true
                                color: Theme.color.labelSecondary
                            }

                            MouseArea {
                                id: incArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: panel.stepSpeed(incBtn.modelData.delta)
                            }
                        }
                    }
                }

                Label {
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    text: panel.statusDescription()
                    textStyle: Theme.typography.caption
                    tabularNumbers: true
                    color: Theme.color.labelSecondary
                }
            }

            // Continuous logarithmic slider (0.25x - 4.00x, 1.00x at center)
            Column {
                width: parent.width
                spacing: Theme.spacing.s4

                Slider {
                    id: speedSlider
                    width: parent.width
                    value: panel.speedToSlider(PlaybackController.speed)
                    stepSize: 0.01
                    fillColor: PlaybackController.speed !== 1.0 ? Theme.color.accent : Theme.color.labelSecondary
                    accessibleName: qsTr("Playback speed")
                    onMoved: v => PlaybackController.speed = panel.sliderToSpeed(v)
                    onCommitted: v => PlaybackController.speed = panel.sliderToSpeed(v)
                }

                Item {
                    width: parent.width
                    height: tickSample.implicitHeight

                    Label {
                        id: tickSample
                        anchors.left: parent.left
                        text: "0.25×"
                        textStyle: Theme.typography.micro
                        tabularNumbers: true
                        color: Theme.color.labelTertiary
                    }
                    Label {
                        x: parent.width * 0.25 - width / 2
                        text: "0.50×"
                        textStyle: Theme.typography.micro
                        tabularNumbers: true
                        color: Theme.color.labelTertiary
                    }
                    Label {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: "1.00×"
                        textStyle: Theme.typography.micro
                        tabularNumbers: true
                        color: PlaybackController.speed === 1.0 ? Theme.color.labelPrimary : Theme.color.labelTertiary
                    }
                    Label {
                        x: parent.width * 0.75 - width / 2
                        text: "2.00×"
                        textStyle: Theme.typography.micro
                        tabularNumbers: true
                        color: Theme.color.labelTertiary
                    }
                    Label {
                        anchors.right: parent.right
                        text: "4.00×"
                        textStyle: Theme.typography.micro
                        tabularNumbers: true
                        color: Theme.color.labelTertiary
                    }
                }
            }

            // Quick presets
            Row {
                width: parent.width
                spacing: Theme.spacing.s4

                Repeater {
                    model: panel.presets

                    delegate: Rectangle {
                        id: chip
                        required property real modelData
                        readonly property bool active: Math.abs(PlaybackController.speed - modelData) < 0.005

                        width: Math.floor((content.width - 4 * Theme.spacing.s4) / 5)
                        height: 28
                        radius: Theme.radius.r8
                        color: active ? Theme.color.fillSelected
                            : chipArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceSunken

                        Label {
                            anchors.centerIn: parent
                            text: panel.formatNumber(chip.modelData) + "×"
                            textStyle: chip.active ? Theme.typography.captionStrong : Theme.typography.caption
                            tabularNumbers: true
                            color: chip.active ? Theme.color.accent : Theme.color.labelPrimary
                        }

                        MouseArea {
                            id: chipArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: PlaybackController.speed = chip.modelData
                        }
                    }
                }
            }

            Rectangle {
                width: parent.width
                height: 1
                color: Theme.color.separator
            }

            // Independent pitch shift (-12 .. +12 semitones, tempo unchanged)
            Column {
                width: parent.width
                spacing: Theme.spacing.s8

                Item {
                    width: parent.width
                    height: Math.max(pitchLbl.implicitHeight, pitchReadout.implicitHeight)

                    Label {
                        id: pitchLbl
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Pitch Shift")
                        textStyle: Theme.typography.captionStrong
                        color: Theme.color.labelSecondary
                    }

                    Row {
                        id: pitchReadout
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s4

                        Repeater {
                            model: [
                                { label: "−1", delta: -1.0 },
                                { label: "−0.5", delta: -0.5 }
                            ]

                            delegate: Rectangle {
                                id: pDec
                                required property var modelData
                                width: 34
                                height: 22
                                radius: Theme.radius.r6
                                color: pDecArea.pressed ? Theme.color.fillPressed
                                    : pDecArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceSunken

                                Label {
                                    anchors.centerIn: parent
                                    text: pDec.modelData.label
                                    textStyle: Theme.typography.micro
                                    tabularNumbers: true
                                    color: Theme.color.labelSecondary
                                }
                                MouseArea {
                                    id: pDecArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: panel.stepPitch(pDec.modelData.delta)
                                }
                            }
                        }

                        Label {
                            anchors.verticalCenter: parent.verticalCenter
                            width: 52
                            horizontalAlignment: Text.AlignHCenter
                            text: panel.formatPitch(PlaybackController.pitchSemitones)
                            textStyle: Theme.typography.captionStrong
                            tabularNumbers: true
                            color: Math.abs(PlaybackController.pitchSemitones) >= 0.05
                                ? Theme.color.accent : Theme.color.labelPrimary
                        }

                        Repeater {
                            model: [
                                { label: "+0.5", delta: 0.5 },
                                { label: "+1", delta: 1.0 }
                            ]

                            delegate: Rectangle {
                                id: pInc
                                required property var modelData
                                width: 34
                                height: 22
                                radius: Theme.radius.r6
                                color: pIncArea.pressed ? Theme.color.fillPressed
                                    : pIncArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceSunken

                                Label {
                                    anchors.centerIn: parent
                                    text: pInc.modelData.label
                                    textStyle: Theme.typography.micro
                                    tabularNumbers: true
                                    color: Theme.color.labelSecondary
                                }
                                MouseArea {
                                    id: pIncArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: panel.stepPitch(pInc.modelData.delta)
                                }
                            }
                        }
                    }
                }

                Slider {
                    width: parent.width
                    value: (PlaybackController.pitchSemitones + 12.0) / 24.0
                    accessibleName: qsTr("Pitch Shift")
                    onMoved: v => PlaybackController.pitchSemitones = Math.round((v * 24.0 - 12.0) * 2.0) / 2.0
                    onCommitted: v => PlaybackController.pitchSemitones = Math.round((v * 24.0 - 12.0) * 2.0) / 2.0
                }
            }

            Rectangle {
                width: parent.width
                height: 1
                color: Theme.color.separator
            }

            // Pitch mode selector
            Column {
                width: parent.width
                spacing: Theme.spacing.s8

                Label {
                    text: qsTr("Pitch Mode")
                    textStyle: Theme.typography.captionStrong
                    color: Theme.color.labelSecondary
                }

                SegmentedControl {
                    width: parent.width
                    segmentWidth: Math.floor((parent.width - 4) / 2)
                    options: [qsTr("Nightcore"), qsTr("Keep Pitch")]
                    currentIndex: PlaybackController.preservePitch ? 1 : 0
                    onActivated: index => PlaybackController.preservePitch = (index === 1)
                }
            }

            // Time-stretch engine selector (when Keep Pitch or independent Pitch Shift is active)
            Column {
                width: parent.width
                visible: PlaybackController.preservePitch || Math.abs(PlaybackController.pitchSemitones) >= 0.05
                spacing: Theme.spacing.s8

                Label {
                    text: qsTr("Time-Stretch Engine")
                    textStyle: Theme.typography.captionStrong
                    color: Theme.color.labelSecondary
                }

                SegmentedControl {
                    width: parent.width
                    segmentWidth: Math.floor((parent.width - 4) / 2)
                    options: [qsTr("Rubber Band R3"), qsTr("Signalsmith")]
                    currentIndex: PlaybackController.stretchAlgorithm === "signalsmith" ? 1 : 0
                    onActivated: index => PlaybackController.stretchAlgorithm = (index === 1 ? "signalsmith" : "rubberband")
                }
            }

            Label {
                width: parent.width
                wrapMode: Text.WordWrap
                elide: Text.ElideNone
                text: panel.engineDescription()
                textStyle: Theme.typography.caption
                color: Theme.color.labelTertiary
            }

            Rectangle {
                width: parent.width
                height: 1
                color: Theme.color.separator
            }

            Item {
                width: parent.width
                height: Math.max(rememberCol.implicitHeight, rememberSwitch.implicitHeight)

                Column {
                    id: rememberCol
                    anchors.left: parent.left
                    anchors.right: rememberSwitch.left
                    anchors.rightMargin: Theme.spacing.s12
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.spacing.s2

                    Label {
                        width: parent.width
                        text: qsTr("Remember per song")
                        textStyle: Theme.typography.calloutStrong
                    }
                    Label {
                        width: parent.width
                        wrapMode: Text.WordWrap
                        elide: Text.ElideNone
                        text: qsTr("Restore speed & pitch automatically for each song")
                        textStyle: Theme.typography.caption
                        color: Theme.color.labelSecondary
                    }
                }

                Toggle {
                    id: rememberSwitch
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    checked: PlaybackController.rememberTrackSpeed
                    accessibleName: qsTr("Remember speed and pitch per song")
                    onToggled: checked => PlaybackController.rememberTrackSpeed = checked
                }
            }

            Rectangle {
                width: parent.width
                height: 1
                color: Theme.color.separator
            }

            // Opus-exclusive Rhythm-Game / Instrument Practice Mode: Auto-Step speed on every A-B loop pass
            Column {
                width: parent.width
                spacing: Theme.spacing.s8

                Item {
                    width: parent.width
                    height: Math.max(pracCol.implicitHeight, pracSwitch.implicitHeight)

                    Column {
                        id: pracCol
                        anchors.left: parent.left
                        anchors.right: pracSwitch.left
                        anchors.rightMargin: Theme.spacing.s12
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("A-B Practice Ramp")
                            textStyle: Theme.typography.calloutStrong
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: PlaybackController.loopA >= 0 && PlaybackController.loopB > PlaybackController.loopA
                                ? qsTr("Pass #%1 · Steps up automatically on each A-B loop").arg(Math.max(1, PlaybackController.loopPassCount))
                                : qsTr("Automatically step up speed each time an A-B loop repeats (set A-B in Now Playing).")
                            textStyle: Theme.typography.caption
                            color: PlaybackController.loopA >= 0 && PlaybackController.loopB > PlaybackController.loopA
                                ? Theme.color.accent : Theme.color.labelSecondary
                        }
                    }

                    Toggle {
                        id: pracSwitch
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        checked: PlaybackController.loopAutoStep
                        accessibleName: qsTr("A-B Practice Ramp")
                        onToggled: checked => PlaybackController.loopAutoStep = checked
                    }
                }

                Row {
                    visible: PlaybackController.loopAutoStep
                    width: parent.width
                    spacing: Theme.spacing.s8

                    Column {
                        width: Math.floor((parent.width - Theme.spacing.s8) / 2)
                        spacing: Theme.spacing.s4

                        Label {
                            text: qsTr("Step / Pass")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelSecondary
                        }
                        SegmentedControl {
                            width: parent.width
                            segmentWidth: Math.floor((parent.width - 4) / 3)
                            options: ["+.02", "+.05", "+.10"]
                            currentIndex: PlaybackController.loopStepIncrement >= 0.08 ? 2
                                : PlaybackController.loopStepIncrement >= 0.04 ? 1 : 0
                            onActivated: index => {
                                const vals = [0.02, 0.05, 0.10];
                                PlaybackController.loopStepIncrement = vals[index];
                            }
                        }
                    }

                    Column {
                        width: Math.floor((parent.width - Theme.spacing.s8) / 2)
                        spacing: Theme.spacing.s4

                        Label {
                            text: qsTr("Target Speed")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelSecondary
                        }
                        SegmentedControl {
                            width: parent.width
                            segmentWidth: Math.floor((parent.width - 4) / 3)
                            options: ["1.0×", "1.25×", "1.5×"]
                            currentIndex: PlaybackController.loopStepTargetSpeed >= 1.4 ? 2
                                : PlaybackController.loopStepTargetSpeed >= 1.15 ? 1 : 0
                            onActivated: index => {
                                const vals = [1.0, 1.25, 1.5];
                                PlaybackController.loopStepTargetSpeed = vals[index];
                            }
                        }
                    }
                }
            }

            Rectangle {
                width: parent.width
                height: 1
                color: Theme.color.separator
            }

            // Opus-exclusive 64-bit Offline DSP Clip / Remix Renderer (24-bit Lossless WAV)
            Column {
                width: parent.width
                spacing: Theme.spacing.s8

                Item {
                    width: parent.width
                    height: Math.max(exportCol.implicitHeight, exportClipBtn.implicitHeight)

                    Column {
                        id: exportCol
                        anchors.left: parent.left
                        anchors.right: exportClipBtn.left
                        anchors.rightMargin: Theme.spacing.s12
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("Offline 24-bit WAV Render")
                            textStyle: Theme.typography.calloutStrong
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: PlaybackController.clipExportStatus !== ""
                                ? PlaybackController.clipExportStatus
                                : (PlaybackController.loopA >= 0 && PlaybackController.loopB > PlaybackController.loopA
                                    ? qsTr("Render A-B clip with active speed, pitch, PEQ, and Karaoke DSP.")
                                    : qsTr("Render full track with active speed, pitch, PEQ, and Karaoke DSP."))
                            textStyle: Theme.typography.caption
                            color: PlaybackController.clipExportStatus !== ""
                                ? Theme.color.accent : Theme.color.labelSecondary
                        }
                    }

                    Button {
                        id: exportClipBtn
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        variant: "secondary"
                        enabled: PlaybackController.hasTrack && !PlaybackController.exportingClip
                        text: PlaybackController.exportingClip ? qsTr("Rendering…") : qsTr("Export WAV…")
                        onClicked: clipExportDialogLoader.setSource("ClipExportFileDialog.qml")
                    }
                }
            }
            }
        }
    }

    Loader {
        id: clipExportDialogLoader
    }
}
