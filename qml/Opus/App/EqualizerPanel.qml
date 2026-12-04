// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import Opus.Design

/// Floating glass 64-bit Parametric Equalizer popover: live 20 Hz-20 kHz analytical response
/// curve, preamp slider, 10-band vertical faders, presets, and AutoEq / Equalizer APO import.
Item {
    id: panel

    required property Item backdrop
    property bool open: false
    property bool importOpen: false
    property bool savePresetOpen: false
    property string activeCustomPreset: ""
    property bool parametricMode: false
    property int selectedBand: 0
    property string hpQuery: ""
    property string importError: ""
    property bool presetCopied: false

    readonly property var hpMatches: {
        void PlaybackController.opraProfileCount;
        return PlaybackController.searchHeadphonePresets(panel.hpQuery);
    }

    onImportOpenChanged: {
        if (importOpen)
            PlaybackController.ensureOpraCatalogLoaded();
    }
    readonly property var customPresets: {
        void UserLibrary.revision;
        return UserLibrary.eqPresets();
    }

    readonly property var activeBand: {
        const bands = PlaybackController.eqBands;
        if (!bands || bands.length === 0)
            return { index: 0, type: "peak", frequency: 1000, label: "1k", gainDb: 0, q: 1.41 };
        const idx = Math.max(0, Math.min(panel.selectedBand, Math.min(9, bands.length - 1)));
        return bands[idx];
    }

    onOpenChanged: {
        if (!open && PlaybackController.eqSoloBand >= 0) {
            PlaybackController.eqSoloBand = -1;
        }
    }
    onParametricModeChanged: {
        if (!parametricMode && PlaybackController.eqSoloBand >= 0) {
            PlaybackController.eqSoloBand = -1;
        }
        curveCanvas.requestPaint();
    }
    onSelectedBandChanged: {
        if (PlaybackController.eqSoloBand >= 0) {
            PlaybackController.eqSoloBand = panel.selectedBand;
        }
        curveCanvas.requestPaint();
    }

    Timer {
        id: eqCopyReset
        interval: 2000
        onTriggered: panel.presetCopied = false
    }

    visible: sheet.opacity > 0.005 || slide.value < 0.995
    implicitHeight: content.implicitHeight + 2 * Theme.spacing.s20
    focus: open
    Keys.onEscapePressed: {
        if (panel.savePresetOpen) {
            panel.savePresetOpen = false;
        } else if (panel.importOpen) {
            panel.importOpen = false;
        } else {
            panel.open = false;
        }
    }

    function formatDb(db: real): string {
        if (Math.abs(db) < 0.05)
            return "0.0";
        return (db > 0 ? "+" : "−") + Math.abs(db).toFixed(1);
    }

    Spring {
        id: slide
        spec: Motion.snappy
        target: panel.open ? 0 : 1
    }

    Connections {
        target: PlaybackController
        function onEqChanged() {
            curveCanvas.requestPaint();
        }
    }

    Connections {
        target: Theme
        function onDarkChanged() {
            curveCanvas.requestPaint();
        }
        function onAccentPresetChanged() {
            curveCanvas.requestPaint();
        }
        function onCoverAccentChanged() {
            curveCanvas.requestPaint();
        }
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

        Column {
            id: content
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: Theme.spacing.s20
            spacing: Theme.spacing.s12

            // Header: title, actions, master toggle, and close button
            Item {
                width: parent.width
                height: Math.max(titleLabel.implicitHeight, eqToggle.implicitHeight, 28)

                Label {
                    id: titleLabel
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Equalizer")
                    textStyle: Theme.typography.title2
                }

                Row {
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.spacing.s4

                    Button {
                        anchors.verticalCenter: parent.verticalCenter
                        variant: "plain"
                        text: qsTr("Save")
                        visible: PlaybackController.eqActive
                        onClicked: {
                            panel.savePresetOpen = !panel.savePresetOpen;
                            if (panel.savePresetOpen) {
                                savePresetInput.forceActiveFocus();
                            }
                        }
                    }

                    Button {
                        anchors.verticalCenter: parent.verticalCenter
                        variant: "plain"
                        text: panel.presetCopied ? qsTr("Copied") : qsTr("Copy")
                        visible: PlaybackController.eqActive
                        onClicked: {
                            AppSettings.copyToClipboard(PlaybackController.exportEqualizerApo());
                            panel.presetCopied = true;
                            eqCopyReset.restart();
                        }
                    }

                    Button {
                        anchors.verticalCenter: parent.verticalCenter
                        variant: "plain"
                        text: qsTr("Reset")
                        visible: PlaybackController.eqActive
                        onClicked: {
                            panel.activeCustomPreset = "";
                            PlaybackController.resetEq();
                        }
                    }

                    // FabFilter-style momentary Hold-to-Bypass Flat A/B comparison button
                    Rectangle {
                        id: holdBypassBtn
                        property bool holdingFlat: false
                        anchors.verticalCenter: parent.verticalCenter
                        visible: PlaybackController.eqActive || holdingFlat
                        width: holdBypassLbl.implicitWidth + 2 * Theme.spacing.s8
                        height: 24
                        radius: height / 2
                        color: holdingFlat ? Theme.color.fillSelected
                            : holdBypassArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceSunken
                        border.width: 1
                        border.color: holdingFlat ? Theme.color.accent : Theme.color.separator

                        Label {
                            id: holdBypassLbl
                            anchors.centerIn: parent
                            text: holdBypassBtn.holdingFlat ? qsTr("Flat (A/B)") : qsTr("Hold: Flat")
                            textStyle: Theme.typography.micro
                            color: holdBypassBtn.holdingFlat ? Theme.color.accent : Theme.color.labelSecondary
                        }
                        MouseArea {
                            id: holdBypassArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onPressed: {
                                if (PlaybackController.eqEnabled) {
                                    holdBypassBtn.holdingFlat = true;
                                    PlaybackController.eqEnabled = false;
                                }
                            }
                            onReleased: {
                                if (holdBypassBtn.holdingFlat) {
                                    holdBypassBtn.holdingFlat = false;
                                    PlaybackController.eqEnabled = true;
                                }
                            }
                            onCanceled: {
                                if (holdBypassBtn.holdingFlat) {
                                    holdBypassBtn.holdingFlat = false;
                                    PlaybackController.eqEnabled = true;
                                }
                            }
                        }
                    }

                    Toggle {
                        id: eqToggle
                        anchors.verticalCenter: parent.verticalCenter
                        checked: PlaybackController.eqEnabled
                        accessibleName: qsTr("Enable Equalizer")
                        onToggled: value => PlaybackController.eqEnabled = value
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

            // Analytical frequency response curve (20 Hz - 20 kHz, +/- 12 dB)
            Rectangle {
                width: parent.width
                height: 96
                radius: Theme.radius.r12
                color: Theme.color.surfaceSunken
                border.width: 1
                border.color: Theme.color.separator
                clip: true

                Canvas {
                    id: curveCanvas
                    anchors.fill: parent
                    anchors.margins: Theme.spacing.s8

                    onPaint: {
                        const ctx = getContext("2d");
                        const w = width;
                        const h = height;
                        if (w <= 0 || h <= 0)
                            return;
                        ctx.clearRect(0, 0, w, h);

                        const midY = h * 0.5;
                        const maxDb = 12.0;

                        // Horizontal grid (+6, 0, -6 dB)
                        ctx.lineWidth = 1;
                        ctx.strokeStyle = Theme.color.separator;
                        const levels = [-6, 0, 6];
                        for (let i = 0; i < levels.length; ++i) {
                            const y = midY - (levels[i] / maxDb) * (h * 0.44);
                            ctx.beginPath();
                            ctx.moveTo(0, y);
                            ctx.lineTo(w, y);
                            ctx.stroke();
                        }

                        // Vertical log-frequency grid (100 Hz, 1 kHz, 10 kHz)
                        const minLog = Math.log(20) / Math.LN10;
                        const maxLog = Math.log(20000) / Math.LN10;
                        const freqs = [100, 1000, 10000];
                        for (let j = 0; j < freqs.length; ++j) {
                            const x = ((Math.log(freqs[j]) / Math.LN10 - minLog) / (maxLog - minLog)) * w;
                            ctx.beginPath();
                            ctx.moveTo(x, 0);
                            ctx.lineTo(x, h);
                            ctx.stroke();
                        }

                        // Analytical response curve from PlaybackController
                        const pts = PlaybackController.eqCurvePoints(96);
                        if (!pts || pts.length < 2)
                            return;

                        ctx.beginPath();
                        for (let k = 0; k < pts.length; ++k) {
                            const x = (k / (pts.length - 1)) * w;
                            const db = Math.max(-maxDb, Math.min(maxDb, pts[k]));
                            const y = midY - (db / maxDb) * (h * 0.44);
                            if (k === 0)
                                ctx.moveTo(x, y);
                            else
                                ctx.lineTo(x, y);
                        }

                        // Soft translucent fill to 0 dB line
                        ctx.lineTo(w, midY);
                        ctx.lineTo(0, midY);
                        ctx.closePath();
                        ctx.fillStyle = PlaybackController.eqActive ? Theme.color.fillSelected : Theme.color.fillHover;
                        ctx.fill();

                        // Crisp foreground curve stroke
                        ctx.beginPath();
                        for (let k = 0; k < pts.length; ++k) {
                            const x = (k / (pts.length - 1)) * w;
                            const db = Math.max(-maxDb, Math.min(maxDb, pts[k]));
                            const y = midY - (db / maxDb) * (h * 0.44);
                            if (k === 0)
                                ctx.moveTo(x, y);
                            else
                                ctx.lineTo(x, y);
                        }
                        ctx.lineWidth = 2;
                        ctx.strokeStyle = PlaybackController.eqActive ? Theme.color.accent : Theme.color.labelTertiary;
                        ctx.stroke();

                        // Interactive band anchor dots (prominent in Parametric mode)
                        const bands = PlaybackController.eqBands;
                        if (bands && bands.length > 0) {
                            const count = Math.min(10, bands.length);
                            for (let b = 0; b < count; ++b) {
                                const band = bands[b];
                                const freq = Math.max(20, Math.min(20000, Number(band.frequency ?? 1000)));
                                const bx = ((Math.log(freq) / Math.LN10 - minLog) / (maxLog - minLog)) * w;
                                const by = midY - (Math.max(-maxDb, Math.min(maxDb, Number(band.gainDb ?? 0))) / maxDb) * (h * 0.44);
                                const isSel = panel.parametricMode && b === panel.selectedBand;
                                if (isSel) {
                                    ctx.beginPath();
                                    ctx.arc(bx, by, 6, 0, Math.PI * 2);
                                    ctx.fillStyle = Theme.color.fillSelected;
                                    ctx.fill();
                                }
                                if (panel.parametricMode || Math.abs(Number(band.gainDb ?? 0)) > 0.05) {
                                    ctx.beginPath();
                                    ctx.arc(bx, by, isSel ? 3.5 : 2.2, 0, Math.PI * 2);
                                    ctx.fillStyle = isSel || PlaybackController.eqActive
                                        ? Theme.color.accent : Theme.color.labelTertiary;
                                    ctx.fill();
                                }
                            }
                        }
                    }

                    Component.onCompleted: requestPaint()
                }

                Label {
                    anchors.left: parent.left
                    anchors.leftMargin: Theme.spacing.s8
                    anchors.top: parent.top
                    anchors.topMargin: Theme.spacing.s4
                    text: "+12"
                    textStyle: Theme.typography.micro
                    tabularNumbers: true
                    color: Theme.color.labelTertiary
                }
                Label {
                    anchors.left: parent.left
                    anchors.leftMargin: Theme.spacing.s8
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: Theme.spacing.s4
                    text: "−12 dB"
                    textStyle: Theme.typography.micro
                    tabularNumbers: true
                    color: Theme.color.labelTertiary
                }
                Label {
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.spacing.s8
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: Theme.spacing.s4
                    text: "20 Hz — 20 kHz"
                    textStyle: Theme.typography.micro
                    tabularNumbers: true
                    color: Theme.color.labelTertiary
                }
            }

            // Mode switcher: Graphic (simple 10-band faders) vs Parametric (Freq / Q / Type)
            SegmentedControl {
                anchors.horizontalCenter: parent.horizontalCenter
                segmentWidth: Math.floor((content.width - 4) / 2)
                options: [qsTr("Graphic (10-Band)"), qsTr("Parametric (PEQ)")]
                currentIndex: panel.parametricMode ? 1 : 0
                onActivated: index => panel.parametricMode = (index === 1)
            }

            // Preset chips + AutoEq/APO import toggle
            Row {
                width: parent.width
                spacing: Theme.spacing.s4

                Repeater {
                    model: [
                        { id: "flat", label: qsTr("Flat") },
                        { id: "bass", label: qsTr("Bass") },
                        { id: "vocal", label: qsTr("Vocal") },
                        { id: "acoustic", label: qsTr("Acoustic") },
                        { id: "electronic", label: qsTr("Electronic") }
                    ]

                    delegate: Rectangle {
                        id: presetChip
                        required property var modelData
                        readonly property bool selected: PlaybackController.eqPreset === modelData.id

                        width: Math.floor((content.width - 78 - 5 * Theme.spacing.s4) / 5)
                        height: 28
                        radius: Theme.radius.r8
                        color: selected ? Theme.color.fillSelected
                            : presetArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceSunken

                        Label {
                            anchors.centerIn: parent
                            text: presetChip.modelData.label
                            textStyle: presetChip.selected ? Theme.typography.captionStrong : Theme.typography.caption
                            color: presetChip.selected ? Theme.color.accent : Theme.color.labelPrimary
                        }

                        MouseArea {
                            id: presetArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                panel.activeCustomPreset = "";
                                PlaybackController.applyEqPreset(presetChip.modelData.id);
                            }
                        }
                    }
                }

                Rectangle {
                    id: apoChip
                    readonly property bool autoEqSelected: PlaybackController.eqPreset === "autoeq"
                        || PlaybackController.eqPreset.startsWith("hp:")
                    width: 78
                    height: 28
                    radius: Theme.radius.r8
                    color: panel.importOpen || autoEqSelected ? Theme.color.fillSelected
                        : apoArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceSunken

                    Label {
                        anchors.centerIn: parent
                        text: qsTr("AutoEq")
                        textStyle: panel.importOpen || apoChip.autoEqSelected
                            ? Theme.typography.captionStrong : Theme.typography.caption
                        color: panel.importOpen || apoChip.autoEqSelected
                            ? Theme.color.accent : Theme.color.labelPrimary
                    }

                    MouseArea {
                        id: apoArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            panel.importError = "";
                            panel.importOpen = !panel.importOpen;
                        }
                    }
                }
            }

            // Built-in Harman target & reference headphone compensation presets
            Row {
                width: parent.width
                spacing: Theme.spacing.s4

                Repeater {
                    model: [
                        { id: "harman", label: "Harman" },
                        { id: "hd600", label: "HD 600" },
                        { id: "hd650", label: "HD 650" },
                        { id: "sundara", label: "Sundara" },
                        { id: "airpodspro2", label: "AirPods Pro" }
                    ]

                    delegate: Rectangle {
                        id: hpChip
                        required property var modelData
                        readonly property bool selected: PlaybackController.eqPreset === modelData.id

                        width: Math.floor((content.width - 4 * Theme.spacing.s4) / 5)
                        height: 26
                        radius: Theme.radius.r8
                        color: selected ? Theme.color.fillSelected
                            : hpArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceSunken

                        Label {
                            anchors.centerIn: parent
                            text: hpChip.modelData.label
                            textStyle: hpChip.selected ? Theme.typography.captionStrong : Theme.typography.caption
                            color: hpChip.selected ? Theme.color.accent : Theme.color.labelSecondary
                        }

                        MouseArea {
                            id: hpArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                panel.activeCustomPreset = "";
                                PlaybackController.applyEqPreset(hpChip.modelData.id);
                            }
                        }
                    }
                }
            }

            // Inline Save Custom EQ Preset bar
            Item {
                width: parent.width
                height: Math.max(28, confirmSavePresetBtn.implicitHeight)
                visible: panel.savePresetOpen

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: confirmSavePresetBtn.left
                    anchors.rightMargin: Theme.spacing.s8
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    radius: Theme.radius.r8
                    color: Theme.color.surfaceSunken
                    border.width: 1
                    border.color: savePresetInput.activeFocus ? Theme.color.accent : Theme.color.separator

                    TextInput {
                        id: savePresetInput
                        anchors.fill: parent
                        anchors.leftMargin: Theme.spacing.s12
                        anchors.rightMargin: Theme.spacing.s12
                        verticalAlignment: TextInput.AlignVCenter
                        color: Theme.color.labelPrimary
                        selectionColor: Theme.color.fillSelected
                        selectedTextColor: Theme.color.labelPrimary
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.typography.caption.size
                        clip: true
                        onAccepted: confirmSavePresetBtn.clicked()

                        Label {
                            visible: savePresetInput.text.length === 0
                            anchors.fill: parent
                            verticalAlignment: Text.AlignVCenter
                            text: qsTr("Preset name (e.g. HD 800S, Desk Speakers)…")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelTertiary
                        }
                    }
                }

                Button {
                    id: confirmSavePresetBtn
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    variant: "tinted"
                    text: qsTr("Save")
                    enabled: savePresetInput.text.trim().length > 0
                    onClicked: {
                        const trimmed = savePresetInput.text.trim();
                        if (trimmed.length === 0)
                            return;
                        if (UserLibrary.saveEqPreset(trimmed, PlaybackController.exportEqualizerApo())) {
                            panel.activeCustomPreset = trimmed;
                            savePresetInput.text = "";
                            panel.savePresetOpen = false;
                        }
                    }
                }
            }

            // Saved custom user PEQ presets (stored in user.db schema v13)
            Flow {
                width: parent.width
                spacing: Theme.spacing.s4
                visible: panel.customPresets.length > 0

                Repeater {
                    model: panel.customPresets

                    delegate: Rectangle {
                        id: userPresetChip
                        required property var modelData
                        readonly property bool selected: panel.activeCustomPreset.length > 0
                            && panel.activeCustomPreset.toLowerCase() === String(modelData.name).toLowerCase()

                        width: userPresetRow.implicitWidth + 2 * Theme.spacing.s8
                        height: 24
                        radius: Theme.radius.r8
                        color: selected ? Theme.color.fillSelected
                            : userPresetArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceSunken
                        border.width: 1
                        border.color: selected ? Theme.color.accent : Theme.color.separator

                        MouseArea {
                            id: userPresetArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                if (PlaybackController.importEqualizerApo(userPresetChip.modelData.apoText)) {
                                    panel.activeCustomPreset = userPresetChip.modelData.name;
                                }
                            }
                        }

                        Row {
                            id: userPresetRow
                            anchors.centerIn: parent
                            spacing: Theme.spacing.s4

                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: userPresetChip.modelData.name
                                textStyle: userPresetChip.selected ? Theme.typography.captionStrong : Theme.typography.caption
                                color: userPresetChip.selected ? Theme.color.accent : Theme.color.labelPrimary
                            }

                            Item {
                                width: 14
                                height: 14
                                anchors.verticalCenter: parent.verticalCenter

                                Label {
                                    anchors.centerIn: parent
                                    text: "×"
                                    textStyle: Theme.typography.caption
                                    color: delPresetArea.containsMouse ? Theme.color.accent : Theme.color.labelTertiary
                                }

                                MouseArea {
                                    id: delPresetArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: mouse => {
                                        mouse.accepted = true;
                                        if (userPresetChip.selected) {
                                            panel.activeCustomPreset = "";
                                        }
                                        UserLibrary.deleteEqPreset(userPresetChip.modelData.name);
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // Optional inline Offline + Open-Source OPRA Headphone Database & Equalizer APO drawer
            Column {
                width: parent.width
                visible: panel.importOpen
                spacing: Theme.spacing.s8

                // OPRA Open Headphone Catalog header (opt-in sync, CC BY-SA 4.0 attribution)
                Item {
                    width: parent.width
                    height: Math.max(opraMetaCol.implicitHeight, opraSyncBtn.implicitHeight)

                    Column {
                        id: opraMetaCol
                        anchors.left: parent.left
                        anchors.right: opraSyncBtn.left
                        anchors.rightMargin: Theme.spacing.s8
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: PlaybackController.opraProfileCount > 0
                                ? qsTr("OPRA Open Catalog · %1 profiles (+37 built-in)").arg(PlaybackController.opraProfileCount)
                                : qsTr("Headphone EQ · 37 built-in (Sync OPRA for 4,000+)")
                            textStyle: Theme.typography.captionStrong
                            color: Theme.color.labelPrimary
                        }
                        Label {
                            width: parent.width
                            text: PlaybackController.opraStatus !== ""
                                ? PlaybackController.opraStatus
                                : qsTr("OPRA (CC BY-SA 4.0) · Oratory1990 / AutoEQ / Community")
                            textStyle: Theme.typography.micro
                            color: Theme.color.labelTertiary
                        }
                    }

                    Rectangle {
                        id: opraSyncBtn
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        width: opraSyncLbl.implicitWidth + 2 * Theme.spacing.s12
                        height: 24
                        radius: Theme.radius.r8
                        color: opraSyncArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceSunken
                        border.width: 1
                        border.color: PlaybackController.opraSyncing ? Theme.color.accent : Theme.color.separator

                        Label {
                            id: opraSyncLbl
                            anchors.centerIn: parent
                            text: PlaybackController.opraSyncing
                                ? qsTr("Syncing…")
                                : (PlaybackController.opraProfileCount > 0 ? qsTr("Refresh OPRA") : qsTr("Sync OPRA"))
                            textStyle: Theme.typography.micro
                            color: PlaybackController.opraSyncing ? Theme.color.accent : Theme.color.labelSecondary
                        }
                        MouseArea {
                            id: opraSyncArea
                            anchors.fill: parent
                            enabled: !PlaybackController.opraSyncing
                            hoverEnabled: true
                            cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                            onClicked: PlaybackController.syncOpraCatalog()
                        }
                    }
                }

                // AutoEQ / OPRA Headphone & IEM search box
                Rectangle {
                    width: parent.width
                    height: 30
                    radius: Theme.radius.r8
                    color: Theme.color.surfaceSunken
                    border.width: 1
                    border.color: hpSearchInput.activeFocus ? Theme.color.accent : Theme.color.separator

                    TextInput {
                        id: hpSearchInput
                        anchors.fill: parent
                        anchors.leftMargin: Theme.spacing.s12
                        anchors.rightMargin: Theme.spacing.s12
                        verticalAlignment: TextInput.AlignVCenter
                        color: Theme.color.labelPrimary
                        selectionColor: Theme.color.fillSelected
                        selectedTextColor: Theme.color.labelPrimary
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.typography.caption.size
                        clip: true
                        text: panel.hpQuery
                        onTextChanged: panel.hpQuery = text

                        Label {
                            visible: hpSearchInput.text.length === 0
                            anchors.fill: parent
                            verticalAlignment: Text.AlignVCenter
                            text: qsTr("Search offline headphones & IEMs (HD 600, Sundara, Blessing 3…)")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelTertiary
                        }
                    }
                }

                // Matching headphone profiles list
                Rectangle {
                    visible: panel.hpMatches.length > 0
                    width: parent.width
                    height: Math.min(168, panel.hpMatches.length * 34)
                    radius: Theme.radius.r8
                    color: Theme.color.surfaceSunken
                    border.width: 1
                    border.color: Theme.color.separator
                    clip: true

                    ListView {
                        id: hpList
                        anchors.fill: parent
                        model: panel.hpMatches
                        boundsBehavior: Flickable.StopAtBounds
                        delegate: Item {
                            id: hpRow
                            required property var modelData
                            readonly property bool active: PlaybackController.eqPreset === ("hp:" + modelData.id)
                            width: hpList.width
                            height: 34

                            Rectangle {
                                anchors.fill: parent
                                anchors.margins: Theme.spacing.s2
                                radius: Theme.radius.r8
                                color: hpRow.active ? Theme.color.fillSelected
                                    : hpRowArea.containsMouse ? Theme.color.fillHover : "transparent"
                            }

                            Label {
                                anchors.left: parent.left
                                anchors.leftMargin: Theme.spacing.s12
                                anchors.right: hpTypeTag.left
                                anchors.rightMargin: Theme.spacing.s8
                                anchors.verticalCenter: parent.verticalCenter
                                text: hpRow.modelData.brand + " " + hpRow.modelData.model
                                textStyle: hpRow.active ? Theme.typography.captionStrong : Theme.typography.caption
                                color: hpRow.active ? Theme.color.accent : Theme.color.labelPrimary
                            }

                            Label {
                                id: hpTypeTag
                                anchors.right: parent.right
                                anchors.rightMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                text: hpRow.modelData.author && hpRow.modelData.author !== "Built-in"
                                    ? (hpRow.modelData.author + " · " + hpRow.modelData.formFactor)
                                    : hpRow.modelData.formFactor
                                textStyle: Theme.typography.micro
                                color: Theme.color.labelTertiary
                            }

                            MouseArea {
                                id: hpRowArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: PlaybackController.applyHeadphonePreset(hpRow.modelData.id)
                            }
                        }
                    }
                }

                Rectangle {
                    width: parent.width
                    height: 68
                    radius: Theme.radius.r8
                    color: Theme.color.surfaceSunken
                    border.width: 1
                    border.color: apoEdit.activeFocus ? Theme.color.accent : Theme.color.separator
                    clip: true

                    TextEdit {
                        id: apoEdit
                        anchors.fill: parent
                        anchors.margins: Theme.spacing.s8
                        color: Theme.color.labelPrimary
                        selectionColor: Theme.color.fillSelected
                        selectedTextColor: Theme.color.labelPrimary
                        font.family: Fonts.uiFamily
                        font.pixelSize: Theme.typography.caption.size
                        wrapMode: TextEdit.Wrap

                        Label {
                            visible: apoEdit.text.length === 0
                            anchors.fill: parent
                            text: qsTr("Paste Equalizer APO / AutoEq text (Preamp & Filter lines)…")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelTertiary
                            wrapMode: Text.WordWrap
                        }
                    }
                }

                Item {
                    width: parent.width
                    height: applyApoBtn.implicitHeight

                    Label {
                        anchors.left: parent.left
                        anchors.right: applyApoBtn.left
                        anchors.rightMargin: Theme.spacing.s8
                        anchors.verticalCenter: parent.verticalCenter
                        visible: panel.importError.length > 0
                        text: panel.importError
                        textStyle: Theme.typography.caption
                        color: Theme.color.danger
                    }

                    Button {
                        id: applyApoBtn
                        anchors.right: parent.right
                        variant: "primary"
                        text: qsTr("Import")
                        onClicked: {
                            if (PlaybackController.importEqualizerApo(apoEdit.text)) {
                                panel.importError = "";
                                panel.importOpen = false;
                            } else {
                                panel.importError = qsTr("No valid Filter lines found.");
                            }
                        }
                    }
                }
            }

            // Preamp slider (-12 dB .. +6 dB)
            Item {
                width: parent.width
                height: Math.max(24, autoPreampBtn.implicitHeight)

                Label {
                    id: preampTitle
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Preamp")
                    textStyle: Theme.typography.captionStrong
                    color: Theme.color.labelSecondary
                }

                Slider {
                    anchors.left: preampTitle.right
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.right: preampValue.left
                    anchors.rightMargin: Theme.spacing.s12
                    anchors.verticalCenter: parent.verticalCenter
                    value: (PlaybackController.eqPreampDb + 12.0) / 18.0
                    stepSize: 0.5 / 18.0
                    fillColor: PlaybackController.eqEnabled ? Theme.color.accent : Theme.color.labelSecondary
                    accessibleName: qsTr("Equalizer preamp")
                    onMoved: v => PlaybackController.eqPreampDb = Math.round((v * 18.0 - 12.0) * 2.0) / 2.0
                    onCommitted: v => PlaybackController.eqPreampDb = Math.round((v * 18.0 - 12.0) * 2.0) / 2.0
                }

                Label {
                    id: preampValue
                    anchors.right: autoPreampBtn.left
                    anchors.rightMargin: Theme.spacing.s8
                    anchors.verticalCenter: parent.verticalCenter
                    width: 52
                    horizontalAlignment: Text.AlignRight
                    text: panel.formatDb(PlaybackController.eqPreampDb) + " dB"
                    textStyle: Theme.typography.caption
                    tabularNumbers: true
                    color: Theme.color.labelSecondary
                }

                Button {
                    id: autoPreampBtn
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    variant: "plain"
                    text: qsTr("Auto")
                    Accessible.name: qsTr("Auto-level equalizer preamp")
                    onClicked: PlaybackController.autoLevelEqPreamp()
                }
            }

            // 10-band vertical faders (double-click any band to zero)
            Row {
                id: faderRow
                width: parent.width
                height: 148
                opacity: PlaybackController.eqEnabled ? 1.0 : 0.45

                Behavior on opacity {
                    NumberAnimation { duration: Motion.durationShort; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
                }

                Repeater {
                    model: PlaybackController.eqBands

                    delegate: Item {
                        id: bandCol
                        required property int index
                        required property var modelData
                        readonly property int count: Math.max(1, PlaybackController.eqBands.length)
                        readonly property real gain: modelData.gainDb
                        readonly property real norm: (12.0 - gain) / 24.0 // 0 = +12 dB (top), 1 = -12 dB (bottom)

                        visible: index < 10
                        width: content.width / Math.min(10, count)
                        height: faderRow.height
                        opacity: bandCol.modelData.enabled === false ? 0.35 : 1.0

                        Label {
                            id: gainReadout
                            anchors.top: parent.top
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: panel.formatDb(bandCol.gain)
                            textStyle: Theme.typography.micro
                            tabularNumbers: true
                            color: Math.abs(bandCol.gain) > 0.05 && PlaybackController.eqEnabled
                                ? Theme.color.accent : Theme.color.labelTertiary
                        }

                        Item {
                            id: faderTrackBox
                            anchors.top: gainReadout.bottom
                            anchors.topMargin: Theme.spacing.s4
                            anchors.bottom: freqLabel.top
                            anchors.bottomMargin: Theme.spacing.s4
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: parent.width

                            // Background vertical track
                            Rectangle {
                                id: vTrack
                                anchors.horizontalCenter: parent.horizontalCenter
                                y: 6
                                width: 4
                                height: parent.height - 12
                                radius: 2
                                color: Theme.color.fillTrack

                                // 0 dB center notch
                                Rectangle {
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    y: parent.height / 2 - 0.5
                                    width: 10
                                    height: 1
                                    color: Theme.color.separator
                                }

                                // Fill between 0 dB and current gain
                                Rectangle {
                                    readonly property real midY: vTrack.height * 0.5
                                    readonly property real knobY: vTrack.height * bandCol.norm
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    y: Math.min(midY, knobY)
                                    width: vTrack.width
                                    height: Math.abs(knobY - midY)
                                    radius: 2
                                    color: PlaybackController.eqEnabled ? Theme.color.accent : Theme.color.labelSecondary
                                }
                            }

                            // Draggable circular knob
                            Rectangle {
                                anchors.horizontalCenter: parent.horizontalCenter
                                y: 6 + vTrack.height * bandCol.norm - height / 2
                                width: bandArea.containsMouse || bandArea.pressed ? 14 : 11
                                height: width
                                radius: width / 2
                                color: bandArea.pressed ? Theme.color.accent : Theme.color.labelPrimary
                                border.width: 1.5
                                border.color: Theme.color.surfaceRaised
                            }

                            MouseArea {
                                id: bandArea
                                anchors.fill: parent
                                hoverEnabled: true
                                preventStealing: true
                                cursorShape: Qt.PointingHandCursor

                                function applyY(my: real) {
                                    const t = Math.max(0.0, Math.min(1.0, (my - 6.0) / Math.max(1.0, vTrack.height)));
                                    const db = Math.round((12.0 - t * 24.0) * 2.0) / 2.0; // 0.5 dB steps
                                    PlaybackController.setEqBandGain(bandCol.index, db);
                                }

                                onPressed: mouse => {
                                    panel.selectedBand = bandCol.index;
                                    applyY(mouse.y);
                                }
                                onPositionChanged: mouse => {
                                    if (pressed)
                                        applyY(mouse.y);
                                }
                                onDoubleClicked: {
                                    panel.selectedBand = bandCol.index;
                                    PlaybackController.setEqBandGain(bandCol.index, 0.0);
                                }
                            }
                        }

                        Label {
                            id: freqLabel
                            anchors.bottom: parent.bottom
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: bandCol.modelData.label
                            textStyle: panel.parametricMode && panel.selectedBand === bandCol.index
                                ? Theme.typography.captionStrong : Theme.typography.micro
                            tabularNumbers: true
                            color: panel.parametricMode && panel.selectedBand === bandCol.index
                                ? Theme.color.accent : Theme.color.labelSecondary
                        }
                    }
                }
            }

            // Parametric Band Inspector: per-band Filter Type, Frequency (20 Hz–20 kHz), and Q factor
            Rectangle {
                id: peqInspector
                visible: panel.parametricMode
                width: parent.width
                height: peqCol.implicitHeight + 2 * Theme.spacing.s12
                radius: Theme.radius.r12
                color: Theme.color.surfaceSunken
                border.width: 1
                border.color: Theme.color.separator

                Column {
                    id: peqCol
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: Theme.spacing.s12
                    spacing: Theme.spacing.s8

                    Item {
                        width: parent.width
                        height: 24

                        Row {
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: Theme.spacing.s8

                            Label {
                                id: bandTitleLbl
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Band %1").arg(Number(panel.activeBand.index ?? 0) + 1)
                                textStyle: Theme.typography.captionStrong
                                color: Theme.color.accent
                            }

                            // Per-band independent On/Bypass toggle (preserves Freq/Q/Gain)
                            Rectangle {
                                id: bandEnableChip
                                readonly property int bandIdx: Number(panel.activeBand.index ?? 0)
                                readonly property bool bandOn: panel.activeBand.enabled !== false
                                anchors.verticalCenter: parent.verticalCenter
                                width: bandEnableLbl.implicitWidth + 2 * Theme.spacing.s8
                                height: 22
                                radius: height / 2
                                color: bandOn ? Theme.color.fillSelected
                                    : bandEnableArea.containsMouse ? Theme.color.fillHover : Theme.color.bgWindow
                                border.width: 1
                                border.color: bandOn ? Theme.color.accent : Theme.color.separator

                                Label {
                                    id: bandEnableLbl
                                    anchors.centerIn: parent
                                    text: bandEnableChip.bandOn ? qsTr("Active") : qsTr("Muted")
                                    textStyle: Theme.typography.micro
                                    color: bandEnableChip.bandOn ? Theme.color.accent : Theme.color.labelTertiary
                                }
                                MouseArea {
                                    id: bandEnableArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        PlaybackController.setEqBandEnabled(bandEnableChip.bandIdx, !bandEnableChip.bandOn);
                                    }
                                }
                            }

                            // FabFilter-style Band Solo bandpass audition toggle
                            Rectangle {
                                id: soloChip
                                readonly property int bandIdx: Number(panel.activeBand.index ?? 0)
                                readonly property bool soloing: PlaybackController.eqSoloBand === bandIdx
                                anchors.verticalCenter: parent.verticalCenter
                                width: soloLbl.implicitWidth + 2 * Theme.spacing.s8
                                height: 22
                                radius: height / 2
                                color: soloing ? Theme.color.accentFill
                                    : soloArea.containsMouse ? Theme.color.fillHover : Theme.color.bgWindow
                                border.width: 1
                                border.color: soloing ? Theme.color.accent : Theme.color.separator

                                Label {
                                    id: soloLbl
                                    anchors.centerIn: parent
                                    text: qsTr("Solo")
                                    textStyle: Theme.typography.micro
                                    color: soloChip.soloing ? Theme.color.onAccentFill : Theme.color.labelSecondary
                                }
                                MouseArea {
                                    id: soloArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        PlaybackController.eqSoloBand = soloChip.soloing ? -1 : soloChip.bandIdx;
                                    }
                                }
                            }
                        }
                    }

                    // All 6 studio 64-bit biquad filter topologies
                    Flow {
                        width: parent.width
                        spacing: Theme.spacing.s4

                        Repeater {
                            model: [
                                { id: "peak", label: qsTr("Peak") },
                                { id: "lowshelf", label: qsTr("Low Shelf") },
                                { id: "highshelf", label: qsTr("High Shelf") },
                                { id: "lowpass", label: qsTr("LPF") },
                                { id: "highpass", label: qsTr("HPF") },
                                { id: "notch", label: qsTr("Notch") }
                            ]

                            delegate: Rectangle {
                                id: ftChip
                                required property var modelData
                                readonly property bool active: String(panel.activeBand.type ?? "peak") === modelData.id
                                width: ftLbl.implicitWidth + 2 * Theme.spacing.s8
                                height: 22
                                radius: height / 2
                                color: active ? Theme.color.fillSelected
                                    : ftArea.containsMouse ? Theme.color.fillHover : Theme.color.bgWindow
                                border.width: 1
                                border.color: active ? Theme.color.accent : Theme.color.separator

                                Label {
                                    id: ftLbl
                                    anchors.centerIn: parent
                                    text: ftChip.modelData.label
                                    textStyle: ftChip.active ? Theme.typography.captionStrong : Theme.typography.micro
                                    color: ftChip.active ? Theme.color.accent : Theme.color.labelSecondary
                                }
                                MouseArea {
                                    id: ftArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        PlaybackController.setEqBandParams(
                                            Number(panel.activeBand.index ?? 0),
                                            ftChip.modelData.id,
                                            Number(panel.activeBand.frequency ?? 1000),
                                            Number(panel.activeBand.q ?? 1.41),
                                            Number(panel.activeBand.gainDb ?? 0));
                                    }
                                }
                            }
                        }
                    }

                    // Frequency (logarithmic 20 Hz .. 20000 Hz)
                    Item {
                        width: parent.width
                        height: 22

                        Label {
                            id: freqKeyLbl
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            width: 44
                            text: qsTr("Freq")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelSecondary
                        }

                        Slider {
                            anchors.left: freqKeyLbl.right
                            anchors.leftMargin: Theme.spacing.s8
                            anchors.right: freqValLbl.left
                            anchors.rightMargin: Theme.spacing.s8
                            anchors.verticalCenter: parent.verticalCenter
                            readonly property real minLog: Math.log(20) / Math.LN10
                            readonly property real maxLog: Math.log(20000) / Math.LN10
                            value: (Math.log(Math.max(20, Math.min(20000, Number(panel.activeBand.frequency ?? 1000)))) / Math.LN10 - minLog)
                                / (maxLog - minLog)
                            fillColor: Theme.color.accent
                            accessibleName: qsTr("Band frequency")
                            onMoved: v => {
                                const hz = Math.round(Math.pow(10, minLog + v * (maxLog - minLog)));
                                PlaybackController.setEqBandParams(
                                    Number(panel.activeBand.index ?? 0),
                                    String(panel.activeBand.type ?? "peak"),
                                    hz,
                                    Number(panel.activeBand.q ?? 1.41),
                                    Number(panel.activeBand.gainDb ?? 0));
                            }
                        }

                        Label {
                            id: freqValLbl
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            width: 60
                            horizontalAlignment: Text.AlignRight
                            text: {
                                const hz = Number(panel.activeBand.frequency ?? 1000);
                                return hz >= 1000 ? (hz / 1000).toFixed(2) + " kHz" : Math.round(hz) + " Hz";
                            }
                            textStyle: Theme.typography.caption
                            tabularNumbers: true
                            color: Theme.color.labelSecondary
                        }
                    }

                    // Q Factor (0.30 .. 10.00, log-scaled)
                    Item {
                        width: parent.width
                        height: 22

                        Label {
                            id: qKeyLbl
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            width: 44
                            text: qsTr("Q")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelSecondary
                        }

                        Slider {
                            anchors.left: qKeyLbl.right
                            anchors.leftMargin: Theme.spacing.s8
                            anchors.right: qValLbl.left
                            anchors.rightMargin: Theme.spacing.s8
                            anchors.verticalCenter: parent.verticalCenter
                            readonly property real minLog: Math.log(0.3) / Math.LN10
                            readonly property real maxLog: Math.log(10.0) / Math.LN10
                            value: (Math.log(Math.max(0.3, Math.min(10.0, Number(panel.activeBand.q ?? 1.41)))) / Math.LN10 - minLog)
                                / (maxLog - minLog)
                            fillColor: Theme.color.accent
                            accessibleName: qsTr("Band Q factor")
                            onMoved: v => {
                                const nextQ = Math.round(Math.pow(10, minLog + v * (maxLog - minLog)) * 100) / 100;
                                PlaybackController.setEqBandParams(
                                    Number(panel.activeBand.index ?? 0),
                                    String(panel.activeBand.type ?? "peak"),
                                    Number(panel.activeBand.frequency ?? 1000),
                                    nextQ,
                                    Number(panel.activeBand.gainDb ?? 0));
                            }
                        }

                        Label {
                            id: qValLbl
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            width: 60
                            horizontalAlignment: Text.AlignRight
                            text: Number(panel.activeBand.q ?? 1.41).toFixed(2)
                            textStyle: Theme.typography.caption
                            tabularNumbers: true
                            color: Theme.color.labelSecondary
                        }
                    }
                }
            }
        }
    }
}
