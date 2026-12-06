// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import Opus.Design

/// "Up Next": the songs that follow, in play order (shuffle and repeat included). A glass panel
/// at the right edge of the content area; click a song to jump to it. Ctrl+Q or Esc closes it.
Item {
    id: panel

    required property Item backdrop
    property bool open: false
    property bool savingPlaylist: false
    property bool savedFlash: false
    property bool queueBpmDesc: false
    property string queueActionFlash: ""
    readonly property bool onlineQueueMode: PluginManager.onlineQueueCount > 0

    Timer {
        id: savedReset
        interval: 2200
        onTriggered: panel.savedFlash = false
    }
    Timer {
        id: queueActionReset
        interval: 1800
        onTriggered: panel.queueActionFlash = ""
    }

    visible: sheet.opacity > 0.005 || slide.value < 0.995
    focus: open
    Keys.onEscapePressed: panel.open = false

    // 0 = shown, 1 = hidden: springs smoothly from the right with crisp decoupled opacity (DESIGN_SYSTEM §7.4).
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

        Column {
            id: header
            x: Theme.spacing.s20
            y: Theme.spacing.s16
            width: parent.width - 2 * Theme.spacing.s20
            spacing: Theme.spacing.s4

            Item {
                width: parent.width
                height: Math.max(titleLbl.implicitHeight, saveQueueBtn.implicitHeight, 28)

                Label {
                    id: titleLbl
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Up Next")
                    textStyle: Theme.typography.title2
                }

                Row {
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.spacing.s4

                    // Infinite Auto-Continue Radio toggle pill (local library queue only)
                    Rectangle {
                        id: radioPill
                        visible: !panel.onlineQueueMode
                        anchors.verticalCenter: parent.verticalCenter
                        width: radioLbl.implicitWidth + 2 * Theme.spacing.s8
                        height: 24
                        radius: height / 2
                        color: PlaybackController.autoContinue ? Theme.color.fillSelected
                            : radioArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceSunken
                        border.width: 1
                        border.color: PlaybackController.autoContinue ? Theme.color.accent : Theme.color.separator

                        Label {
                            id: radioLbl
                            anchors.centerIn: parent
                            text: qsTr("∞ Radio")
                            textStyle: PlaybackController.autoContinue ? Theme.typography.captionStrong : Theme.typography.micro
                            color: PlaybackController.autoContinue ? Theme.color.accent : Theme.color.labelSecondary
                        }
                        MouseArea {
                            id: radioArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: PlaybackController.autoContinue = !PlaybackController.autoContinue
                        }
                    }

                    Button {
                        id: saveQueueBtn
                        anchors.verticalCenter: parent.verticalCenter
                        visible: PlaybackController.hasTrack && !panel.savingPlaylist && !panel.onlineQueueMode
                        variant: "plain"
                        text: panel.savedFlash ? qsTr("Saved") : qsTr("Save as Playlist")
                        onClicked: {
                            queueNameInput.text = qsTr("Queue Mix");
                            panel.savingPlaylist = true;
                            queueNameInput.forceActiveFocus();
                            queueNameInput.selectAll();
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

            // Inline playlist name bar when saving the current queue / Auto-Mix DJ set
            Row {
                visible: panel.savingPlaylist
                width: parent.width
                spacing: Theme.spacing.s8

                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: parent.width - confirmSaveBtn.implicitWidth - cancelSaveBtn.implicitWidth - Theme.spacing.s8 * 2
                    height: Math.max(28, confirmSaveBtn.implicitHeight)
                    radius: Theme.radius.r8
                    color: Theme.color.surfaceSunken
                    border.width: 1.5
                    border.color: Theme.color.accent

                    TextInput {
                        id: queueNameInput
                        anchors.fill: parent
                        anchors.leftMargin: Theme.spacing.s8
                        anchors.rightMargin: Theme.spacing.s8
                        verticalAlignment: TextInput.AlignVCenter
                        color: Theme.color.labelPrimary
                        selectionColor: Theme.color.fillSelected
                        selectedTextColor: Theme.color.labelPrimary
                        font.family: Fonts.uiFamily
                        font.pixelSize: Theme.typography.caption.size
                        selectByMouse: true
                        clip: true

                        function commitSave() {
                            const name = text.trim();
                            panel.savingPlaylist = false;
                            if (name === "")
                                return;
                            const tracks = PlaybackController.queueTrackPaths();
                            if (tracks.length > 0 && UserLibrary.createPlaylist(name, tracks) !== "") {
                                panel.savedFlash = true;
                                savedReset.restart();
                            }
                        }

                        Keys.onReturnPressed: commitSave()
                        Keys.onEnterPressed: commitSave()
                        Keys.onEscapePressed: panel.savingPlaylist = false
                    }
                }

                Button {
                    id: confirmSaveBtn
                    anchors.verticalCenter: parent.verticalCenter
                    variant: "primary"
                    text: qsTr("Save")
                    onClicked: queueNameInput.commitSave()
                }

                Button {
                    id: cancelSaveBtn
                    anchors.verticalCenter: parent.verticalCenter
                    variant: "plain"
                    text: qsTr("Cancel")
                    onClicked: panel.savingPlaylist = false
                }
            }

            Label {
                width: parent.width
                text: {
                    const modes = [];
                    if (PlaybackController.shuffle)
                        modes.push(qsTr("Shuffle"));
                    if (PlaybackController.repeatMode === 1)
                        modes.push(qsTr("Repeat all"));
                    else if (PlaybackController.repeatMode === 2)
                        modes.push(qsTr("Repeat one"));
                    const base = modes.length > 0 ? modes.join(" · ") : qsTr("In list order");
                    const count = list.count;
                    if (count <= 0)
                        return base;
                    const secs = Math.round(panel.onlineQueueMode
                        ? PluginManager.onlineUpNextDurationSeconds
                        : PlaybackController.upNextDurationSeconds);
                    let durText = "";
                    if (secs >= 3600) {
                        const h = Math.floor(secs / 3600);
                        const m = Math.floor((secs % 3600) / 60);
                        durText = qsTr("%1h %2m").arg(h).arg(m);
                    } else if (secs >= 60) {
                        const m = Math.floor(secs / 60);
                        const s = secs % 60;
                        durText = qsTr("%1m %2s").arg(m).arg(s);
                    } else if (secs > 0) {
                        durText = qsTr("%1s").arg(secs);
                    }
                    const countText = qsTr("%n song(s)", "", count);
                    return durText.length > 0
                        ? base + " · " + countText + " · " + durText
                        : base + " · " + countText;
                }
                textStyle: Theme.typography.caption
                color: Theme.color.labelSecondary
            }

            // Live Up-Next queue smart tools (never interrupts the currently playing song)
            Flow {
                visible: list.count > 1 && !panel.savingPlaylist
                width: parent.width
                topPadding: Theme.spacing.s4
                spacing: Theme.spacing.s8

                Button {
                    variant: "secondary"
                    text: qsTr("Shuffle Next")
                    Accessible.name: qsTr("Shuffle upcoming queue tracks")
                    onClicked: {
                        if (panel.onlineQueueMode)
                            PluginManager.shuffleOnlineUpNext();
                        else
                            PlaybackController.shuffleUpNext();
                        panel.queueActionFlash = qsTr("Shuffled");
                        queueActionReset.restart();
                    }
                }

                Button {
                    visible: !panel.onlineQueueMode
                    variant: "secondary"
                    text: panel.queueBpmDesc ? qsTr("BPM ↓") : qsTr("BPM ↑")
                    Accessible.name: qsTr("Sort upcoming queue tracks by BPM")
                    onClicked: {
                        PlaybackController.sortUpNextByBpm(panel.queueBpmDesc);
                        panel.queueActionFlash = panel.queueBpmDesc ? qsTr("Sorted BPM ↓") : qsTr("Sorted BPM ↑");
                        panel.queueBpmDesc = !panel.queueBpmDesc;
                        queueActionReset.restart();
                    }
                }

                Button {
                    variant: "secondary"
                    text: qsTr("Reverse")
                    Accessible.name: qsTr("Reverse upcoming queue order")
                    onClicked: {
                        if (panel.onlineQueueMode)
                            PluginManager.reverseOnlineUpNext();
                        else
                            PlaybackController.reverseUpNext();
                        panel.queueActionFlash = qsTr("Reversed");
                        queueActionReset.restart();
                    }
                }

                Button {
                    visible: !panel.onlineQueueMode
                    variant: "secondary"
                    text: qsTr("Spread")
                    Accessible.name: qsTr("Spread consecutive same-artist tracks apart in Up Next")
                    onClicked: {
                        PlaybackController.spreadUpNextArtists();
                        panel.queueActionFlash = qsTr("Spread");
                        queueActionReset.restart();
                    }
                }

                Button {
                    visible: !panel.onlineQueueMode
                    variant: "secondary"
                    text: qsTr("Dedup")
                    Accessible.name: qsTr("Remove duplicate tracks from upcoming queue")
                    onClicked: {
                        PlaybackController.deduplicateUpNext();
                        panel.queueActionFlash = qsTr("Cleaned");
                        queueActionReset.restart();
                    }
                }

                Button {
                    visible: !panel.onlineQueueMode
                    variant: "secondary"
                    text: qsTr("Copy List")
                    Accessible.name: qsTr("Copy queue tracklist as Markdown")
                    onClicked: {
                        UserLibrary.copyTracklistMarkdown(qsTr("Up Next Queue"), PlaybackController.queueTrackMetadata());
                        panel.queueActionFlash = qsTr("Copied");
                        queueActionReset.restart();
                    }
                }

                Button {
                    variant: "plain"
                    text: qsTr("Clear")
                    Accessible.name: qsTr("Clear upcoming queue")
                    onClicked: {
                        if (panel.onlineQueueMode)
                            PluginManager.clearOnlineQueue();
                        else
                            PlaybackController.clearUpNext();
                        panel.queueActionFlash = qsTr("Cleared");
                        queueActionReset.restart();
                    }
                }
            }

            Label {
                visible: panel.queueActionFlash !== ""
                width: parent.width
                text: panel.queueActionFlash
                textStyle: Theme.typography.caption
                color: Theme.color.accent
            }
        }

        OpusListView {
            id: list
            property int dragSourceIndex: -1
            property int dragSourceEntry: -1
            property int dragTargetIndex: -1
            property string dragTitle: ""
            property string dragArtist: ""
            property real dragPointerY: 0
            readonly property bool reordering: dragSourceIndex >= 0

            anchors.top: header.bottom
            anchors.topMargin: Theme.spacing.s8
            anchors.left: parent.left
            anchors.leftMargin: Theme.spacing.s4
            anchors.right: parent.right
            anchors.rightMargin: Theme.spacing.s4
            anchors.bottom: parent.bottom
            anchors.bottomMargin: Theme.spacing.s8
            model: panel.onlineQueueMode ? PluginManager.onlineUpNext : PlaybackController.upNext

            function updateDragTarget(pointerYInList: real): void {
                dragPointerY = Math.max(0, Math.min(height, pointerYInList));
                const rowH = AppSettings.compactList ? 40 : 52;
                const rawIdx = Math.floor((contentY + dragPointerY) / rowH);
                dragTargetIndex = Math.max(0, Math.min(count - 1, rawIdx));
            }

            function finishDrag(commit: bool): void {
                const from = dragSourceIndex;
                const entry = dragSourceEntry;
                const to = dragTargetIndex;
                dragSourceIndex = -1;
                dragSourceEntry = -1;
                dragTargetIndex = -1;
                dragTitle = "";
                dragArtist = "";
                if (commit && from >= 0 && to >= 0 && from !== to && entry >= 0) {
                    if (panel.onlineQueueMode)
                        PluginManager.moveOnlineQueueEntry(entry, to - from);
                    else
                        PlaybackController.moveQueueEntry(entry, to - from);
                }
            }

            // Smooth edge auto-scroll while dragging near top or bottom of queue list
            Timer {
                interval: 16
                repeat: true
                running: list.reordering && (list.dragPointerY < 32 || list.dragPointerY > list.height - 32)
                onTriggered: {
                    const maxY = Math.max(0, list.contentHeight - list.height);
                    if (list.dragPointerY < 32) {
                        list.contentY = Math.max(0, list.contentY - 6);
                    } else if (list.dragPointerY > list.height - 32) {
                        list.contentY = Math.min(maxY, list.contentY + 6);
                    }
                    list.updateDragTarget(list.dragPointerY);
                }
            }

            // Glowing accent insertion line while reordering
            Rectangle {
                visible: list.reordering && list.dragTargetIndex >= 0
                z: 8
                x: Theme.spacing.s8
                width: list.width - 2 * Theme.spacing.s8
                height: 2
                radius: 1
                color: Theme.color.accent
                y: {
                    const rowH = AppSettings.compactList ? 40 : 52;
                    const slot = list.dragTargetIndex > list.dragSourceIndex ? (list.dragTargetIndex + 1) : list.dragTargetIndex;
                    return Math.max(0, Math.min(list.height - 2, slot * rowH - list.contentY - 1));
                }
            }

            // Floating drag preview pill following cursor vertically
            Rectangle {
                visible: list.reordering
                z: 9
                x: Theme.spacing.s8
                y: Math.max(4, Math.min(list.height - height - 4, list.dragPointerY - height * 0.5))
                width: list.width - 2 * Theme.spacing.s8
                height: 40
                radius: Theme.radius.r10
                color: Theme.color.surfaceRaised
                border.width: 1
                border.color: Theme.color.accent
                opacity: 0.94

                Row {
                    anchors.fill: parent
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.rightMargin: Theme.spacing.s12
                    spacing: Theme.spacing.s8

                    Icon {
                        anchors.verticalCenter: parent.verticalCenter
                        name: "grip"
                        size: 14
                        color: Theme.color.accent
                    }
                    Column {
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width - 24

                        Label {
                            width: parent.width
                            text: list.dragTitle
                            textStyle: Theme.typography.captionStrong
                            elide: Text.ElideRight
                        }
                        Label {
                            visible: text !== ""
                            width: parent.width
                            text: list.dragArtist
                            textStyle: Theme.typography.micro
                            color: Theme.color.labelSecondary
                            elide: Text.ElideRight
                        }
                    }
                }
            }

            delegate: TrackRow {
                id: queueRow
                required property var modelData
                required property int index

                width: ListView.view.width
                compact: AppSettings.compactList
                title: modelData.title
                titleFont: modelData.titleFont
                artist: modelData.artist
                artistFont: modelData.artistFont
                artwork: modelData.artwork
                opacity: (list.reordering && list.dragSourceIndex === queueRow.index) ? 0.35 : 1.0
                duration: queueRow.hovered ? 0 : (modelData.duration || 0)
                onClicked: {
                    if (panel.onlineQueueMode)
                        PluginManager.playOnlineQueueIndex(modelData.entry);
                    else
                        PlaybackController.playQueueEntry(modelData.entry);
                }

                Row {
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.spacing.s8
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.spacing.s2
                    visible: queueRow.hovered || (list.reordering && list.dragSourceIndex === queueRow.index)

                    // Drag-to-reorder handle (supports arbitrary multi-row drag with edge auto-scroll)
                    Item {
                        width: 24
                        height: 24
                        visible: list.count > 1

                        Icon {
                            anchors.centerIn: parent
                            name: "grip"
                            size: 13
                            color: queueGripArea.containsMouse || queueGripArea.pressed
                                ? Theme.color.accent : Theme.color.labelSecondary
                        }

                        MouseArea {
                            id: queueGripArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                            preventStealing: true
                            onPressed: mouse => {
                                list.dragSourceIndex = queueRow.index;
                                list.dragSourceEntry = queueRow.modelData.entry;
                                list.dragTargetIndex = queueRow.index;
                                list.dragTitle = String(queueRow.modelData.title ?? "");
                                list.dragArtist = String(queueRow.modelData.artist ?? "");
                                const pt = queueGripArea.mapToItem(list, mouse.x, mouse.y);
                                list.updateDragTarget(pt.y);
                            }
                            onPositionChanged: mouse => {
                                if (!pressed || !list.reordering)
                                    return;
                                const pt = queueGripArea.mapToItem(list, mouse.x, mouse.y);
                                list.updateDragTarget(pt.y);
                            }
                            onReleased: list.finishDrag(true)
                            onCanceled: list.finishDrag(false)
                        }
                    }

                    IconButton {
                        width: 24
                        height: 24
                        iconSize: 13
                        iconName: "chevronUp"
                        iconColor: Theme.color.labelSecondary
                        visible: queueRow.index > 0
                        accessibleName: qsTr("Move up")
                        onClicked: {
                            if (panel.onlineQueueMode)
                                PluginManager.moveOnlineQueueEntry(queueRow.modelData.entry, -1);
                            else
                                PlaybackController.moveQueueEntry(queueRow.modelData.entry, -1);
                        }
                    }
                    IconButton {
                        width: 24
                        height: 24
                        iconSize: 13
                        iconName: "chevronDown"
                        iconColor: Theme.color.labelSecondary
                        visible: queueRow.index + 1 < list.count
                        accessibleName: qsTr("Move down")
                        onClicked: {
                            if (panel.onlineQueueMode)
                                PluginManager.moveOnlineQueueEntry(queueRow.modelData.entry, 1);
                            else
                                PlaybackController.moveQueueEntry(queueRow.modelData.entry, 1);
                        }
                    }
                    IconButton {
                        width: 24
                        height: 24
                        iconSize: 13
                        iconName: "close"
                        iconColor: Theme.color.labelTertiary
                        accessibleName: qsTr("Remove from Up Next")
                        onClicked: {
                            if (panel.onlineQueueMode)
                                PluginManager.removeOnlineQueueIndex(queueRow.modelData.entry);
                            else
                                PlaybackController.removeQueueEntry(queueRow.modelData.entry);
                        }
                    }
                }
            }
        }

        Label {
            anchors.centerIn: list
            visible: list.count === 0
            text: PlaybackController.hasTrack ? qsTr("Nothing after this song") : qsTr("Play a song to see what comes next")
            textStyle: Theme.typography.callout
            color: Theme.color.labelSecondary
        }
    }
}
