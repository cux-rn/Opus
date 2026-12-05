// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import Opus.Design

/// Opus-exclusive interactive Lyrics Editor & Tap-to-Sync Studio (FEATURE_MATRIX §8).
/// Lets listeners paste/edit plain or synced lyrics, tap Space in real time while listening to stamp
/// 0.01 s LRC timestamps, fine-tune lines by +/- 0.1 s, copy LRC, or bind to the current track
/// strictly inside Opus's own cache directory (never modifies user music folders).
Item {
    id: studio

    property bool open: false
    property color stageAccent: Theme.darkPalette.accent
    property bool editTextMode: false
    property var draftLines: []
    property int activeRow: 0
    property string statusMessage: ""

    signal closed()

    opacity: studio.open ? 1.0 : 0.0
    visible: opacity > 0.005 || studioAppear.value > 0.005
    enabled: studio.open
    focus: studio.open

    Spring {
        id: studioAppear
        spec: Motion.snappy
        target: studio.open ? 1 : 0
    }

    Behavior on opacity {
        NumberAnimation {
            duration: Motion.reduceMotion ? 0 : (studio.open ? Motion.durationShort : Motion.durationMicro)
            easing.type: Easing.BezierSpline
            easing.bezierCurve: studio.open ? Motion.easeStandard : Motion.easeExit
        }
    }

    onOpenChanged: {
        if (open) {
            loadFromCurrentLyrics();
            forceActiveFocus();
        }
    }

    Component.onCompleted: {
        if (open) {
            loadFromCurrentLyrics();
        }
    }

    function loadFromCurrentLyrics(): void {
        const current = LyricsModel.exportCurrentLrcText();
        rawEditor.text = current;
        const parsed = LyricsModel.parseStudioDraft(current);
        studio.draftLines = parsed;
        studio.activeRow = 0;
        studio.editTextMode = parsed.length === 0;
        studio.statusMessage = "";
    }

    function syncTextToDraft(): void {
        const parsed = LyricsModel.parseStudioDraft(rawEditor.text);
        studio.draftLines = parsed;
        if (studio.activeRow >= parsed.length)
            studio.activeRow = Math.max(0, parsed.length - 1);
    }

    function syncDraftToText(): void {
        rawEditor.text = LyricsModel.buildStudioLrc(studio.draftLines);
    }

    function stampActiveLine(): void {
        if (studio.draftLines.length === 0)
            return;
        const idx = Math.max(0, Math.min(studio.activeRow, studio.draftLines.length - 1));
        const posMs = Math.max(0, Math.round(PlaybackController.extrapolatedPosition() * 1000.0));
        const updated = studio.draftLines.slice();
        const row = Object.assign({}, updated[idx]);
        row.timeMs = posMs;
        updated[idx] = row;
        studio.draftLines = updated;
        if (idx + 1 < updated.length)
            studio.activeRow = idx + 1;
        studio.statusMessage = "";
    }

    function nudgeLineMs(index: int, deltaMs: int): void {
        if (index < 0 || index >= studio.draftLines.length)
            return;
        const updated = studio.draftLines.slice();
        const row = Object.assign({}, updated[index]);
        const base = Number(row.timeMs) >= 0 ? Number(row.timeMs) : 0;
        row.timeMs = Math.max(0, base + deltaMs);
        updated[index] = row;
        studio.draftLines = updated;
    }

    function currentLrcOutput(): string {
        return studio.editTextMode ? rawEditor.text : LyricsModel.buildStudioLrc(studio.draftLines);
    }

    Keys.onEscapePressed: studio.closed()
    Keys.onUpPressed: event => {
        if (!studio.editTextMode && studio.draftLines.length > 0) {
            studio.activeRow = Math.max(0, studio.activeRow - 1);
            event.accepted = true;
        }
    }
    Keys.onDownPressed: event => {
        if (!studio.editTextMode && studio.draftLines.length > 0) {
            studio.activeRow = Math.min(studio.draftLines.length - 1, studio.activeRow + 1);
            event.accepted = true;
        }
    }
    Keys.onSpacePressed: event => {
        if (!studio.editTextMode && !rawEditor.activeFocus) {
            studio.stampActiveLine();
            event.accepted = true;
        }
    }

    // Backdrop scrim
    MouseArea {
        anchors.fill: parent
        onClicked: studio.closed()
    }

    Rectangle {
        anchors.fill: parent
        color: Qt.rgba(0, 0, 0, 0.56)
    }

    Rectangle {
        id: card
        anchors.centerIn: parent
        width: Math.min(720, parent.width - Theme.spacing.s32)
        height: Math.min(620, parent.height - Theme.spacing.s32)
        radius: Theme.radius.r16
        color: Theme.darkPalette.surfaceRaised
        border.width: 1
        border.color: Theme.darkPalette.separator
        scale: Motion.reduceMotion ? 1.0 : (0.95 + 0.05 * studioAppear.value)
        transform: Translate { y: Motion.reduceMotion ? 0 : (1.0 - studioAppear.value) * 12 }

        MouseArea {
            anchors.fill: parent
        }

        Column {
            anchors.fill: parent
            anchors.margins: Theme.spacing.s20
            spacing: Theme.spacing.s12

            // Header bar
            Item {
                width: parent.width
                height: 32

                Column {
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.spacing.s2

                    Label {
                        text: qsTr("Lyrics Studio")
                        textStyle: Theme.typography.title2
                        color: Theme.darkPalette.labelPrimary
                    }
                    Label {
                        text: qsTr("Tap Space while playing to stamp 0.01 s timestamps, or edit LRC text directly.")
                        textStyle: Theme.typography.caption
                        color: Theme.darkPalette.labelSecondary
                    }
                }

                Row {
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.spacing.s8

                    // Dark-stage mode switcher (always legible on dark Now Playing stage in any theme)
                    Rectangle {
                        width: 216
                        height: 30
                        radius: Theme.radius.r8
                        color: Theme.darkPalette.surfaceSunken

                        Row {
                            anchors.fill: parent
                            anchors.margins: Theme.spacing.s2
                            spacing: Theme.spacing.s2

                            Repeater {
                                model: [
                                    { edit: false, label: qsTr("Tap-to-Sync") },
                                    { edit: true, label: qsTr("Edit LRC") }
                                ]

                                delegate: Rectangle {
                                    id: modeChip
                                    required property var modelData
                                    readonly property bool selected: studio.editTextMode === modelData.edit

                                    width: Math.floor((parent.width - Theme.spacing.s2) / 2)
                                    height: parent.height
                                    radius: Theme.radius.r8
                                    color: selected
                                        ? Qt.rgba(studio.stageAccent.r, studio.stageAccent.g, studio.stageAccent.b, 0.28)
                                        : modeArea.containsMouse ? Theme.darkPalette.fillHover : "transparent"

                                    Label {
                                        anchors.centerIn: parent
                                        text: modeChip.modelData.label
                                        textStyle: modeChip.selected ? Theme.typography.captionStrong : Theme.typography.caption
                                        color: modeChip.selected ? Theme.darkPalette.labelPrimary : Theme.darkPalette.labelSecondary
                                    }

                                    MouseArea {
                                        id: modeArea
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: {
                                            if (!modeChip.modelData.edit && studio.editTextMode) {
                                                studio.syncTextToDraft();
                                                studio.editTextMode = false;
                                                studio.forceActiveFocus();
                                            } else if (modeChip.modelData.edit && !studio.editTextMode) {
                                                studio.syncDraftToText();
                                                studio.editTextMode = true;
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }

                    IconButton {
                        width: 28
                        height: 28
                        iconSize: 16
                        iconName: "close"
                        iconColor: Theme.darkPalette.labelSecondary
                        accessibleName: qsTr("Close")
                        onClicked: studio.closed()
                    }
                }
            }

            // Main body: either Tap-to-Sync list or Raw LRC TextEdit
            Rectangle {
                width: parent.width
                height: card.height - 2 * Theme.spacing.s20 - 32 - 44 - 40 - 3 * Theme.spacing.s12
                radius: Theme.radius.r12
                color: Theme.darkPalette.surfaceSunken
                border.width: 1
                border.color: Theme.darkPalette.separator
                clip: true

                // Mode A: Tap-to-Sync interactive list
                ListView {
                    id: tapList
                    opacity: studio.editTextMode ? 0.0 : 1.0
                    visible: opacity > 0.01
                    enabled: !studio.editTextMode
                    anchors.fill: parent
                    anchors.margins: Theme.spacing.s8
                    model: studio.draftLines
                    spacing: Theme.spacing.s4
                    clip: true
                    currentIndex: studio.activeRow
                    highlightMoveDuration: Motion.reduceMotion ? 0 : 120

                    Behavior on opacity {
                        NumberAnimation {
                            duration: Motion.reduceMotion ? 0 : Motion.durationShort
                            easing.type: Easing.BezierSpline
                            easing.bezierCurve: Motion.easeStandard
                        }
                    }

                    Label {
                        anchors.centerIn: parent
                        visible: studio.draftLines.length === 0
                        text: qsTr("Switch to Edit LRC to paste lyric lines, then return to Tap-to-Sync.")
                        textStyle: Theme.typography.callout
                        color: Theme.darkPalette.labelSecondary
                    }

                    delegate: Rectangle {
                        id: tapRow
                        required property int index
                        required property var modelData
                        readonly property bool isCurrent: index === studio.activeRow
                        readonly property real timeMsVal: Number(modelData.timeMs ?? -1)

                        width: tapList.width
                        height: 36
                        radius: Theme.radius.r8
                        color: isCurrent
                            ? Qt.rgba(studio.stageAccent.r, studio.stageAccent.g, studio.stageAccent.b, 0.24)
                            : tapRowArea.containsMouse ? Theme.darkPalette.fillHover : "transparent"

                        MouseArea {
                            id: tapRowArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                studio.activeRow = tapRow.index;
                                studio.forceActiveFocus();
                            }
                            onDoubleClicked: {
                                if (tapRow.timeMsVal >= 0)
                                    PlaybackController.seek(tapRow.timeMsVal / 1000.0);
                            }
                        }

                        Row {
                            anchors.fill: parent
                            anchors.leftMargin: Theme.spacing.s8
                            anchors.rightMargin: Theme.spacing.s8
                            spacing: Theme.spacing.s8

                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                width: 84
                                text: tapRow.timeMsVal >= 0
                                    ? LyricsModel.formatTimestamp(tapRow.timeMsVal / 1000.0)
                                    : "[--:--.--]"
                                textStyle: Theme.typography.captionStrong
                                color: tapRow.timeMsVal >= 0 ? studio.stageAccent : Theme.darkPalette.labelTertiary
                            }

                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                width: Math.max(120, parent.width - 84 - 84 - 2 * Theme.spacing.s8)
                                text: String(tapRow.modelData.text ?? "")
                                textStyle: tapRow.isCurrent ? Theme.typography.body : Theme.typography.callout
                                color: tapRow.isCurrent ? Theme.darkPalette.labelPrimary : Theme.darkPalette.labelSecondary
                                elide: Text.ElideRight
                            }

                            Row {
                                anchors.verticalCenter: parent.verticalCenter
                                width: 76
                                spacing: Theme.spacing.s4

                                Rectangle {
                                    width: 34
                                    height: 22
                                    radius: Theme.radius.r4
                                    color: minusBtn.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceRaised

                                    Label {
                                        anchors.centerIn: parent
                                        text: "-0.1"
                                        textStyle: Theme.typography.micro
                                        color: Theme.darkPalette.labelSecondary
                                    }
                                    MouseArea {
                                        id: minusBtn
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: studio.nudgeLineMs(tapRow.index, -100)
                                    }
                                }

                                Rectangle {
                                    width: 34
                                    height: 22
                                    radius: Theme.radius.r4
                                    color: plusBtn.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceRaised

                                    Label {
                                        anchors.centerIn: parent
                                        text: "+0.1"
                                        textStyle: Theme.typography.micro
                                        color: Theme.darkPalette.labelSecondary
                                    }
                                    MouseArea {
                                        id: plusBtn
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: studio.nudgeLineMs(tapRow.index, 100)
                                    }
                                }
                            }
                        }
                    }
                }

                // Mode B: Raw LRC / plain text editor
                Flickable {
                    id: editorFlick
                    opacity: studio.editTextMode ? 1.0 : 0.0
                    visible: opacity > 0.01
                    enabled: studio.editTextMode
                    anchors.fill: parent
                    anchors.margins: Theme.spacing.s12
                    contentWidth: width
                    contentHeight: Math.max(height, rawEditor.contentHeight + Theme.spacing.s24)
                    clip: true

                    Behavior on opacity {
                        NumberAnimation {
                            duration: Motion.reduceMotion ? 0 : Motion.durationShort
                            easing.type: Easing.BezierSpline
                            easing.bezierCurve: Motion.easeStandard
                        }
                    }

                    TextEdit {
                        id: rawEditor
                        width: editorFlick.width
                        height: Math.max(editorFlick.height, contentHeight)
                        wrapMode: TextEdit.Wrap
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.typography.body.size
                        color: Theme.darkPalette.labelPrimary
                        selectionColor: studio.stageAccent
                        selectedTextColor: Theme.darkPalette.onAccentFill
                        selectByMouse: true

                        Label {
                            visible: rawEditor.text === ""
                            text: qsTr("Paste plain lyrics or [mm:ss.xx] LRC lines here…")
                            textStyle: Theme.typography.body
                            color: Theme.darkPalette.labelTertiary
                        }
                    }
                }
            }

            // Mini transport & Tap Stamp bar
            Item {
                width: parent.width
                height: 40

                Row {
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.spacing.s8

                    Repeater {
                        model: [
                            { id: "back", label: qsTr("-3 s") },
                            { id: "play", label: PlaybackController.playing ? qsTr("Pause") : qsTr("Play") },
                            { id: "fwd", label: qsTr("+3 s") }
                        ]

                        delegate: Rectangle {
                            id: trChip
                            required property var modelData
                            width: trLbl.implicitWidth + Theme.spacing.s24
                            height: 30
                            radius: Theme.radius.r8
                            color: trArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken

                            Label {
                                id: trLbl
                                anchors.centerIn: parent
                                text: trChip.modelData.label
                                textStyle: Theme.typography.captionStrong
                                color: Theme.darkPalette.labelPrimary
                            }
                            MouseArea {
                                id: trArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    if (trChip.modelData.id === "back")
                                        PlaybackController.seek(Math.max(0, PlaybackController.position - 3.0));
                                    else if (trChip.modelData.id === "fwd")
                                        PlaybackController.seek(PlaybackController.position + 3.0);
                                    else
                                        PlaybackController.togglePlay();
                                }
                            }
                        }
                    }

                    Label {
                        anchors.verticalCenter: parent.verticalCenter
                        leftPadding: Theme.spacing.s4
                        text: LyricsModel.formatTimestamp(PlaybackController.position)
                        textStyle: Theme.typography.callout
                        color: Theme.darkPalette.labelSecondary
                    }
                }

                Rectangle {
                    visible: !studio.editTextMode
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    width: stampLbl.implicitWidth + Theme.spacing.s24
                    height: 32
                    radius: Theme.radius.r8
                    color: studio.draftLines.length > 0 ? studio.stageAccent : Theme.darkPalette.surfaceSunken
                    opacity: studio.draftLines.length > 0 ? (stampArea.containsMouse ? 0.92 : 1.0) : 0.45

                    Label {
                        id: stampLbl
                        anchors.centerIn: parent
                        text: qsTr("Stamp Line (Space)")
                        textStyle: Theme.typography.captionStrong
                        color: Theme.darkPalette.onAccentFill
                    }
                    MouseArea {
                        id: stampArea
                        anchors.fill: parent
                        enabled: studio.draftLines.length > 0
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: studio.stampActiveLine()
                    }
                }
            }

            // Footer save/copy bar
            Item {
                width: parent.width
                height: 40

                Label {
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.max(100, parent.width - footerBtns.implicitWidth - Theme.spacing.s12)
                    text: studio.statusMessage !== "" ? studio.statusMessage
                        : qsTr("Saves to Opus cache only — your music folder is never modified.")
                    textStyle: Theme.typography.caption
                    color: studio.statusMessage !== "" ? studio.stageAccent : Theme.darkPalette.labelSecondary
                    elide: Text.ElideRight
                }

                Row {
                    id: footerBtns
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.spacing.s8

                    Rectangle {
                        width: copyLbl.implicitWidth + Theme.spacing.s24
                        height: 32
                        radius: Theme.radius.r8
                        color: copyArea.containsMouse ? Theme.darkPalette.fillHover : Theme.darkPalette.surfaceSunken

                        Label {
                            id: copyLbl
                            anchors.centerIn: parent
                            text: qsTr("Copy LRC")
                            textStyle: Theme.typography.captionStrong
                            color: Theme.darkPalette.labelPrimary
                        }
                        MouseArea {
                            id: copyArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                LyricsModel.copyTextToClipboard(studio.currentLrcOutput());
                                studio.statusMessage = qsTr("Copied LRC text to clipboard.");
                            }
                        }
                    }

                    Rectangle {
                        width: saveLbl.implicitWidth + Theme.spacing.s24
                        height: 32
                        radius: Theme.radius.r8
                        color: saveArea.containsMouse ? Qt.lighter(studio.stageAccent, 1.08) : studio.stageAccent

                        Label {
                            id: saveLbl
                            anchors.centerIn: parent
                            text: qsTr("Save & Apply")
                            textStyle: Theme.typography.captionStrong
                            color: Theme.darkPalette.onAccentFill
                        }
                        MouseArea {
                            id: saveArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                const lrc = studio.currentLrcOutput();
                                if (LyricsModel.saveAndBindLyricsText(lrc)) {
                                    studio.statusMessage = qsTr("Saved and applied to current song.");
                                    studio.closed();
                                } else {
                                    studio.statusMessage = qsTr("Enter at least one lyric line before saving.");
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
