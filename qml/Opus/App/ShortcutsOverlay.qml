// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import Opus.Design

/// Centered frosted-glass Keyboard Shortcuts Cheat Sheet & Live Key Rebinding Editor (Ctrl+/).
Item {
    id: overlay

    required property Item backdrop
    property bool open: false
    property string capturingAction: ""

    signal closed()

    visible: overlay.opacity > 0.005 || appear.value > 0.005
    opacity: overlay.open ? 1.0 : 0.0
    focus: open

    Behavior on opacity {
        NumberAnimation {
            duration: Motion.reduceMotion ? 0 : (overlay.open ? Motion.durationShort : Motion.durationMicro)
            easing.type: Easing.BezierSpline
            easing.bezierCurve: overlay.open ? Motion.easeStandard : Motion.easeExit
        }
    }

    Spring {
        id: appear
        spec: Motion.snappy
        target: overlay.open ? 1.0 : 0.0
    }

    onOpenChanged: {
        if (!open) {
            overlay.capturingAction = "";
        } else {
            overlay.forceActiveFocus();
        }
    }

    Keys.onPressed: event => {
        if (event.key === Qt.Key_Escape) {
            if (overlay.capturingAction !== "") {
                overlay.capturingAction = "";
            } else {
                overlay.closed();
            }
            event.accepted = true;
            return;
        }
        if (overlay.capturingAction !== "") {
            const seq = AppSettings.keyEventToSequence(event.key, event.modifiers);
            if (seq !== "") {
                AppSettings.setShortcut(overlay.capturingAction, seq);
                overlay.capturingAction = "";
            }
            event.accepted = true;
        }
    }

    readonly property var groups: [
        {
            title: qsTr("Playback"),
            items: [
                { action: "playPause", desc: qsTr("Play / Pause") },
                { action: "previousTrack", desc: qsTr("Previous Track") },
                { action: "nextTrack", desc: qsTr("Next Track") },
                { action: "seekBackward", desc: qsTr("Seek Backward 5 s") },
                { action: "seekForward", desc: qsTr("Seek Forward 5 s") },
                { action: "volumeUp", desc: qsTr("Volume Up") },
                { action: "volumeDown", desc: qsTr("Volume Down") },
                { action: "toggleMute", desc: qsTr("Toggle Mute") }
            ]
        },
        {
            title: qsTr("Speed & Pitch"),
            items: [
                { action: "speedDown", desc: qsTr("Decrease Speed (−0.05×)") },
                { action: "speedUp", desc: qsTr("Increase Speed (+0.05×)") },
                { action: "speedReset", desc: qsTr("Reset Speed to 1.00×") }
            ]
        },
        {
            title: qsTr("Views & Panels"),
            items: [
                { action: "commandPalette", desc: qsTr("Command Palette & Quick Search") },
                { action: "nowPlaying", desc: qsTr("Toggle Now Playing & Lyrics") },
                { action: "toggleFullScreen", desc: qsTr("Immersive Full Screen") },
                { action: "queue", desc: qsTr("Toggle Up Next Queue") },
                { action: "locateTrack", desc: qsTr("Locate Currently Playing Song") },
                { action: "focusSearch", desc: qsTr("Focus Library Search") },
                { action: "openSettings", desc: qsTr("Open Settings") },
                { action: "shortcuts", desc: qsTr("Show Keyboard Shortcuts") }
            ]
        },
        {
            title: qsTr("Windows & Global Hotkeys"),
            items: [
                { action: "desktopLyrics", desc: qsTr("Desktop Floating Lyrics (or Unlock)") },
                { action: "miniPlayer", desc: qsTr("Floating Mini Player") },
                { fixedKey: "Ctrl+Alt+Space", desc: qsTr("Global Play / Pause") },
                { fixedKey: "Ctrl+Alt+← / →", desc: qsTr("Global Previous / Next") },
                { fixedKey: "Ctrl+Alt+↑ / ↓", desc: qsTr("Global Volume Up / Down") },
                { fixedKey: "Ctrl+Alt+L", desc: qsTr("Global Toggle Desktop Lyrics") }
            ]
        }
    ]

    Rectangle {
        anchors.fill: parent
        color: Qt.rgba(0, 0, 0, Theme.dark ? 0.50 : 0.24)

        MouseArea {
            anchors.fill: parent
            onClicked: {
                overlay.capturingAction = "";
                overlay.closed();
            }
        }
    }

    Item {
        id: card
        anchors.centerIn: parent
        width: Math.min(780, parent.width - 2 * Theme.spacing.s32)
        height: Math.min(640, cardCol.implicitHeight + 2 * Theme.spacing.s24)
        transformOrigin: Item.Center
        scale: Motion.reduceMotion ? 1.0 : (0.95 + appear.value * 0.05)
        transform: Translate { y: Motion.reduceMotion ? 0 : (1.0 - appear.value) * 14 }

        Material {
            anchors.fill: parent
            backdrop: overlay.backdrop
            spec: Theme.material.thick
            radius: Theme.radius.r20
        }

        Column {
            id: cardCol
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: Theme.spacing.s24
            spacing: Theme.spacing.s16

            Item {
                width: parent.width
                height: 32

                Column {
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.spacing.s2

                    Label {
                        text: qsTr("Keyboard Shortcuts")
                        textStyle: Theme.typography.title2
                    }
                }

                Row {
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.spacing.s8

                    Button {
                        anchors.verticalCenter: parent.verticalCenter
                        variant: "plain"
                        text: qsTr("Reset Defaults")
                        onClicked: {
                            overlay.capturingAction = "";
                            AppSettings.resetShortcuts();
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
                        onClicked: {
                            overlay.capturingAction = "";
                            overlay.closed();
                        }
                    }
                }
            }

            Label {
                width: parent.width
                text: overlay.capturingAction !== ""
                    ? qsTr("Press a new key combination now (Esc to cancel). Conflicting bindings swap automatically.")
                    : qsTr("Click any shortcut badge to customize its key binding.")
                textStyle: Theme.typography.caption
                color: overlay.capturingAction !== "" ? Theme.color.accent : Theme.color.labelSecondary
            }

            Grid {
                width: parent.width
                columns: card.width >= 620 ? 2 : 1
                columnSpacing: Theme.spacing.s24
                rowSpacing: Theme.spacing.s16

                Repeater {
                    model: overlay.groups

                    delegate: Column {
                        id: groupCol
                        required property var modelData
                        width: card.width >= 620
                            ? (cardCol.width - Theme.spacing.s24) / 2
                            : cardCol.width
                        spacing: Theme.spacing.s4

                        Label {
                            width: parent.width
                            text: String(groupCol.modelData.title ?? "")
                            textStyle: Theme.typography.captionStrong
                            color: Theme.color.accent
                        }

                        Repeater {
                            model: groupCol.modelData.items ?? []

                            delegate: Item {
                                id: itemRow
                                required property var modelData
                                readonly property string actionId: String(itemRow.modelData.action ?? "")
                                readonly property bool editable: actionId !== ""
                                readonly property bool capturing: editable && overlay.capturingAction === actionId
                                readonly property string boundKey: editable
                                    ? String(AppSettings.shortcuts[actionId] ?? "")
                                    : String(itemRow.modelData.fixedKey ?? "")

                                width: groupCol.width
                                height: Math.max(26, descLbl.implicitHeight + Theme.spacing.s4)

                                Label {
                                    id: descLbl
                                    anchors.left: parent.left
                                    anchors.right: keyChip.left
                                    anchors.rightMargin: Theme.spacing.s8
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: String(itemRow.modelData.desc ?? "")
                                    textStyle: Theme.typography.callout
                                    color: Theme.color.labelPrimary
                                    elide: Text.ElideRight
                                }

                                Rectangle {
                                    id: keyChip
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: keyLbl.implicitWidth + Theme.spacing.s12
                                    height: 22
                                    radius: Theme.radius.r8
                                    color: itemRow.capturing
                                        ? Theme.color.accent
                                        : (chipMouse.containsMouse && itemRow.editable
                                            ? Theme.color.fillSelected
                                            : Theme.color.surfaceSunken)
                                    border.width: 1
                                    border.color: itemRow.capturing
                                        ? Theme.color.accent
                                        : (chipMouse.containsMouse && itemRow.editable
                                            ? Theme.color.accent
                                            : Theme.color.separator)

                                    Label {
                                        id: keyLbl
                                        anchors.centerIn: parent
                                        text: itemRow.capturing ? qsTr("Press keys…") : itemRow.boundKey
                                        textStyle: Theme.typography.micro
                                        color: itemRow.capturing
                                            ? "#ffffff"
                                            : (itemRow.editable ? Theme.color.labelPrimary : Theme.color.labelSecondary)
                                    }

                                    MouseArea {
                                        id: chipMouse
                                        anchors.fill: parent
                                        enabled: itemRow.editable
                                        hoverEnabled: itemRow.editable
                                        cursorShape: itemRow.editable ? Qt.PointingHandCursor : Qt.ArrowCursor
                                        onClicked: {
                                            overlay.capturingAction = itemRow.capturing ? "" : itemRow.actionId;
                                            overlay.forceActiveFocus();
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
