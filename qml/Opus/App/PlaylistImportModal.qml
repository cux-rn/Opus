// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import Opus.Design

/// Lazy-loaded modal for importing playlists from local files (.m3u8 / .xspf / .pls / .kgl / .txt),
/// pasted plain-text tracklists, or enabled community playlist plugins (URL / ID), automatically
/// fuzzy-matching entries against the local library and letting users manually link unmatched tracks.
Item {
    id: modal

    property bool open: false
    property var lastResult: null
    property string activePlaylistId: ""
    property string activePlaylistName: ""
    property int matchedCount: 0
    property int totalCount: 0
    property string viaPluginName: ""
    property var unmatchedItems: []
    property int linkingIndex: -1
    property var linkCandidates: []

    signal closed()
    signal chooseFileRequested()

    anchors.fill: parent
    opacity: modal.open ? 1.0 : 0.0
    visible: opacity > 0.005 || appear.value > 0.005
    enabled: modal.open
    z: 65

    Spring {
        id: appear
        spec: Motion.snappy
        target: modal.open ? 1 : 0
    }

    Behavior on opacity {
        NumberAnimation {
            duration: Motion.reduceMotion ? 0 : (modal.open ? Motion.durationShort : Motion.durationMicro)
            easing.type: Easing.BezierSpline
            easing.bezierCurve: modal.open ? Motion.easeStandard : Motion.easeExit
        }
    }

    function resetAndOpen(): void {
        lastResult = null;
        activePlaylistId = "";
        activePlaylistName = "";
        matchedCount = 0;
        totalCount = 0;
        viaPluginName = "";
        unmatchedItems = [];
        linkingIndex = -1;
        linkCandidates = [];
        nameInput.text = "";
        bodyInput.text = "";
        open = true;
        bodyInput.forceActiveFocus();
    }

    function applyResult(res: var): void {
        lastResult = res;
        linkingIndex = -1;
        linkCandidates = [];
        if (res) {
            activePlaylistId = String(res.playlistId ?? "");
            activePlaylistName = String(res.name ?? qsTr("Imported Playlist"));
            matchedCount = Number(res.matchedCount ?? 0);
            totalCount = Number(res.totalCount ?? matchedCount);
            viaPluginName = String(res.pluginName ?? "");
            unmatchedItems = res.unmatched ? res.unmatched.slice() : [];
        } else {
            activePlaylistId = "";
            activePlaylistName = "";
            matchedCount = 0;
            totalCount = 0;
            viaPluginName = "";
            unmatchedItems = [];
        }
    }

    function beginManualLink(idx: int): void {
        if (idx < 0 || idx >= unmatchedItems.length)
            return;
        if (linkingIndex === idx) {
            linkingIndex = -1;
            linkCandidates = [];
            return;
        }
        linkingIndex = idx;
        const raw = String(unmatchedItems[idx] ?? "");
        const dash = raw.indexOf(" — ");
        const cleanQuery = dash > 0 ? raw.substring(0, dash).trim() : raw.trim();
        linkSearchInput.text = cleanQuery;
        linkCandidates = LibraryModel.quickSearch(cleanQuery, 6);
        linkSearchInput.forceActiveFocus();
    }

    function commitManualLink(trackPath: string): void {
        if (linkingIndex < 0 || linkingIndex >= unmatchedItems.length || trackPath === "")
            return;
        if (activePlaylistId === "") {
            const title = activePlaylistName !== "" ? activePlaylistName : qsTr("Imported Playlist");
            activePlaylistId = UserLibrary.createPlaylist(title, [trackPath]);
        } else {
            UserLibrary.addTrackToPlaylist(activePlaylistId, trackPath);
        }
        const next = unmatchedItems.slice();
        next.splice(linkingIndex, 1);
        unmatchedItems = next;
        matchedCount = matchedCount + 1;
        if (lastResult && !lastResult.ok && activePlaylistId !== "") {
            lastResult = Object.assign({}, lastResult, { ok: true, error: "", playlistId: activePlaylistId });
        }
        linkingIndex = -1;
        linkCandidates = [];
    }

    // Dimmed backdrop (click outside to dismiss)
    Rectangle {
        anchors.fill: parent
        color: Theme.darkPalette.bgWindow
        opacity: 0.45

        MouseArea {
            anchors.fill: parent
            onClicked: {
                modal.open = false;
                modal.closed();
            }
        }
    }

    // Modal card
    Rectangle {
        id: card
        anchors.centerIn: parent
        width: Math.min(580, parent.width - 2 * Theme.spacing.s24)
        height: Math.min(cardCol.implicitHeight + 2 * Theme.spacing.s20, parent.height - 2 * Theme.spacing.s32)
        radius: Theme.radius.r16
        color: Theme.color.surfaceRaised
        border.width: 1
        border.color: Theme.color.separator
        scale: Motion.reduceMotion ? 1.0 : (0.95 + 0.05 * appear.value)
        transform: Translate { y: Motion.reduceMotion ? 0 : (1.0 - appear.value) * 12 }

        MouseArea {
            anchors.fill: parent
        }

        Column {
            id: cardCol
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: Theme.spacing.s20
            spacing: Theme.spacing.s12

            Item {
                width: parent.width
                height: 28

                Label {
                    anchors.left: parent.left
                    anchors.right: closeBtn.left
                    anchors.rightMargin: Theme.spacing.s8
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Import Playlist")
                    textStyle: Theme.typography.title2
                    elide: Text.ElideRight
                }

                IconButton {
                    id: closeBtn
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    width: 28
                    height: 28
                    iconSize: 14
                    iconName: "close"
                    accessibleName: qsTr("Close")
                    onClicked: {
                        modal.open = false;
                        modal.closed();
                    }
                }
            }

            Label {
                width: parent.width
                wrapMode: Text.WordWrap
                elide: Text.ElideNone
                text: qsTr("Paste a playlist link (handled by enabled plugins), paste a plain-text tracklist (Title - Artist per line), or choose a local playlist file (.m3u8 / .xspf / .pls / .kgl / .txt). Opus matches songs strictly against your local library.")
                textStyle: Theme.typography.caption
                color: Theme.color.labelSecondary
            }

            Rectangle {
                width: parent.width
                height: 36
                radius: Theme.radius.r8
                color: Theme.color.surfaceContent
                border.width: 1
                border.color: nameInput.activeFocus ? Theme.color.accent : Theme.color.separator

                TextInput {
                    id: nameInput
                    anchors.fill: parent
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.rightMargin: Theme.spacing.s12
                    verticalAlignment: TextInput.AlignVCenter
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.typography.callout.size
                    color: Theme.color.labelPrimary
                    selectionColor: Theme.color.accent
                    selectedTextColor: Theme.color.onAccentFill
                    clip: true

                    Label {
                        anchors.fill: parent
                        verticalAlignment: Text.AlignVCenter
                        visible: nameInput.text.length === 0
                        text: qsTr("Playlist name (optional — auto-filled when available)")
                        textStyle: Theme.typography.callout
                        color: Theme.color.labelTertiary
                    }
                }
            }

            Rectangle {
                width: parent.width
                height: 112
                radius: Theme.radius.r8
                color: Theme.color.surfaceContent
                border.width: 1
                border.color: bodyInput.activeFocus ? Theme.color.accent : Theme.color.separator

                Flickable {
                    id: bodyFlick
                    anchors.fill: parent
                    anchors.margins: Theme.spacing.s8
                    contentWidth: width
                    contentHeight: Math.max(height, bodyInput.contentHeight)
                    clip: true

                    TextEdit {
                        id: bodyInput
                        width: bodyFlick.width
                        height: Math.max(bodyFlick.height, implicitHeight)
                        wrapMode: TextEdit.Wrap
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.typography.callout.size
                        color: Theme.color.labelPrimary
                        selectionColor: Theme.color.accent
                        selectedTextColor: Theme.color.onAccentFill

                        Label {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            visible: bodyInput.text.length === 0
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Paste a playlist URL / ID, or lines like:\nTitle - Artist\n1. Artist - Title")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelTertiary
                        }
                    }
                }
            }

            Row {
                width: parent.width
                spacing: Theme.spacing.s8

                Button {
                    variant: "primary"
                    text: qsTr("Import & Match")
                    enabled: bodyInput.text.trim().length > 0
                    onClicked: {
                        modal.applyResult(PluginManager.importPlaylistFromInput(bodyInput.text, nameInput.text));
                    }
                }

                Button {
                    variant: "secondary"
                    text: qsTr("Choose File…")
                    onClicked: modal.chooseFileRequested()
                }
            }

            // Match summary + interactive manual relink for unmatched tracks
            Rectangle {
                visible: modal.lastResult !== null
                width: parent.width
                height: resCol.implicitHeight + 2 * Theme.spacing.s12
                radius: Theme.radius.r8
                color: Theme.color.surfaceContent
                border.width: 1
                border.color: (modal.lastResult && modal.lastResult.ok) ? Theme.color.accent : Theme.color.danger

                Column {
                    id: resCol
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: Theme.spacing.s12
                    spacing: Theme.spacing.s8

                    Label {
                        width: parent.width
                        wrapMode: Text.WordWrap
                        elide: Text.ElideNone
                        textStyle: Theme.typography.callout
                        color: (modal.lastResult && modal.lastResult.ok) ? Theme.color.labelPrimary : Theme.color.danger
                        text: {
                            const r = modal.lastResult;
                            if (!r)
                                return "";
                            if (!r.ok && modal.matchedCount === 0)
                                return String(r.error || qsTr("Import failed."));
                            const via = modal.viaPluginName !== "" ? (" · " + modal.viaPluginName) : "";
                            return qsTr("Imported “%1”: matched %2 of %3 tracks%4.")
                                .arg(modal.activePlaylistName !== "" ? modal.activePlaylistName : qsTr("Playlist"))
                                .arg(modal.matchedCount)
                                .arg(modal.totalCount)
                                .arg(via);
                        }
                    }

                    Label {
                        visible: modal.unmatchedItems.length > 0
                        width: parent.width
                        text: qsTr("Not found in local library (%1) — click Match to link manually:").arg(modal.unmatchedItems.length)
                        textStyle: Theme.typography.caption
                        color: Theme.color.labelSecondary
                    }

                    Flickable {
                        visible: modal.unmatchedItems.length > 0
                        width: parent.width
                        height: Math.min(130, unmatchedCol.implicitHeight)
                        contentWidth: width
                        contentHeight: unmatchedCol.implicitHeight
                        clip: true

                        Column {
                            id: unmatchedCol
                            width: parent.width
                            spacing: Theme.spacing.s4

                            Repeater {
                                model: modal.unmatchedItems

                                delegate: Item {
                                    id: uRow
                                    required property int index
                                    required property var modelData
                                    width: unmatchedCol.width
                                    height: 26

                                    Label {
                                        anchors.left: parent.left
                                        anchors.right: matchBtn.left
                                        anchors.rightMargin: Theme.spacing.s8
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: String(uRow.modelData ?? "")
                                        textStyle: Theme.typography.caption
                                        color: modal.linkingIndex === uRow.index ? Theme.color.accent : Theme.color.labelTertiary
                                        elide: Text.ElideRight
                                    }

                                    Button {
                                        id: matchBtn
                                        anchors.right: parent.right
                                        anchors.verticalCenter: parent.verticalCenter
                                        variant: "plain"
                                        text: modal.linkingIndex === uRow.index ? qsTr("Cancel") : qsTr("Match")
                                        onClicked: modal.beginManualLink(uRow.index)
                                    }
                                }
                            }
                        }
                    }

                    // Inline local library fuzzy search for the currently selected unmatched entry
                    Column {
                        visible: modal.linkingIndex >= 0 && modal.linkingIndex < modal.unmatchedItems.length
                        width: parent.width
                        spacing: Theme.spacing.s8

                        Rectangle {
                            width: parent.width
                            height: 32
                            radius: Theme.radius.r8
                            color: Theme.color.surfaceRaised
                            border.width: 1
                            border.color: linkSearchInput.activeFocus ? Theme.color.accent : Theme.color.separator

                            TextInput {
                                id: linkSearchInput
                                anchors.fill: parent
                                anchors.leftMargin: Theme.spacing.s8
                                anchors.rightMargin: Theme.spacing.s8
                                verticalAlignment: TextInput.AlignVCenter
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.typography.caption.size
                                color: Theme.color.labelPrimary
                                selectionColor: Theme.color.accent
                                selectedTextColor: Theme.color.onAccentFill
                                clip: true
                                onTextChanged: {
                                    if (modal.linkingIndex >= 0) {
                                        modal.linkCandidates = LibraryModel.quickSearch(text, 6);
                                    }
                                }

                                Label {
                                    anchors.fill: parent
                                    verticalAlignment: Text.AlignVCenter
                                    visible: linkSearchInput.text.length === 0
                                    text: qsTr("Search local library by title, artist, Pinyin, or Romaji…")
                                    textStyle: Theme.typography.caption
                                    color: Theme.color.labelTertiary
                                }
                            }
                        }

                        Label {
                            visible: modal.linkCandidates.length === 0
                            width: parent.width
                            text: qsTr("No local songs match this query.")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelTertiary
                        }

                        Repeater {
                            model: modal.linkCandidates

                            delegate: Rectangle {
                                id: candRow
                                required property var modelData
                                width: resCol.width
                                height: 30
                                radius: Theme.radius.r8
                                color: candArea.containsMouse ? Theme.color.fillHover : "transparent"

                                Label {
                                    anchors.left: parent.left
                                    anchors.leftMargin: Theme.spacing.s8
                                    anchors.right: addLabel.left
                                    anchors.rightMargin: Theme.spacing.s8
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: String(candRow.modelData.title ?? "")
                                        + (candRow.modelData.artist ? (" — " + candRow.modelData.artist) : "")
                                    textStyle: Theme.typography.caption
                                    color: Theme.color.labelPrimary
                                    elide: Text.ElideRight
                                }

                                Label {
                                    id: addLabel
                                    anchors.right: parent.right
                                    anchors.rightMargin: Theme.spacing.s8
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: qsTr("+ Add")
                                    textStyle: Theme.typography.caption
                                    color: Theme.color.accent
                                }

                                MouseArea {
                                    id: candArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: modal.commitManualLink(String(candRow.modelData.path ?? ""))
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    Shortcut {
        sequence: "Escape"
        enabled: modal.open
        onActivated: {
            if (modal.linkingIndex >= 0) {
                modal.linkingIndex = -1;
                modal.linkCandidates = [];
            } else {
                modal.open = false;
                modal.closed();
            }
        }
    }
}
