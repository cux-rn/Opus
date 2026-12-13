// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import Opus.Design

/// Application settings: library folders, appearance and interface language.
Item {
    id: page

    /// Space kept free at the bottom for the floating player bar.
    property real bottomInset: 0
    /// Outcome of the last "Find osu! and Malody Songs" click (-1 before any click).
    property int lastAddedCount: -1
    property bool healthCopied: false
    property bool dspResetNotice: false
    property string activeScene: ""
    property string migrationNotice: ""
    property bool migrationNoticeError: false
    property string settingsSnapshotNotice: ""
    property bool settingsSnapshotError: false
    property string configuringPluginId: ""
    property var pluginDraftValues: ({})
    property bool pluginConfigSavedNotice: false

    function openPluginConfig(pluginId: string, settingsSchema: var) {
        if (page.configuringPluginId === pluginId) {
            page.configuringPluginId = "";
            page.pluginConfigSavedNotice = false;
            PluginManager.clearPluginActionStatus();
            return;
        }
        const stored = PluginManager.pluginStorageValues(pluginId) || ({});
        const draft = {};
        if (settingsSchema && settingsSchema.length) {
            for (let i = 0; i < settingsSchema.length; ++i) {
                const f = settingsSchema[i];
                const k = f.key;
                draft[k] = stored[k] !== undefined && stored[k] !== "" ? String(stored[k]) : String(f.defaultValue || "");
            }
        }
        page.pluginDraftValues = draft;
        page.pluginConfigSavedNotice = false;
        PluginManager.clearPluginActionStatus();
        page.configuringPluginId = pluginId;
    }

    function setPluginDraftValue(key: string, val: string) {
        const next = Object.assign({}, page.pluginDraftValues);
        next[key] = val;
        page.pluginDraftValues = next;
        page.pluginConfigSavedNotice = false;
    }

    signal openAbxRequested()
    signal inspectDuplicatesRequested()

    Timer {
        id: healthCopyReset
        interval: 1600
        onTriggered: page.healthCopied = false
    }

    Timer {
        id: dspResetNoticeTimer
        interval: 1800
        onTriggered: page.dspResetNotice = false
    }

    function findRhythmFolders() {
        page.lastAddedCount = LibraryModel.findRhythmGameFolders();
    }

    function sectionOffsetY(item: Item): real {
        if (!item)
            return 0;
        return Math.max(0, item.mapToItem(content, 0, 0).y + content.y - Theme.spacing.s16);
    }

    function jumpToSection(key: string) {
        const map = {
            library: sectionLibrary,
            audio: sectionAudio,
            dsp: sectionDsp,
            appearance: sectionAppearance,
            network: sectionNetwork,
            plugins: sectionPlugins,
            maintenance: maintSection
        };
        const targetItem = map[key];
        if (!targetItem)
            return;
        const maxScroll = Math.max(0, flick.contentHeight - flick.height);
        const dest = Math.min(maxScroll, page.sectionOffsetY(targetItem));
        if (AppSettings.reducedEffects) {
            flick.contentY = dest;
        } else {
            scrollJumpAnim.stop();
            scrollJumpAnim.to = dest;
            scrollJumpAnim.start();
        }
    }

    readonly property string activeSectionKey: {
        const y = flick.contentY + 64;
        if (y >= page.sectionOffsetY(maintSection))
            return "maintenance";
        if (y >= page.sectionOffsetY(sectionPlugins))
            return "plugins";
        if (y >= page.sectionOffsetY(sectionNetwork))
            return "network";
        if (y >= page.sectionOffsetY(sectionAppearance))
            return "appearance";
        if (y >= page.sectionOffsetY(sectionDsp))
            return "dsp";
        if (y >= page.sectionOffsetY(sectionAudio))
            return "audio";
        return "library";
    }

    NumberAnimation {
        id: scrollJumpAnim
        target: flick
        property: "contentY"
        duration: 220
        easing.type: Easing.OutCubic
    }

    // Sticky Section Quick-Jump Navigation Bar (Opus Exclusive)
    Rectangle {
        id: jumpBar
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: 48
        z: 10
        color: Theme.color.bgWindow

        Flickable {
            anchors.fill: parent
            anchors.leftMargin: Theme.spacing.s32
            anchors.rightMargin: Theme.spacing.s32
            contentWidth: jumpRow.implicitWidth
            contentHeight: height
            clip: true
            boundsBehavior: Flickable.StopAtBounds

            Row {
                id: jumpRow
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.spacing.s8

                Repeater {
                    model: [
                        { key: "library", label: qsTr("Library") },
                        { key: "audio", label: qsTr("Audio") },
                        { key: "dsp", label: qsTr("DSP") },
                        { key: "appearance", label: qsTr("Appearance") },
                        { key: "network", label: qsTr("Network") },
                        { key: "plugins", label: qsTr("Plugins") },
                        { key: "maintenance", label: qsTr("Maintenance") }
                    ]

                    delegate: Rectangle {
                        id: jumpChip
                        required property var modelData
                        readonly property bool active: page.activeSectionKey === modelData.key

                        width: jumpChipLbl.implicitWidth + 2 * Theme.spacing.s12
                        height: 28
                        radius: height / 2
                        color: active ? Theme.color.accent
                            : jumpChipArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceSunken

                        Label {
                            id: jumpChipLbl
                            anchors.centerIn: parent
                            text: jumpChip.modelData.label
                            textStyle: jumpChip.active ? Theme.typography.captionStrong : Theme.typography.caption
                            color: jumpChip.active ? "#ffffff" : Theme.color.labelPrimary
                        }

                        MouseArea {
                            id: jumpChipArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: page.jumpToSection(jumpChip.modelData.key)
                        }
                    }
                }
            }
        }

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 1
            color: Theme.color.separator
            opacity: flick.contentY > 4 ? 1.0 : 0.0
        }
    }

    Flickable {
        id: flick
        anchors.top: jumpBar.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        contentWidth: width
        contentHeight: content.implicitHeight + page.bottomInset + Theme.spacing.s48
        clip: true
        interactive: false
        boundsBehavior: Flickable.StopAtBounds

        WheelScroller {
            flickable: flick
        }

        Column {
            id: content
            x: Theme.spacing.s32
            y: Theme.spacing.s24
            width: Math.min(flick.width - 2 * Theme.spacing.s32, 720)
            spacing: Theme.spacing.s32

            Label {
                width: parent.width
                text: qsTr("Settings")
                textStyle: Theme.typography.largeTitle
            }

            // Library
            Column {
                id: sectionLibrary
                width: parent.width
                spacing: Theme.spacing.s12

                Column {
                    width: parent.width
                    spacing: Theme.spacing.s4

                    Label {
                        text: qsTr("Library")
                        textStyle: Theme.typography.title2
                    }
                    Label {
                        width: parent.width
                        wrapMode: Text.WordWrap
                        elide: Text.ElideNone
                        text: qsTr("Opus only reads your folders. It never moves, renames or changes your files.")
                        textStyle: Theme.typography.callout
                        color: Theme.color.labelSecondary
                    }
                }

                // Multi-library profile switcher (FEATURE_MATRIX §5)
                Rectangle {
                    width: parent.width
                    height: profileCol.implicitHeight + 2 * Theme.spacing.s12
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: profileCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.rightMargin: Theme.spacing.s16
                        spacing: Theme.spacing.s8

                        Label {
                            text: qsTr("Library Profiles")
                            textStyle: Theme.typography.captionStrong
                            color: Theme.color.labelSecondary
                        }

                        Flow {
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Repeater {
                                model: LibraryModel.profiles

                                delegate: Rectangle {
                                    id: profChip
                                    required property var modelData
                                    readonly property bool active: LibraryModel.activeProfile === modelData.id

                                    width: profChipRow.implicitWidth + 2 * Theme.spacing.s12
                                    height: 30
                                    radius: height / 2
                                    color: active ? Theme.color.accent
                                        : profArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceRaised

                                    MouseArea {
                                        id: profArea
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: LibraryModel.switchProfile(profChip.modelData.id)
                                    }

                                    Row {
                                        id: profChipRow
                                        anchors.centerIn: parent
                                        spacing: Theme.spacing.s4

                                        Label {
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: profChip.modelData.name
                                            textStyle: profChip.active ? Theme.typography.captionStrong : Theme.typography.caption
                                            color: profChip.active ? "#ffffff" : Theme.color.labelPrimary
                                        }

                                        Label {
                                            visible: !profChip.modelData.isDefault
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: "×"
                                            textStyle: Theme.typography.captionStrong
                                            color: profChip.active ? "#ffffff" : Theme.color.labelTertiary

                                            MouseArea {
                                                anchors.fill: parent
                                                anchors.margins: -Theme.spacing.s4
                                                cursorShape: Qt.PointingHandCursor
                                                onClicked: mouse => {
                                                    mouse.accepted = true;
                                                    LibraryModel.deleteProfile(profChip.modelData.id);
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        Row {
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Rectangle {
                                width: Math.min(260, parent.width - createProfBtn.implicitWidth - Theme.spacing.s8)
                                height: 32
                                radius: Theme.radius.r8
                                color: Theme.color.surfaceRaised
                                border.width: 1
                                border.color: newProfileInput.activeFocus ? Theme.color.accent : Theme.color.separator

                                TextInput {
                                    id: newProfileInput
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
                                    onAccepted: {
                                        if (text.trim() !== "") {
                                            LibraryModel.createProfile(text.trim());
                                            text = "";
                                        }
                                    }

                                    Label {
                                        anchors.fill: parent
                                        verticalAlignment: Text.AlignVCenter
                                        visible: newProfileInput.text.length === 0
                                        text: qsTr("New profile name (e.g. Hi-Res FLAC)")
                                        textStyle: Theme.typography.caption
                                        color: Theme.color.labelTertiary
                                    }
                                }
                            }

                            Button {
                                id: createProfBtn
                                variant: "secondary"
                                iconName: "plus"
                                enabled: newProfileInput.text.trim() !== ""
                                text: qsTr("New Profile")
                                onClicked: {
                                    LibraryModel.createProfile(newProfileInput.text.trim());
                                    newProfileInput.text = "";
                                }
                            }
                        }
                    }
                }

                Column {
                    width: parent.width
                    spacing: Theme.spacing.s8

                    Rectangle {
                        width: parent.width
                        height: emptyFoldersLabel.implicitHeight + 2 * Theme.spacing.s16
                        visible: LibraryModel.folderEntries.length === 0
                        radius: Theme.radius.r12
                        color: Theme.color.surfaceSunken

                        Label {
                            id: emptyFoldersLabel
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.leftMargin: Theme.spacing.s16
                            anchors.rightMargin: Theme.spacing.s16
                            text: qsTr("No folders added yet.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    Repeater {
                        model: LibraryModel.folderEntries

                        delegate: Rectangle {
                            id: folderRow
                            required property var modelData

                            width: parent.width
                            height: Math.max(56, folderText.implicitHeight + 2 * Theme.spacing.s12)
                            radius: Theme.radius.r12
                            color: Theme.color.surfaceSunken

                            Icon {
                                id: folderIcon
                                anchors.left: parent.left
                                anchors.leftMargin: Theme.spacing.s16
                                anchors.verticalCenter: parent.verticalCenter
                                name: folderRow.modelData.kind === "charts" ? "osu" : "folder"
                                size: 20
                                color: Theme.color.accent
                            }

                            Column {
                                id: folderText
                                anchors.left: folderIcon.right
                                anchors.leftMargin: Theme.spacing.s12
                                anchors.right: removeButton.left
                                anchors.rightMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s2

                                Label {
                                    width: parent.width
                                    content: true
                                    text: folderRow.modelData.displayPath
                                    textStyle: Theme.typography.body
                                }
                                Label {
                                    width: parent.width
                                    text: folderRow.modelData.kind === "charts"
                                        ? qsTr("osu! / Malody songs")
                                        : qsTr("Music folder")
                                    textStyle: Theme.typography.callout
                                    color: Theme.color.labelSecondary
                                }
                            }

                            IconButton {
                                id: removeButton
                                anchors.right: parent.right
                                anchors.rightMargin: Theme.spacing.s8
                                anchors.verticalCenter: parent.verticalCenter
                                iconName: "close"
                                iconSize: 16
                                iconColor: Theme.color.labelSecondary
                                accessibleName: qsTr("Remove %1").arg(folderRow.modelData.displayPath)
                                onClicked: LibraryModel.removeFolder(folderRow.modelData.path)
                            }
                        }
                    }
                }

                Flow {
                    width: parent.width
                    spacing: Theme.spacing.s12

                    Button {
                        variant: "primary"
                        iconName: "plus"
                        text: qsTr("Add Folder…")
                        onClicked: {
                            folderPicker.active = false; // a fresh dialog each time; it opens itself
                            folderPicker.active = true;
                        }
                    }
                    Button {
                        variant: "secondary"
                        iconName: "osu"
                        text: qsTr("Find osu! and Malody Songs")
                        onClicked: page.findRhythmFolders()
                    }
                    Button {
                        variant: "secondary"
                        iconName: "repeat"
                        enabled: !LibraryModel.scanning && LibraryModel.folderEntries.length > 0
                        text: LibraryModel.scanning ? qsTr("Scanning…") : qsTr("Rescan")
                        onClicked: LibraryModel.rescan()
                    }
                    Button {
                        variant: "secondary"
                        enabled: LibraryModel.totalCount > 0
                        text: LibraryModel.scanningBeatGrid
                            ? qsTr("Stop BPM Scan (%1/%2)").arg(LibraryModel.beatGridScanned).arg(LibraryModel.beatGridTotal)
                            : qsTr("Analyze BPM")
                        onClicked: {
                            if (LibraryModel.scanningBeatGrid) {
                                LibraryModel.stopBeatGridScan();
                            } else {
                                LibraryModel.startBeatGridScan();
                            }
                        }
                    }
                }

                Label {
                    width: parent.width
                    visible: page.lastAddedCount >= 0
                    wrapMode: Text.WordWrap
                    elide: Text.ElideNone
                    text: page.lastAddedCount > 0
                        ? qsTr("Added %n rhythm-game folders", "", page.lastAddedCount)
                        : qsTr("No new osu! or Malody folders found in the usual places.")
                    textStyle: Theme.typography.callout
                    color: Theme.color.labelSecondary
                }

                // Songs Page Category Filter Tabs (dynamic folder-following + optional built-ins + custom queries)
                Rectangle {
                    id: songCategoriesCard
                    width: parent.width
                    height: songCatCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: songCatCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.margins: Theme.spacing.s16
                        spacing: Theme.spacing.s12

                        Item {
                            width: parent.width
                            height: Math.max(catTitleCol.implicitHeight, resetCatBtn.implicitHeight)

                            Column {
                                id: catTitleCol
                                anchors.left: parent.left
                                anchors.right: resetCatBtn.left
                                anchors.rightMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s2

                                Label {
                                    width: parent.width
                                    text: qsTr("Songs page categories")
                                    textStyle: Theme.typography.body
                                }
                                Label {
                                    width: parent.width
                                    wrapMode: Text.WordWrap
                                    elide: Text.ElideNone
                                    text: qsTr("Choose which category tabs appear above your Songs list. Folders you add above appear automatically; rhythm-game sources only show when present.")
                                    textStyle: Theme.typography.callout
                                    color: Theme.color.labelSecondary
                                }
                            }

                            Button {
                                id: resetCatBtn
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                variant: "plain"
                                text: qsTr("Reset")
                                onClicked: AppSettings.resetSongCategories()
                            }
                        }

                        // Follow added folders toggle
                        Item {
                            width: parent.width
                            height: Math.max(followDirLbl.implicitHeight, followDirToggle.implicitHeight)

                            Label {
                                id: followDirLbl
                                anchors.left: parent.left
                                anchors.right: followDirToggle.left
                                anchors.rightMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                wrapMode: Text.WordWrap
                                elide: Text.ElideNone
                                text: qsTr("Follow added library folders automatically")
                                textStyle: Theme.typography.callout
                                color: Theme.color.labelPrimary
                            }

                            Toggle {
                                id: followDirToggle
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                checked: AppSettings.showFolderCategories
                                accessibleName: qsTr("Follow added library folders automatically")
                                onToggled: checked => AppSettings.showFolderCategories = checked
                            }
                        }

                        // Built-in optional smart category chips
                        Column {
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Label {
                                width: parent.width
                                text: qsTr("Built-in filter tabs (click to show or hide)")
                                textStyle: Theme.typography.caption
                                color: Theme.color.labelSecondary
                            }

                            Flow {
                                width: parent.width
                                spacing: Theme.spacing.s8

                                Repeater {
                                    model: [
                                        { id: "lossless", label: qsTr("Lossless") },
                                        { id: "unheard", label: qsTr("Unheard") },
                                        { id: "topRated", label: qsTr("Rated 4★+") },
                                        { id: "highBpm", label: qsTr("180+ BPM") },
                                        { id: "visuals", label: qsTr("Video / SB") }
                                    ]
                                    delegate: Rectangle {
                                        id: builtinCatPill
                                        required property var modelData
                                        readonly property bool active: {
                                            const list = AppSettings.enabledBuiltinCategories;
                                            for (let i = 0; i < list.length; ++i) {
                                                if (list[i] === builtinCatPill.modelData.id)
                                                    return true;
                                            }
                                            return false;
                                        }
                                        height: 28
                                        width: builtinCatRow.implicitWidth + 2 * Theme.spacing.s12
                                        radius: height / 2
                                        color: active ? Theme.color.fillSelected
                                            : builtinCatArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceRaised
                                        border.width: 1
                                        border.color: active ? Theme.color.accent : Theme.color.separator

                                        // Icons, not "✓"/"+" characters: the CJK faces lack "✓" (DESIGN_SYSTEM §3.1).
                                        Row {
                                            id: builtinCatRow
                                            anchors.centerIn: parent
                                            spacing: Theme.spacing.s4

                                            Icon {
                                                anchors.verticalCenter: parent.verticalCenter
                                                name: builtinCatPill.active ? "check" : "plus"
                                                size: 12
                                                color: builtinCatPill.active ? Theme.color.accent : Theme.color.labelSecondary
                                            }
                                            Label {
                                                anchors.verticalCenter: parent.verticalCenter
                                                text: builtinCatPill.modelData.label
                                                textStyle: builtinCatPill.active ? Theme.typography.captionStrong : Theme.typography.caption
                                                color: builtinCatPill.active ? Theme.color.accent : Theme.color.labelSecondary
                                            }
                                        }
                                        MouseArea {
                                            id: builtinCatArea
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: AppSettings.toggleBuiltinCategory(builtinCatPill.modelData.id)
                                        }
                                    }
                                }
                            }
                        }

                        // User-defined custom categories
                        Column {
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Label {
                                width: parent.width
                                text: qsTr("Custom categories (keyword, artist:, ext:, bpm:, #tag)")
                                textStyle: Theme.typography.caption
                                color: Theme.color.labelSecondary
                            }

                            Flow {
                                visible: AppSettings.customSongCategories.length > 0
                                width: parent.width
                                spacing: Theme.spacing.s8

                                Repeater {
                                    model: AppSettings.customSongCategories
                                    delegate: Rectangle {
                                        id: customCatTag
                                        required property var modelData
                                        height: 28
                                        width: customCatRow.implicitWidth + 2 * Theme.spacing.s12
                                        radius: height / 2
                                        color: Theme.color.fillSelected
                                        border.width: 1
                                        border.color: Theme.color.accent

                                        Row {
                                            id: customCatRow
                                            anchors.centerIn: parent
                                            spacing: Theme.spacing.s8

                                            Label {
                                                anchors.verticalCenter: parent.verticalCenter
                                                text: String(customCatTag.modelData.name ?? "")
                                                    + " · " + String(customCatTag.modelData.query ?? "")
                                                textStyle: Theme.typography.captionStrong
                                                color: Theme.color.accent
                                            }
                                            IconButton {
                                                anchors.verticalCenter: parent.verticalCenter
                                                width: 18
                                                height: 18
                                                iconSize: 11
                                                iconName: "close"
                                                iconColor: Theme.color.accent
                                                accessibleName: qsTr("Remove category")
                                                onClicked: AppSettings.removeCustomSongCategory(
                                                    String(customCatTag.modelData.id ?? ""))
                                            }
                                        }
                                    }
                                }
                            }

                            Row {
                                width: parent.width
                                spacing: Theme.spacing.s8

                                Rectangle {
                                    width: Math.max(120, Math.floor((parent.width - addCatBtn.width - 2 * Theme.spacing.s8) * 0.38))
                                    height: 34
                                    radius: Theme.radius.r8
                                    color: Theme.color.surfaceRaised
                                    border.width: 1
                                    border.color: customCatNameInput.activeFocus ? Theme.color.accent : Theme.color.separator

                                    TextInput {
                                        id: customCatNameInput
                                        anchors.fill: parent
                                        anchors.leftMargin: Theme.spacing.s12
                                        anchors.rightMargin: Theme.spacing.s12
                                        verticalAlignment: TextInput.AlignVCenter
                                        color: Theme.color.labelPrimary
                                        selectionColor: Theme.color.fillSelected
                                        selectedTextColor: Theme.color.labelPrimary
                                        font.family: Theme.fontFamily
                                        font.pixelSize: Theme.typography.caption.size
                                        selectByMouse: true
                                        clip: true

                                        Label {
                                            anchors.fill: parent
                                            verticalAlignment: Text.AlignVCenter
                                            visible: customCatNameInput.text.length === 0
                                            text: qsTr("Name (e.g. Ballads)")
                                            textStyle: Theme.typography.caption
                                            color: Theme.color.labelTertiary
                                        }
                                    }
                                }

                                Rectangle {
                                    width: Math.max(140, parent.width - addCatBtn.width - 2 * Theme.spacing.s8
                                        - Math.max(120, Math.floor((parent.width - addCatBtn.width - 2 * Theme.spacing.s8) * 0.38)))
                                    height: 34
                                    radius: Theme.radius.r8
                                    color: Theme.color.surfaceRaised
                                    border.width: 1
                                    border.color: customCatQueryInput.activeFocus ? Theme.color.accent : Theme.color.separator

                                    TextInput {
                                        id: customCatQueryInput
                                        anchors.fill: parent
                                        anchors.leftMargin: Theme.spacing.s12
                                        anchors.rightMargin: Theme.spacing.s12
                                        verticalAlignment: TextInput.AlignVCenter
                                        color: Theme.color.labelPrimary
                                        selectionColor: Theme.color.fillSelected
                                        selectedTextColor: Theme.color.labelPrimary
                                        font.family: Theme.fontFamily
                                        font.pixelSize: Theme.typography.caption.size
                                        selectByMouse: true
                                        clip: true
                                        onAccepted: {
                                            if (customCatNameInput.text.trim() !== "" && customCatQueryInput.text.trim() !== "") {
                                                AppSettings.addCustomSongCategory(
                                                    customCatNameInput.text, customCatQueryInput.text);
                                                customCatNameInput.text = "";
                                                customCatQueryInput.text = "";
                                            }
                                        }

                                        Label {
                                            anchors.fill: parent
                                            verticalAlignment: Text.AlignVCenter
                                            visible: customCatQueryInput.text.length === 0
                                            text: qsTr("Rule (e.g. ext:flac, artist:Aimer, bpm:60..100)")
                                            textStyle: Theme.typography.caption
                                            color: Theme.color.labelTertiary
                                        }
                                    }
                                }

                                Button {
                                    id: addCatBtn
                                    width: 76
                                    height: 34
                                    variant: "primary"
                                    enabled: customCatNameInput.text.trim() !== "" && customCatQueryInput.text.trim() !== ""
                                    text: qsTr("Add")
                                    onClicked: {
                                        AppSettings.addCustomSongCategory(
                                            customCatNameInput.text, customCatQueryInput.text);
                                        customCatNameInput.text = "";
                                        customCatQueryInput.text = "";
                                    }
                                }
                            }
                        }
                    }
                }

                // Library Health Report card (FEATURE_MATRIX §5)
                Rectangle {
                    id: healthCard
                    visible: LibraryModel.totalCount > 0
                    width: parent.width
                    height: healthCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    readonly property var h: LibraryModel.libraryHealth
                    property bool compareOpen: false
                    readonly property var dupGroups: {
                        void LibraryModel.libraryHealth;
                        return compareOpen ? LibraryModel.duplicateGroups(12) : [];
                    }

                    Column {
                        id: healthCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.margins: Theme.spacing.s16
                        spacing: Theme.spacing.s12

                        Item {
                            width: parent.width
                            height: Math.max(healthTitle.implicitHeight, copyHealthBtn.implicitHeight)

                            Label {
                                id: healthTitle
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Library Health")
                                textStyle: Theme.typography.headline
                            }

                            Row {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s8

                                Button {
                                    anchors.verticalCenter: parent.verticalCenter
                                    variant: "plain"
                                    text: LibraryModel.scanningAudioHash
                                        ? qsTr("Hashing %1/%2").arg(LibraryModel.audioHashScanned).arg(LibraryModel.audioHashTotal)
                                        : qsTr("Scan Fingerprints")
                                    onClicked: {
                                        if (LibraryModel.scanningAudioHash) {
                                            LibraryModel.stopAudioHashScan();
                                        } else {
                                            LibraryModel.startAudioHashScan();
                                        }
                                    }
                                }

                                Button {
                                    visible: Number(healthCard.h.duplicateGroups ?? 0) > 0
                                    anchors.verticalCenter: parent.verticalCenter
                                    variant: "plain"
                                    text: qsTr("Inspect Duplicates")
                                    onClicked: page.inspectDuplicatesRequested()
                                }

                                Button {
                                    visible: Number(healthCard.h.duplicateGroups ?? 0) > 0
                                    anchors.verticalCenter: parent.verticalCenter
                                    variant: "plain"
                                    text: healthCard.compareOpen ? qsTr("Hide Comparison") : qsTr("Compare Quality")
                                    onClicked: healthCard.compareOpen = !healthCard.compareOpen
                                }

                                Button {
                                    id: copyHealthBtn
                                    anchors.verticalCenter: parent.verticalCenter
                                    variant: "plain"
                                    text: page.healthCopied ? qsTr("Copied") : qsTr("Copy Report")
                                    onClicked: {
                                        LibraryModel.copyLibraryHealthReport();
                                        page.healthCopied = true;
                                        healthCopyReset.restart();
                                    }
                                }

                                Button {
                                    anchors.verticalCenter: parent.verticalCenter
                                    variant: "plain"
                                    text: qsTr("Export .md")
                                    onClicked: healthReportDialogLoader.setSource("HealthReportFileDialog.qml",
                                                                                  { exportFormat: "markdown" })
                                }

                                Button {
                                    anchors.verticalCenter: parent.verticalCenter
                                    variant: "plain"
                                    text: qsTr("Export .csv")
                                    onClicked: healthReportDialogLoader.setSource("HealthReportFileDialog.qml",
                                                                                  { exportFormat: "csv" })
                                }
                            }
                        }

                        Row {
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Repeater {
                                model: [
                                    {
                                        label: qsTr("Lossless"),
                                        value: Number(healthCard.h.losslessCount ?? 0) > 0 && Number(healthCard.h.losslessPercent ?? 0) === 0
                                            ? "<1%"
                                            : (healthCard.h.losslessPercent ?? 0) + "%",
                                        sub: qsTr("%1 tracks").arg(Number(healthCard.h.losslessCount ?? 0))
                                    },
                                    {
                                        label: qsTr("Missing Cover"),
                                        value: String(Number(healthCard.h.missingArtworkCount ?? 0)),
                                        sub: qsTr("of %1").arg(Number(healthCard.h.totalSongs ?? 0))
                                    },
                                    {
                                        label: qsTr("R128 Analyzed"),
                                        value: Number(healthCard.h.loudnessAnalyzedCount ?? 0) > 0 && Number(healthCard.h.loudnessPercent ?? 0) === 0
                                            ? "<1%"
                                            : (healthCard.h.loudnessPercent ?? 0) + "%",
                                        sub: qsTr("%1 tracks").arg(Number(healthCard.h.loudnessAnalyzedCount ?? 0))
                                    },
                                    {
                                        label: qsTr("Video / SB"),
                                        value: String(Number(healthCard.h.withVideoCount ?? 0))
                                            + " / "
                                            + String(Number(healthCard.h.withStoryboardCount ?? 0)),
                                        sub: qsTr("rhythm visuals")
                                    }
                                ]

                                delegate: Rectangle {
                                    id: healthTile
                                    required property var modelData
                                    width: (healthCol.width - Theme.spacing.s8 * 3) / 4
                                    height: tileCol.implicitHeight + Theme.spacing.s12 * 2
                                    radius: Theme.radius.r8
                                    color: Theme.color.surfaceRaised

                                    Column {
                                        id: tileCol
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.verticalCenter: parent.verticalCenter
                                        anchors.margins: Theme.spacing.s12
                                        spacing: Theme.spacing.s2

                                        Label {
                                            width: parent.width
                                            text: healthTile.modelData.label
                                            textStyle: Theme.typography.caption
                                            color: Theme.color.labelSecondary
                                            elide: Text.ElideRight
                                        }
                                        Label {
                                            width: parent.width
                                            text: healthTile.modelData.value
                                            textStyle: Theme.typography.headline
                                            elide: Text.ElideRight
                                        }
                                        Label {
                                            width: parent.width
                                            text: healthTile.modelData.sub
                                            textStyle: Theme.typography.caption
                                            color: Theme.color.labelTertiary
                                            elide: Text.ElideRight
                                        }
                                    }
                                }
                            }
                        }

                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: (Number(healthCard.h.totalHours ?? 0) >= 0.1
                                ? qsTr("%1 h · ").arg(Number(healthCard.h.totalHours ?? 0).toFixed(1))
                                : "")
                                + qsTr("%1 songs · osu! %2 · Malody %3 · Folders %4 · %5 duplicate groups")
                                .arg(Number(healthCard.h.totalSongs ?? 0))
                                .arg(Number(healthCard.h.osuCount ?? 0))
                                .arg(Number(healthCard.h.malodyCount ?? 0))
                                .arg(Number(healthCard.h.folderCount ?? 0))
                                .arg(Number(healthCard.h.duplicateGroups ?? 0))
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelSecondary
                        }

                        // Read-only Side-by-Side Duplicate Quality Inspector (Opus Exclusive)
                        Column {
                            id: dupCompareCol
                            width: parent.width
                            visible: healthCard.compareOpen && healthCard.dupGroups.length > 0
                            spacing: Theme.spacing.s8

                            Label {
                                width: parent.width
                                wrapMode: Text.WordWrap
                                elide: Text.ElideNone
                                text: qsTr("Read-only side-by-side comparison (highest quality copy listed first; Opus never deletes your music files).")
                                textStyle: Theme.typography.micro
                                color: Theme.color.labelTertiary
                            }

                            Repeater {
                                model: healthCard.dupGroups

                                delegate: Rectangle {
                                    id: dupGroupBox
                                    required property var modelData
                                    width: dupCompareCol.width
                                    height: dupGroupInner.implicitHeight + 2 * Theme.spacing.s12
                                    radius: Theme.radius.r8
                                    color: Theme.color.surfaceRaised
                                    border.width: 1
                                    border.color: Theme.color.separator

                                    Column {
                                        id: dupGroupInner
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.verticalCenter: parent.verticalCenter
                                        anchors.margins: Theme.spacing.s12
                                        spacing: Theme.spacing.s4

                                        Row {
                                            width: parent.width
                                            spacing: Theme.spacing.s8

                                            Label {
                                                text: dupGroupBox.modelData.title + (dupGroupBox.modelData.artist !== "" ? " — " + dupGroupBox.modelData.artist : "")
                                                textStyle: Theme.typography.captionStrong
                                                color: Theme.color.labelPrimary
                                                elide: Text.ElideRight
                                                width: Math.min(implicitWidth, dupGroupInner.width - 130)
                                            }
                                            Rectangle {
                                                anchors.verticalCenter: parent.verticalCenter
                                                width: matchLbl.implicitWidth + 12
                                                height: 18
                                                radius: Theme.radius.r4
                                                color: dupGroupBox.modelData.exactHash ? Theme.color.fillSelected : Theme.color.surfaceSunken

                                                Label {
                                                    id: matchLbl
                                                    anchors.centerIn: parent
                                                    text: dupGroupBox.modelData.exactHash ? qsTr("Exact Hash") : qsTr("Same Title")
                                                    textStyle: Theme.typography.micro
                                                    color: dupGroupBox.modelData.exactHash ? Theme.color.accent : Theme.color.labelSecondary
                                                }
                                            }
                                        }

                                        Repeater {
                                            model: dupGroupBox.modelData.items

                                            delegate: Item {
                                                id: dupItemRow
                                                required property var modelData
                                                required property int index
                                                width: dupGroupInner.width
                                                height: 24

                                                Row {
                                                    anchors.left: parent.left
                                                    anchors.right: dupActionsRow.left
                                                    anchors.rightMargin: Theme.spacing.s8
                                                    anchors.verticalCenter: parent.verticalCenter
                                                    spacing: Theme.spacing.s8

                                                    Rectangle {
                                                        anchors.verticalCenter: parent.verticalCenter
                                                        width: fmtLbl.implicitWidth + 10
                                                        height: 18
                                                        radius: Theme.radius.r4
                                                        color: dupItemRow.modelData.lossless ? Theme.color.fillSelected : Theme.color.surfaceSunken

                                                        Label {
                                                            id: fmtLbl
                                                            anchors.centerIn: parent
                                                            text: dupItemRow.modelData.format
                                                            textStyle: Theme.typography.micro
                                                            color: dupItemRow.modelData.lossless ? Theme.color.accent : Theme.color.labelSecondary
                                                        }
                                                    }
                                                    Label {
                                                        visible: dupItemRow.index === 0
                                                        anchors.verticalCenter: parent.verticalCenter
                                                        text: qsTr("Best")
                                                        textStyle: Theme.typography.micro
                                                        color: Theme.color.accent
                                                    }
                                                    Label {
                                                        visible: dupItemRow.modelData.sizeText !== ""
                                                        anchors.verticalCenter: parent.verticalCenter
                                                        text: dupItemRow.modelData.sizeText
                                                        textStyle: Theme.typography.micro
                                                        tabularNumbers: true
                                                        color: Theme.color.labelSecondary
                                                    }
                                                    Label {
                                                        anchors.verticalCenter: parent.verticalCenter
                                                        text: dupItemRow.modelData.folder
                                                        textStyle: Theme.typography.micro
                                                        color: Theme.color.labelTertiary
                                                        elide: Text.ElideMiddle
                                                        width: Math.max(60, dupGroupInner.width - 260)
                                                    }
                                                }

                                                Row {
                                                    id: dupActionsRow
                                                    anchors.right: parent.right
                                                    anchors.verticalCenter: parent.verticalCenter
                                                    spacing: Theme.spacing.s8

                                                    Button {
                                                        anchors.verticalCenter: parent.verticalCenter
                                                        variant: "plain"
                                                        text: qsTr("Play")
                                                        onClicked: PlaybackController.playLibraryEntry(LibraryModel, dupItemRow.modelData.entryIndex)
                                                    }
                                                    Button {
                                                        anchors.verticalCenter: parent.verticalCenter
                                                        variant: "plain"
                                                        text: qsTr("Reveal")
                                                        onClicked: PlaybackController.showInExplorer(dupItemRow.modelData.path)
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

            // Audio output
            Column {
                id: sectionAudio
                width: parent.width
                spacing: Theme.spacing.s12

                Component.onCompleted: PlaybackController.refreshOutputDevices()

                Item {
                    width: parent.width
                    height: Math.max(audioHeading.implicitHeight, audioHeaderActions.implicitHeight)

                    Label {
                        id: audioHeading
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Audio Output")
                        textStyle: Theme.typography.title2
                    }

                    Row {
                        id: audioHeaderActions
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s8

                        Button {
                            variant: "plain"
                            text: page.dspResetNotice ? qsTr("DSP Reset") : qsTr("Reset DSP")
                            Accessible.name: qsTr("Reset all audio DSP stages to bit-perfect neutral")
                            onClicked: {
                                PlaybackController.resetAllDsp();
                                page.activeScene = "";
                                page.dspResetNotice = true;
                                dspResetNoticeTimer.restart();
                            }
                        }

                        Button {
                            id: refreshDevicesBtn
                            variant: "plain"
                            text: qsTr("Refresh Devices")
                            onClicked: PlaybackController.refreshOutputDevices()
                        }
                    }
                }

                // One-Click Listening Scene Presets (Opus Exclusive)
                Rectangle {
                    width: parent.width
                    height: sceneCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: sceneCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.margins: Theme.spacing.s16
                        spacing: Theme.spacing.s8

                        Label {
                            width: parent.width
                            text: qsTr("Listening scenes")
                            textStyle: Theme.typography.headline
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Apply a complete DSP, speed, crossfade, and ReplayGain profile in one click.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                        Flow {
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Repeater {
                                model: [
                                    { id: "bitperfect", label: qsTr("Hi-Fi Bit-Perfect") },
                                    { id: "latenight", label: qsTr("Late Night Comfort") },
                                    { id: "practice", label: qsTr("Rhythm Practice") },
                                    { id: "karaoke", label: qsTr("Karaoke Sing-Along") }
                                ]

                                delegate: Button {
                                    id: sceneBtn
                                    required property var modelData
                                    variant: page.activeScene === sceneBtn.modelData.id ? "primary" : "secondary"
                                    text: sceneBtn.modelData.label
                                    onClicked: {
                                        PlaybackController.applyListeningScene(sceneBtn.modelData.id);
                                        page.activeScene = sceneBtn.modelData.id;
                                    }
                                }
                            }
                        }
                    }
                }

                // Output device selector
                Rectangle {
                    width: parent.width
                    height: deviceCol.implicitHeight + 2 * Theme.spacing.s12
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: deviceCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: Theme.spacing.s12
                        spacing: Theme.spacing.s4

                        Label {
                            leftPadding: Theme.spacing.s8
                            bottomPadding: Theme.spacing.s4
                            text: qsTr("Output device")
                            textStyle: Theme.typography.captionStrong
                            color: Theme.color.labelSecondary
                        }

                        // System default option
                        Rectangle {
                            readonly property bool selected: PlaybackController.outputDeviceId === ""
                            width: parent.width
                            height: 36
                            radius: Theme.radius.r8
                            color: selected ? Theme.color.fillSelected
                                : defDevArea.containsMouse ? Theme.color.fillHover : "transparent"

                            Label {
                                anchors.left: parent.left
                                anchors.leftMargin: Theme.spacing.s12
                                anchors.right: parent.right
                                anchors.rightMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("System Default")
                                textStyle: parent.selected ? Theme.typography.calloutStrong : Theme.typography.callout
                                color: parent.selected ? Theme.color.accent : Theme.color.labelPrimary
                            }
                            MouseArea {
                                id: defDevArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: PlaybackController.outputDeviceId = ""
                            }
                        }

                        Repeater {
                            model: PlaybackController.outputDevices

                            delegate: Rectangle {
                                id: devRow
                                required property var modelData
                                readonly property bool selected: PlaybackController.outputDeviceId === modelData.id

                                width: deviceCol.width
                                height: 36
                                radius: Theme.radius.r8
                                color: selected ? Theme.color.fillSelected
                                    : devArea.containsMouse ? Theme.color.fillHover : "transparent"

                                Label {
                                    anchors.left: parent.left
                                    anchors.leftMargin: Theme.spacing.s12
                                    anchors.right: parent.right
                                    anchors.rightMargin: Theme.spacing.s12
                                    anchors.verticalCenter: parent.verticalCenter
                                    content: true
                                    text: devRow.modelData.isDefault
                                        ? devRow.modelData.name + " · " + qsTr("Default")
                                        : devRow.modelData.name
                                    textStyle: devRow.selected ? Theme.typography.calloutStrong : Theme.typography.callout
                                    color: devRow.selected ? Theme.color.accent : Theme.color.labelPrimary
                                }
                                MouseArea {
                                    id: devArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: PlaybackController.outputDeviceId = devRow.modelData.id
                                }
                            }
                        }
                    }
                }

                // Dual output mirror (headphones + speakers simultaneous playback)
                Rectangle {
                    width: parent.width
                    height: dualCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: dualCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: Theme.spacing.s16
                        spacing: Theme.spacing.s12

                        Item {
                            width: parent.width
                            height: Math.max(dualHeaderCol.implicitHeight, dualToggle.implicitHeight)

                            Column {
                                id: dualHeaderCol
                                anchors.left: parent.left
                                anchors.right: dualToggle.left
                                anchors.rightMargin: Theme.spacing.s16
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s2

                                Label {
                                    width: parent.width
                                    text: qsTr("Dual output (Headphones + Speakers)")
                                    textStyle: Theme.typography.body
                                }
                                Label {
                                    width: parent.width
                                    wrapMode: Text.WordWrap
                                    elide: Text.ElideNone
                                    text: qsTr("Play simultaneously to a second audio device with automatic clock-drift sync. Primary output keeps master clock and bit-perfect priority.")
                                    textStyle: Theme.typography.callout
                                    color: Theme.color.labelSecondary
                                }
                            }

                            Toggle {
                                id: dualToggle
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                checked: PlaybackController.dualOutputEnabled
                                accessibleName: qsTr("Dual output")
                                onToggled: checked => PlaybackController.dualOutputEnabled = checked
                            }
                        }

                        Column {
                            visible: PlaybackController.dualOutputEnabled
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Label {
                                text: qsTr("Secondary device")
                                textStyle: Theme.typography.captionStrong
                                color: Theme.color.labelSecondary
                            }

                            Column {
                                id: secDeviceCol
                                width: parent.width
                                spacing: Theme.spacing.s4

                                Repeater {
                                    model: PlaybackController.outputDevices

                                    delegate: Rectangle {
                                        id: secDevRow
                                        required property var modelData
                                        readonly property bool isPrimary: PlaybackController.outputDeviceId === ""
                                            ? Boolean(modelData.isDefault)
                                            : (PlaybackController.outputDeviceId === modelData.id)
                                        readonly property bool selected: PlaybackController.secondaryOutputDeviceId === modelData.id

                                        width: secDeviceCol.width
                                        height: 34
                                        radius: Theme.radius.r8
                                        opacity: isPrimary ? 0.48 : 1.0
                                        color: selected ? Theme.color.fillSelected
                                            : (secDevArea.containsMouse && !isPrimary) ? Theme.color.fillHover : "transparent"

                                        Label {
                                            anchors.left: parent.left
                                            anchors.leftMargin: Theme.spacing.s12
                                            anchors.right: parent.right
                                            anchors.rightMargin: Theme.spacing.s12
                                            anchors.verticalCenter: parent.verticalCenter
                                            content: true
                                            text: secDevRow.isPrimary
                                                ? secDevRow.modelData.name + " · " + qsTr("Primary")
                                                : secDevRow.modelData.name
                                            textStyle: secDevRow.selected ? Theme.typography.calloutStrong : Theme.typography.callout
                                            color: secDevRow.selected ? Theme.color.accent : Theme.color.labelPrimary
                                        }

                                        MouseArea {
                                            id: secDevArea
                                            anchors.fill: parent
                                            enabled: !secDevRow.isPrimary
                                            hoverEnabled: true
                                            cursorShape: secDevRow.isPrimary ? Qt.ArrowCursor : Qt.PointingHandCursor
                                            onClicked: PlaybackController.secondaryOutputDeviceId = secDevRow.modelData.id
                                        }
                                    }
                                }
                            }

                            // Secondary independent relative volume
                            Item {
                                width: parent.width
                                height: 32

                                Label {
                                    anchors.left: parent.left
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: qsTr("Secondary volume")
                                    textStyle: Theme.typography.callout
                                    color: Theme.color.labelPrimary
                                }

                                Row {
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    spacing: Theme.spacing.s12

                                    Slider {
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: 160
                                        value: PlaybackController.secondaryVolume
                                        accessibleName: qsTr("Secondary output volume")
                                        onMoved: v => PlaybackController.secondaryVolume = v
                                        onCommitted: v => PlaybackController.secondaryVolume = v
                                    }

                                    Label {
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: 44
                                        horizontalAlignment: Text.AlignRight
                                        text: Math.round(PlaybackController.secondaryVolume * 100) + "%"
                                        textStyle: Theme.typography.captionStrong
                                        color: Theme.color.labelSecondary
                                    }
                                }
                            }

                            // Acoustic / Bluetooth delay compensation (-50..+300 ms, 1 ms fine steps)
                            Item {
                                width: parent.width
                                height: 32

                                Label {
                                    anchors.left: parent.left
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: qsTr("Delay compensation")
                                    textStyle: Theme.typography.callout
                                    color: Theme.color.labelPrimary
                                }

                                Row {
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    spacing: Theme.spacing.s8

                                    Slider {
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: 160
                                        value: (PlaybackController.secondaryDelayMs + 50) / 350.0
                                        accessibleName: qsTr("Secondary output delay compensation")
                                        onMoved: v => PlaybackController.secondaryDelayMs = Math.round(v * 350) - 50
                                        onCommitted: v => PlaybackController.secondaryDelayMs = Math.round(v * 350) - 50
                                    }

                                    Label {
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: 54
                                        horizontalAlignment: Text.AlignRight
                                        text: PlaybackController.secondaryDelayMs > 0
                                            ? "+" + qsTr("%1 ms").arg(PlaybackController.secondaryDelayMs)
                                            : qsTr("%1 ms").arg(PlaybackController.secondaryDelayMs)
                                        textStyle: Theme.typography.captionStrong
                                        color: Theme.color.labelSecondary
                                    }
                                }
                            }

                            Label {
                                width: parent.width
                                visible: PlaybackController.secondaryOutputDevice !== "" || PlaybackController.secondaryOutputError !== ""
                                wrapMode: Text.WordWrap
                                elide: Text.ElideNone
                                content: true
                                text: PlaybackController.secondaryOutputDevice !== ""
                                    ? qsTr("Mirroring to: %1").arg(PlaybackController.secondaryOutputDevice)
                                    : qsTr("Secondary inactive: %1").arg(PlaybackController.secondaryOutputError)
                                textStyle: Theme.typography.caption
                                color: PlaybackController.secondaryOutputDevice !== "" ? Theme.color.success : Theme.color.warning
                            }
                        }
                    }
                }

                Rectangle {
                    width: parent.width
                    height: Math.max(audioText.implicitHeight, exclusiveToggle.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: audioText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: exclusiveToggle.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("WASAPI exclusive mode")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Bypass the Windows mixer for bit-perfect output. Other apps cannot play sound while Opus is playing.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                        Label {
                            width: parent.width
                            visible: PlaybackController.outputDevice !== ""
                            content: true
                            text: PlaybackController.bitPerfect
                                ? qsTr("Output: %1 · Bit-perfect").arg(PlaybackController.outputDevice)
                                : qsTr("Output: %1").arg(PlaybackController.outputDevice)
                            textStyle: Theme.typography.callout
                            color: PlaybackController.bitPerfect ? Theme.color.success : Theme.color.labelTertiary
                        }
                    }

                    Toggle {
                        id: exclusiveToggle
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        checked: PlaybackController.exclusiveMode
                        accessibleName: qsTr("WASAPI exclusive mode")
                        onToggled: checked => PlaybackController.exclusiveMode = checked
                    }
                }

                // WASAPI output buffer latency selector
                Rectangle {
                    width: parent.width
                    height: Math.max(bufText.implicitHeight, bufControl.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: bufText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: bufControl.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("Output buffer latency")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Shorter buffers seek faster; longer buffers prevent dropouts on busy systems.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    SegmentedControl {
                        id: bufControl
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        segmentWidth: 66
                        options: ["20 ms", "40 ms", "80 ms", "160 ms"]
                        currentIndex: PlaybackController.bufferMs <= 25 ? 0
                            : PlaybackController.bufferMs <= 60 ? 1
                            : PlaybackController.bufferMs <= 120 ? 2 : 3
                        onActivated: index => {
                            const sizes = [20, 40, 80, 160];
                            PlaybackController.bufferMs = sizes[index];
                        }
                    }
                }

                // High-quality soxr VHQ output resampling / upsampling
                Rectangle {
                    width: parent.width
                    height: Math.max(srcText.implicitHeight, srcControl.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: srcText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: srcControl.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("Output resampling (soxr VHQ)")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Keep Native for bit-perfect bypass, or upsample in 64-bit linear-phase VHQ before DAC output.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    SegmentedControl {
                        id: srcControl
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        segmentWidth: 62
                        options: [qsTr("Native"), "2×", "48k", "96k", "192k"]
                        currentIndex: PlaybackController.targetSampleRate === -2 ? 1
                            : PlaybackController.targetSampleRate === 48000 ? 2
                            : PlaybackController.targetSampleRate === 96000 ? 3
                            : PlaybackController.targetSampleRate === 192000 ? 4 : 0
                        onActivated: index => {
                            const rates = [0, -2, 48000, 96000, 192000];
                            PlaybackController.targetSampleRate = rates[index];
                        }
                    }
                }

                // Output bit-depth & TPDF / noise-shaped dither (FEATURE_MATRIX §1)
                Rectangle {
                    width: parent.width
                    height: ditherCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: ditherCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.rightMargin: Theme.spacing.s16
                        spacing: Theme.spacing.s12

                        Item {
                            width: parent.width
                            height: Math.max(ditherText.implicitHeight, ditherControl.implicitHeight)

                            Column {
                                id: ditherText
                                anchors.left: parent.left
                                anchors.right: ditherControl.left
                                anchors.rightMargin: Theme.spacing.s16
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s2

                                Label {
                                    width: parent.width
                                    text: qsTr("Output dither & noise shaping")
                                    textStyle: Theme.typography.body
                                }
                                Label {
                                    width: parent.width
                                    wrapMode: Text.WordWrap
                                    elide: Text.ElideNone
                                    text: qsTr("Keep Off for bit-perfect output, or apply 64-bit TPDF / psychoacoustic noise shaping before quantization.")
                                    textStyle: Theme.typography.callout
                                    color: Theme.color.labelSecondary
                                }
                            }

                            SegmentedControl {
                                id: ditherControl
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                segmentWidth: 82
                                options: [qsTr("Off"), qsTr("TPDF"), qsTr("Shaped")]
                                currentIndex: PlaybackController.ditherMode === "tpdf" ? 1
                                    : PlaybackController.ditherMode === "shaped" ? 2 : 0
                                onActivated: index => {
                                    const modes = ["off", "tpdf", "shaped"];
                                    PlaybackController.ditherMode = modes[index];
                                }
                            }
                        }

                        Item {
                            visible: PlaybackController.ditherMode !== "off"
                            width: parent.width
                            height: Math.max(bitsLabel.implicitHeight, bitsControl.implicitHeight)

                            Label {
                                id: bitsLabel
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Target bit depth")
                                textStyle: Theme.typography.callout
                                color: Theme.color.labelSecondary
                            }

                            SegmentedControl {
                                id: bitsControl
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                segmentWidth: 74
                                options: [qsTr("Auto"), "16-bit", "24-bit"]
                                currentIndex: PlaybackController.ditherBits === 16 ? 1
                                    : PlaybackController.ditherBits === 24 ? 2 : 0
                                onActivated: index => {
                                    const bits = [0, 16, 24];
                                    PlaybackController.ditherBits = bits[index];
                                }
                            }
                        }
                    }
                }

                // Real-time 64-bit 5th-order PCM -> 1-bit DSD DoP modulation (FEATURE_MATRIX §1, free)
                Rectangle {
                    width: parent.width
                    height: Math.max(dsdText.implicitHeight, dsdControl.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: dsdText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: dsdControl.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("Real-time PCM → DSD (DoP)")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            text: PlaybackController.exclusiveMode
                                ? qsTr("5th-order 64-bit Sigma-Delta modulator over 24-bit DoP (176.4 / 352.8 kHz). Requires a DoP-capable DAC.")
                                : qsTr("Enable WASAPI Exclusive mode above to activate bit-exact DoP output for DSD DACs.")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelSecondary
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                        }
                    }

                    SegmentedControl {
                        id: dsdControl
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        segmentWidth: 78
                        options: [qsTr("Off"), "DSD64", "DSD128"]
                        currentIndex: PlaybackController.dsdMode === "dsd64" ? 1
                            : PlaybackController.dsdMode === "dsd128" ? 2 : 0
                        onActivated: index => {
                            const modes = ["off", "dsd64", "dsd128"];
                            PlaybackController.dsdMode = modes[index];
                        }
                    }
                }

                // Equal-power crossfade between queued tracks (FEATURE_MATRIX §1)
                Rectangle {
                    width: parent.width
                    height: Math.max(xfadeText.implicitHeight, xfadeControl.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: xfadeText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: xfadeControl.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("Crossfade between tracks")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Equal-power overlap when advancing between matching-format queued songs. Smart adapts duration to BPM compatibility and preserves gapless albums.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    SegmentedControl {
                        id: xfadeControl
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        segmentWidth: 54
                        options: [qsTr("Off"), "2 s", "4 s", "6 s", qsTr("Smart")]
                        currentIndex: PlaybackController.smartCrossfade ? 4
                            : PlaybackController.crossfadeSeconds >= 5.5 ? 3
                            : PlaybackController.crossfadeSeconds >= 3.5 ? 2
                            : PlaybackController.crossfadeSeconds >= 1.0 ? 1 : 0
                        onActivated: index => {
                            if (index === 4) {
                                PlaybackController.smartCrossfade = true;
                            } else {
                                const secs = [0.0, 2.0, 4.0, 6.0];
                                PlaybackController.crossfadeSeconds = secs[index];
                            }
                        }
                    }
                }

                // 64-bit Partitioned FFT Convolution / Room & Headphone IR Correction (FEATURE_MATRIX §3)
                Rectangle {
                    id: sectionDsp
                    width: parent.width
                    height: convCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: convCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.rightMargin: Theme.spacing.s16
                        spacing: Theme.spacing.s12

                        Item {
                            width: parent.width
                            height: Math.max(convText.implicitHeight, convToggle.implicitHeight)

                            Column {
                                id: convText
                                anchors.left: parent.left
                                anchors.right: convToggle.left
                                anchors.rightMargin: Theme.spacing.s16
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s2

                                Label {
                                    width: parent.width
                                    text: qsTr("Convolution / Room correction (IR)")
                                    textStyle: Theme.typography.body
                                }
                                Label {
                                    width: parent.width
                                    wrapMode: Text.WordWrap
                                    elide: Text.ElideNone
                                    text: PlaybackController.convolverIrName !== ""
                                        ? qsTr("Loaded IR: %1 (64-bit partitioned FFT)").arg(PlaybackController.convolverIrName)
                                        : qsTr("Load a .wav or .flac impulse response for room acoustics or headphone FIR correction (free).")
                                    textStyle: Theme.typography.callout
                                    color: Theme.color.labelSecondary
                                }
                            }

                            Toggle {
                                id: convToggle
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                enabled: PlaybackController.convolverIrPath !== ""
                                checked: PlaybackController.convolverEnabled && PlaybackController.convolverIrPath !== ""
                                accessibleName: qsTr("Enable convolution")
                                onToggled: checked => PlaybackController.convolverEnabled = checked
                            }
                        }

                        Item {
                            width: parent.width
                            height: Math.max(convBtns.implicitHeight, convWetControl.implicitHeight)

                            Row {
                                id: convBtns
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s8

                                Button {
                                    variant: "secondary"
                                    text: qsTr("Load IR…")
                                    onClicked: {
                                        irDialogLoader.setSource("");
                                        irDialogLoader.setSource("IrFileDialog.qml");
                                    }
                                }
                                Button {
                                    visible: PlaybackController.convolverIrPath !== ""
                                    variant: "plain"
                                    text: qsTr("Clear")
                                    onClicked: PlaybackController.clearConvolverIr()
                                }
                            }

                            SegmentedControl {
                                id: convWetControl
                                visible: PlaybackController.convolverIrPath !== ""
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                segmentWidth: 58
                                options: ["25%", "50%", "75%", "100%"]
                                currentIndex: PlaybackController.convolverWetMix >= 0.88 ? 3
                                    : PlaybackController.convolverWetMix >= 0.63 ? 2
                                    : PlaybackController.convolverWetMix >= 0.38 ? 1 : 0
                                onActivated: index => {
                                    const mix = [0.25, 0.50, 0.75, 1.0];
                                    PlaybackController.convolverWetMix = mix[index];
                                }
                            }
                        }
                    }
                }

                // ReplayGain loudness normalization + EBU R128 background scanner
                Rectangle {
                    width: parent.width
                    height: rgCardCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: rgCardCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.rightMargin: Theme.spacing.s16
                        spacing: Theme.spacing.s12

                        Item {
                            width: parent.width
                            height: Math.max(rgText.implicitHeight, rgControl.implicitHeight)

                            Column {
                                id: rgText
                                anchors.left: parent.left
                                anchors.right: rgControl.left
                                anchors.rightMargin: Theme.spacing.s16
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s2

                                Label {
                                    width: parent.width
                                    text: qsTr("ReplayGain loudness normalization")
                                    textStyle: Theme.typography.body
                                }
                                Label {
                                    width: parent.width
                                    wrapMode: Text.WordWrap
                                    elide: Text.ElideNone
                                    text: qsTr("Balance volume across tracks using ReplayGain / R128 tags or background EBU R128 analysis, with true-peak limiter protection.")
                                    textStyle: Theme.typography.callout
                                    color: Theme.color.labelSecondary
                                }
                            }

                            SegmentedControl {
                                id: rgControl
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                segmentWidth: 74
                                options: [qsTr("Off"), qsTr("Track"), qsTr("Album")]
                                currentIndex: PlaybackController.replayGainMode === "track" ? 1
                                    : PlaybackController.replayGainMode === "album" ? 2 : 0
                                onActivated: index => PlaybackController.replayGainMode = index === 1 ? "track"
                                    : index === 2 ? "album" : "off"
                            }
                        }

                        // ReplayGain reference loudness target (Opus Exclusive: -23 / -18 / -16 / -14 LUFS)
                        Item {
                            visible: PlaybackController.replayGainMode !== "off"
                            width: parent.width
                            height: Math.max(rgTargetText.implicitHeight, rgTargetControl.implicitHeight)

                            Label {
                                id: rgTargetText
                                anchors.left: parent.left
                                anchors.right: rgTargetControl.left
                                anchors.rightMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Target loudness (LUFS)")
                                textStyle: Theme.typography.caption
                                color: Theme.color.labelSecondary
                            }

                            SegmentedControl {
                                id: rgTargetControl
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                segmentWidth: 68
                                options: ["−23", "−18", "−16", "−14"]
                                currentIndex: {
                                    const t = Math.round(PlaybackController.replayGainTargetLufs);
                                    return t <= -21 ? 0 : t >= -15 ? 3 : t >= -17 ? 2 : 1;
                                }
                                onActivated: index => {
                                    const vals = [-23, -18, -16, -14];
                                    PlaybackController.replayGainTargetLufs = vals[index];
                                }
                            }
                        }

                        Item {
                            width: parent.width
                            height: Math.max(scanLoudnessCol.implicitHeight, scanLoudnessBtn.implicitHeight)

                            Column {
                                id: scanLoudnessCol
                                anchors.left: parent.left
                                anchors.right: scanLoudnessBtn.left
                                anchors.rightMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s8

                                Label {
                                    id: scanLoudnessLabel
                                    width: parent.width
                                    wrapMode: Text.WordWrap
                                    text: LibraryModel.scanningLoudness
                                        ? (qsTr("Analyzing loudness (EBU R128)… %1 / %2")
                                               .arg(LibraryModel.loudnessScanned)
                                               .arg(LibraryModel.loudnessTotal)
                                           + (LibraryModel.loudnessEtaText.length > 0
                                               ? (" · " + LibraryModel.loudnessEtaText) : ""))
                                        : (LibraryModel.loudnessTotal > 0 && LibraryModel.loudnessScanned === LibraryModel.loudnessTotal
                                            ? qsTr("EBU R128 loudness analysis complete (%1 tracks).").arg(LibraryModel.loudnessTotal)
                                            : qsTr("Untagged tracks are analyzed automatically on playback, or scan the whole library now."))
                                    textStyle: Theme.typography.caption
                                    color: Theme.color.labelSecondary
                                    tabularNumbers: true
                                }

                                Rectangle {
                                    visible: LibraryModel.scanningLoudness && LibraryModel.loudnessTotal > 0
                                    width: parent.width
                                    height: 4
                                    radius: 2
                                    color: Theme.color.fillHover

                                    Rectangle {
                                        height: parent.height
                                        radius: 2
                                        width: LibraryModel.loudnessTotal > 0
                                            ? Math.round(parent.width * Math.min(1.0, LibraryModel.loudnessScanned / LibraryModel.loudnessTotal))
                                            : 0
                                        color: Theme.color.accent
                                        Behavior on width {
                                            NumberAnimation { duration: 160; easing.type: Easing.OutCubic }
                                        }
                                    }
                                }
                            }

                            Button {
                                id: scanLoudnessBtn
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                variant: "secondary"
                                enabled: LibraryModel.totalCount > 0
                                text: LibraryModel.scanningLoudness ? qsTr("Cancel") : qsTr("Scan Loudness")
                                onClicked: {
                                    if (LibraryModel.scanningLoudness)
                                        LibraryModel.stopLoudnessScan();
                                    else
                                        LibraryModel.startLoudnessScan();
                                }
                            }
                        }
                    }
                }

                // Mastering 8x true-peak limiter ceiling (Opus Exclusive)
                Rectangle {
                    width: parent.width
                    height: Math.max(limText.implicitHeight, limControl.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: limText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: limControl.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("True-Peak limiter ceiling")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("8× oversampled mastering limiter headroom when DSP is active. −1.0 dBTP prevents inter-sample clipping; −0.1 dBTP maximizes loudness.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    SegmentedControl {
                        id: limControl
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        segmentWidth: 78
                        options: ["−1.0 dBTP", "−0.3 dBTP", "−0.1 dBTP"]
                        currentIndex: PlaybackController.limiterCeilingDb <= -0.6 ? 0
                            : PlaybackController.limiterCeilingDb <= -0.2 ? 1 : 2
                        onActivated: index => {
                            const vals = [-1.0, -0.3, -0.1];
                            PlaybackController.limiterCeilingDb = vals[index];
                        }
                    }
                }

                // Headphone crossfeed (bs2b)
                Rectangle {
                    width: parent.width
                    height: Math.max(cfText.implicitHeight, cfControl.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: cfText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: cfControl.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("Headphone crossfeed (bs2b)")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Blend opposite-channel low frequencies for natural speaker-like staging on headphones.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    SegmentedControl {
                        id: cfControl
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        segmentWidth: 74
                        options: [qsTr("Off"), qsTr("Default"), qsTr("Chu Moy"), qsTr("J. Meier")]
                        currentIndex: PlaybackController.crossfeedPreset === "default" ? 1
                            : PlaybackController.crossfeedPreset === "chumoy" ? 2
                            : PlaybackController.crossfeedPreset === "janmeier" ? 3 : 0
                        onActivated: index => PlaybackController.crossfeedPreset = index === 1 ? "default"
                            : index === 2 ? "chumoy"
                            : index === 3 ? "janmeier" : "off"
                    }
                }

                // Stereo channel balance
                Rectangle {
                    width: parent.width
                    height: balRow.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Item {
                        id: balRow
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.rightMargin: Theme.spacing.s16
                        implicitHeight: Math.max(balText.implicitHeight, balControls.implicitHeight)

                        Column {
                            id: balText
                            anchors.left: parent.left
                            anchors.right: balControls.left
                            anchors.rightMargin: Theme.spacing.s16
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: Theme.spacing.s2

                            Label {
                                width: parent.width
                                text: qsTr("Channel balance")
                                textStyle: Theme.typography.body
                            }
                            Label {
                                width: parent.width
                                wrapMode: Text.WordWrap
                                elide: Text.ElideNone
                                text: Math.abs(PlaybackController.balance) < 0.01
                                    ? qsTr("Centered · Bit-perfect bypass")
                                    : (PlaybackController.balance < 0
                                        ? qsTr("%1% Left").arg(Math.round(Math.abs(PlaybackController.balance) * 100))
                                        : qsTr("%1% Right").arg(Math.round(PlaybackController.balance * 100)))
                                textStyle: Theme.typography.callout
                                color: Theme.color.labelSecondary
                            }
                        }

                        Row {
                            id: balControls
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: Theme.spacing.s12

                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("L")
                                textStyle: Theme.typography.captionStrong
                                color: Theme.color.labelSecondary
                            }
                            Slider {
                                anchors.verticalCenter: parent.verticalCenter
                                width: 160
                                value: (PlaybackController.balance + 1.0) * 0.5
                                accessibleName: qsTr("Channel balance")
                                onMoved: v => PlaybackController.balance = v * 2.0 - 1.0
                                onCommitted: v => PlaybackController.balance = v * 2.0 - 1.0
                            }
                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("R")
                                textStyle: Theme.typography.captionStrong
                                color: Theme.color.labelSecondary
                            }
                            Button {
                                anchors.verticalCenter: parent.verticalCenter
                                visible: Math.abs(PlaybackController.balance) >= 0.01
                                variant: "plain"
                                text: qsTr("Center")
                                onClicked: PlaybackController.balance = 0.0
                            }
                        }
                    }
                }

                // Precision L/R Channel Trim (±3.0 dB in 0.1 dB steps; pure attenuation, zero clipping)
                Rectangle {
                    width: parent.width
                    height: trimRow.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Item {
                        id: trimRow
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.rightMargin: Theme.spacing.s16
                        implicitHeight: Math.max(trimText.implicitHeight, trimControls.implicitHeight)

                        Column {
                            id: trimText
                            anchors.left: parent.left
                            anchors.right: trimControls.left
                            anchors.rightMargin: Theme.spacing.s16
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: Theme.spacing.s2

                            Label {
                                width: parent.width
                                text: qsTr("Precision L/R trim (±3.0 dB)")
                                textStyle: Theme.typography.body
                            }
                            Label {
                                width: parent.width
                                wrapMode: Text.WordWrap
                                elide: Text.ElideNone
                                text: Math.abs(PlaybackController.channelTrimDb) < 0.05
                                    ? qsTr("0.0 dB · Calibrated driver / ear imbalance attenuation (bit-perfect bypass)")
                                    : (PlaybackController.channelTrimDb < 0
                                        ? qsTr("R −%1 dB (Left +%1 dB) · Pure attenuation, zero clipping")
                                            .arg(Math.abs(PlaybackController.channelTrimDb).toFixed(1))
                                        : qsTr("L −%1 dB (Right +%1 dB) · Pure attenuation, zero clipping")
                                            .arg(PlaybackController.channelTrimDb.toFixed(1)))
                                textStyle: Theme.typography.callout
                                color: Math.abs(PlaybackController.channelTrimDb) >= 0.05 ? Theme.color.accent : Theme.color.labelSecondary
                            }
                        }

                        Row {
                            id: trimControls
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: Theme.spacing.s8

                            Button {
                                anchors.verticalCenter: parent.verticalCenter
                                variant: "secondary"
                                text: "−0.1"
                                Accessible.name: qsTr("Nudge trim 0.1 dB toward Left")
                                onClicked: PlaybackController.channelTrimDb = PlaybackController.channelTrimDb - 0.1
                            }
                            Slider {
                                anchors.verticalCenter: parent.verticalCenter
                                width: 140
                                value: (PlaybackController.channelTrimDb + 3.0) / 6.0
                                accessibleName: qsTr("Precision L/R trim")
                                onMoved: v => PlaybackController.channelTrimDb = v * 6.0 - 3.0
                                onCommitted: v => PlaybackController.channelTrimDb = v * 6.0 - 3.0
                            }
                            Button {
                                anchors.verticalCenter: parent.verticalCenter
                                variant: "secondary"
                                text: "+0.1"
                                Accessible.name: qsTr("Nudge trim 0.1 dB toward Right")
                                onClicked: PlaybackController.channelTrimDb = PlaybackController.channelTrimDb + 0.1
                            }
                            Button {
                                anchors.verticalCenter: parent.verticalCenter
                                visible: Math.abs(PlaybackController.channelTrimDb) >= 0.05
                                variant: "plain"
                                text: qsTr("Reset")
                                onClicked: PlaybackController.channelTrimDb = 0.0
                            }
                        }
                    }
                }

                // Channel tools: Mono downmix & Swap L/R
                Rectangle {
                    width: parent.width
                    height: Math.max(monoText.implicitHeight, monoToggle.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: monoText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: monoToggle.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("Mono downmix")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Sums left and right channels equally to both ears (useful for single-earbud listening).")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    Toggle {
                        id: monoToggle
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        checked: PlaybackController.monoDownmix
                        accessibleName: qsTr("Mono downmix")
                        onToggled: checked => PlaybackController.monoDownmix = checked
                    }
                }

                Rectangle {
                    width: parent.width
                    height: Math.max(swapText.implicitHeight, swapToggle.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: swapText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: swapToggle.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("Swap left & right channels")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Reverses stereo left and right channels in 64-bit float.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    Toggle {
                        id: swapToggle
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        checked: PlaybackController.swapChannels
                        accessibleName: qsTr("Swap left and right channels")
                        onToggled: checked => PlaybackController.swapChannels = checked
                    }
                }

                // 64-bit Mid/Side Stereo Width (0%–200%) & Bass-Protected Vocal Remover (Karaoke)
                Rectangle {
                    width: parent.width
                    height: widthCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: widthCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.margins: Theme.spacing.s16
                        spacing: Theme.spacing.s8

                        Row {
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Label {
                                text: qsTr("Stereo width (Mid / Side)")
                                textStyle: Theme.typography.body
                            }
                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: {
                                    const pct = Math.round(PlaybackController.stereoWidth * 100);
                                    return pct === 100 ? qsTr("100% (Natural)") : (pct + "%");
                                }
                                textStyle: Theme.typography.captionStrong
                                color: Math.abs(PlaybackController.stereoWidth - 1.0) >= 0.01
                                       ? Theme.color.accent
                                       : Theme.color.labelSecondary
                            }
                        }

                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Adjusts stereo soundstage width in 64-bit Mid/Side float (0% mono, 100% bit-perfect bypass, up to 200% wide).")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }

                        Row {
                            spacing: Theme.spacing.s8
                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("0%")
                                textStyle: Theme.typography.captionStrong
                                color: Theme.color.labelSecondary
                            }
                            Slider {
                                anchors.verticalCenter: parent.verticalCenter
                                width: 180
                                value: PlaybackController.stereoWidth * 0.5
                                accessibleName: qsTr("Stereo width")
                                onMoved: v => PlaybackController.stereoWidth = v * 2.0
                                onCommitted: v => PlaybackController.stereoWidth = v * 2.0
                            }
                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("200%")
                                textStyle: Theme.typography.captionStrong
                                color: Theme.color.labelSecondary
                            }
                            Button {
                                anchors.verticalCenter: parent.verticalCenter
                                visible: Math.abs(PlaybackController.stereoWidth - 1.0) >= 0.01
                                variant: "plain"
                                text: qsTr("Reset")
                                onClicked: PlaybackController.stereoWidth = 1.0
                            }
                        }
                    }
                }

                Rectangle {
                    width: parent.width
                    height: karaokeCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: karaokeCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.margins: Theme.spacing.s16
                        spacing: Theme.spacing.s12

                        Item {
                            width: parent.width
                            height: Math.max(karaokeText.implicitHeight, karaokeToggle.implicitHeight)

                            Column {
                                id: karaokeText
                                anchors.left: parent.left
                                anchors.right: karaokeToggle.left
                                anchors.rightMargin: Theme.spacing.s16
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s2

                                Label {
                                    width: parent.width
                                    text: qsTr("Vocal remover (Karaoke mode)")
                                    textStyle: Theme.typography.body
                                }
                                Label {
                                    width: parent.width
                                    wrapMode: Text.WordWrap
                                    elide: Text.ElideNone
                                    text: qsTr("Suppresses center-panned vocals above 140 Hz in 64-bit Mid/Side while preserving sub-bass and kick drum punch.")
                                    textStyle: Theme.typography.callout
                                    color: Theme.color.labelSecondary
                                }
                            }

                            Toggle {
                                id: karaokeToggle
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                checked: PlaybackController.vocalRemover
                                accessibleName: qsTr("Vocal remover (Karaoke mode)")
                                onToggled: checked => PlaybackController.vocalRemover = checked
                            }
                        }

                        Item {
                            width: parent.width
                            height: 28

                            Label {
                                id: vocalLevelCaption
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Vocal Level")
                                textStyle: Theme.typography.callout
                                color: Theme.color.labelSecondary
                            }

                            Label {
                                id: vocalLevelValue
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                width: 72
                                horizontalAlignment: Text.AlignRight
                                tabularNumbers: true
                                textStyle: Theme.typography.captionStrong
                                color: PlaybackController.vocalReduction > 0.01 ? Theme.color.accent : Theme.color.labelSecondary
                                text: PlaybackController.vocalReduction <= 0.01
                                    ? qsTr("100%")
                                    : (PlaybackController.vocalReduction >= 0.99
                                        ? qsTr("Instrumental")
                                        : qsTr("%1%").arg(Math.round((1.0 - PlaybackController.vocalReduction) * 100)))
                            }

                            Slider {
                                anchors.left: vocalLevelCaption.right
                                anchors.leftMargin: Theme.spacing.s16
                                anchors.right: vocalLevelValue.left
                                anchors.rightMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                value: 1.0 - PlaybackController.vocalReduction
                                accessibleName: qsTr("Vocal Level")
                                onMoved: v => PlaybackController.vocalReduction = 1.0 - v
                            }
                        }
                    }
                }

                // 64-bit Stereo-Linked Soft-Knee Night Mode Dynamic Range Compressor (Opus Exclusive)
                Rectangle {
                    width: parent.width
                    height: Math.max(nightDynText.implicitHeight, nightDynControl.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: nightDynText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: nightDynControl.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("Night Mode dynamics (Soft-Knee Compressor)")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Gently lifts quiet orchestral details and tames sudden loud peaks in 64-bit stereo-linked float for low-volume listening.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    SegmentedControl {
                        id: nightDynControl
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        segmentWidth: 72
                        options: [qsTr("Off"), qsTr("Gentle"), qsTr("Night")]
                        currentIndex: PlaybackController.nightDynamics === "gentle" ? 1
                                    : PlaybackController.nightDynamics === "night" ? 2 : 0
                        onActivated: index => {
                            const modes = ["off", "gentle", "night"];
                            PlaybackController.nightDynamics = modes[index];
                        }
                    }
                }

                // 64-bit Class-A Triode Analog Tube Warmth / Even-Harmonic Exciter (Opus Exclusive)
                Rectangle {
                    width: parent.width
                    height: tubeCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: tubeCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.margins: Theme.spacing.s16
                        spacing: Theme.spacing.s8

                        Row {
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Label {
                                text: qsTr("Analog tube warmth (Class-A Triode)")
                                textStyle: Theme.typography.body
                            }
                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: {
                                    const pct = Math.round(PlaybackController.tubeWarmth * 100);
                                    return pct === 0 ? qsTr("Off (Bit-perfect)") : (pct + "%");
                                }
                                textStyle: Theme.typography.captionStrong
                                color: PlaybackController.tubeWarmth >= 0.01
                                       ? Theme.color.accent
                                       : Theme.color.labelSecondary
                            }
                        }

                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Adds subtle unity-gain 2nd-order even harmonics with a 10 Hz DC blocker in 64-bit float for musical analog warmth.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }

                        Row {
                            spacing: Theme.spacing.s8
                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Off")
                                textStyle: Theme.typography.captionStrong
                                color: Theme.color.labelSecondary
                            }
                            Slider {
                                anchors.verticalCenter: parent.verticalCenter
                                width: 180
                                value: PlaybackController.tubeWarmth
                                accessibleName: qsTr("Analog tube warmth")
                                onMoved: v => PlaybackController.tubeWarmth = v
                                onCommitted: v => PlaybackController.tubeWarmth = v
                            }
                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("100%")
                                textStyle: Theme.typography.captionStrong
                                color: Theme.color.labelSecondary
                            }
                            Button {
                                anchors.verticalCenter: parent.verticalCenter
                                visible: PlaybackController.tubeWarmth >= 0.01
                                variant: "plain"
                                text: qsTr("Reset")
                                onClicked: PlaybackController.tubeWarmth = 0.0
                            }
                        }
                    }
                }

                // Mastering-Console Monitor Matrix (Polarity 180°, Mid Solo, Side Solo, L/R Solo)
                Rectangle {
                    width: parent.width
                    height: monCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: monCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.margins: Theme.spacing.s16
                        spacing: Theme.spacing.s8

                        Label {
                            width: parent.width
                            text: qsTr("Mastering monitor matrix")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Inspect absolute polarity (180°), centered Mid, stereo Side difference, or solo Left / Right channels. Resets to Stereo on restart.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                        SegmentedControl {
                            width: Math.min(parent.width, 460)
                            segmentWidth: Math.floor((Math.min(parent.width, 460) - 4) / 6)
                            options: [qsTr("Stereo"), "180°", qsTr("Mid"), qsTr("Side"), "L", "R"]
                            currentIndex: {
                                const m = PlaybackController.monitorMode;
                                return m === "invert" ? 1 : m === "mid" ? 2 : m === "side" ? 3 : m === "left" ? 4 : m === "right" ? 5 : 0;
                            }
                            onActivated: index => {
                                const modes = ["stereo", "invert", "mid", "side", "left", "right"];
                                PlaybackController.monitorMode = modes[index];
                            }
                        }
                    }
                }

                // 64-bit Sub-Bass Mono Maker (Opus Exclusive)
                Rectangle {
                    width: parent.width
                    height: monoBassCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: monoBassCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.margins: Theme.spacing.s16
                        spacing: Theme.spacing.s8

                        Label {
                            width: parent.width
                            text: qsTr("Sub-bass mono maker")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("High-passes stereo Side below the cutoff so sub-bass stays centered and phase-tight on headphones and subwoofers.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                        SegmentedControl {
                            width: Math.min(parent.width, 380)
                            segmentWidth: Math.floor((Math.min(parent.width, 380) - 4) / 4)
                            options: [qsTr("Off"), "80 Hz", "120 Hz", "160 Hz"]
                            currentIndex: {
                                const hz = PlaybackController.monoBassHz;
                                return hz === 80 ? 1 : hz === 120 ? 2 : hz === 160 ? 3 : 0;
                            }
                            onActivated: index => {
                                const freqs = [0, 80, 120, 160];
                                PlaybackController.monoBassHz = freqs[index];
                            }
                        }
                    }
                }

                // 64-bit Stereo L/R Sub-Millisecond Time Alignment (Opus Exclusive)
                Rectangle {
                    width: parent.width
                    height: delayCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: delayCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.margins: Theme.spacing.s16
                        spacing: Theme.spacing.s8

                        Row {
                            width: parent.width
                            spacing: Theme.spacing.s12

                            Label {
                                text: qsTr("Speaker time alignment (L / R delay)")
                                textStyle: Theme.typography.body
                            }
                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: {
                                    const ms = PlaybackController.channelDelayMs;
                                    if (Math.abs(ms) < 0.01)
                                        return qsTr("0.00 ms (Bit-perfect bypass)");
                                    const cm = (Math.abs(ms) * 34.3).toFixed(1);
                                    return ms > 0
                                        ? qsTr("Delay R +%1 ms (≈ %2 cm)").arg(ms.toFixed(2)).arg(cm)
                                        : qsTr("Delay L +%1 ms (≈ %2 cm)").arg(Math.abs(ms).toFixed(2)).arg(cm);
                                }
                                textStyle: Theme.typography.caption
                                tabularNumbers: true
                                color: Math.abs(PlaybackController.channelDelayMs) > 0.01 ? Theme.color.accent : Theme.color.labelSecondary
                            }
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("64-bit cubic fractional delay (±2.00 ms) to align asymmetric desk speakers or near-field monitors so center vocals lock in phase.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                        Row {
                            width: parent.width
                            spacing: Theme.spacing.s12

                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: "L +2 ms"
                                textStyle: Theme.typography.caption
                                color: Theme.color.labelTertiary
                            }
                            Slider {
                                anchors.verticalCenter: parent.verticalCenter
                                width: Math.min(280, parent.width - 130)
                                value: (PlaybackController.channelDelayMs + 2.0) / 4.0
                                accessibleName: qsTr("Speaker time alignment")
                                onMoved: v => PlaybackController.channelDelayMs = v * 4.0 - 2.0
                                onCommitted: v => PlaybackController.channelDelayMs = v * 4.0 - 2.0
                            }
                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: "R +2 ms"
                                textStyle: Theme.typography.caption
                                color: Theme.color.labelTertiary
                            }
                        }
                    }
                }

                // 64-bit ISO 226 Fletcher-Munson Equal-Loudness Compensation (Opus Exclusive)
                Rectangle {
                    width: parent.width
                    height: Math.max(lcText.implicitHeight, lcToggle.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: lcText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: lcToggle.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Row {
                            spacing: Theme.spacing.s8

                            Label {
                                text: qsTr("ISO 226 equal-loudness compensation")
                                textStyle: Theme.typography.body
                            }
                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                visible: PlaybackController.loudnessCompensation
                                text: {
                                    const atten = Math.max(0.0, (1.0 - PlaybackController.volume) * 50.0);
                                    return atten <= 0.1
                                        ? qsTr("100% vol · Bit-perfect bypass")
                                        : qsTr("−%1 dB · Active").arg(atten.toFixed(1));
                                }
                                textStyle: Theme.typography.caption
                                tabularNumbers: true
                                color: (1.0 - PlaybackController.volume) * 50.0 > 0.1 ? Theme.color.accent : Theme.color.labelSecondary
                            }
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Dynamically restores Fletcher-Munson bass and treble fullness at low listening volumes, and automatically bypasses bit-perfect at 100% volume.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    Toggle {
                        id: lcToggle
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        checked: PlaybackController.loudnessCompensation
                        accessibleName: qsTr("ISO 226 equal-loudness compensation")
                        onToggled: v => PlaybackController.loudnessCompensation = v
                    }
                }

                // 64-bit Auto Silence Trimmer / Dead-Air Skipper (Opus Exclusive)
                Rectangle {
                    width: parent.width
                    height: Math.max(silText.implicitHeight, silSeg.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: silText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: silSeg.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("Auto silence trimmer")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Skips dead air below −55 dBFS with a 5 ms click-free micro-fade: track intro/outro only, or all pauses over 0.5 s.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    SegmentedControl {
                        id: silSeg
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        width: 246
                        segmentWidth: 80
                        options: [qsTr("Off"), qsTr("Edges"), qsTr("All")]
                        currentIndex: PlaybackController.silenceSkipMode === "edges" ? 1
                            : PlaybackController.silenceSkipMode === "all" ? 2 : 0
                        onActivated: index => {
                            const modes = ["off", "edges", "all"];
                            PlaybackController.silenceSkipMode = modes[index];
                        }
                    }
                }

                // 64-bit Subsonic 20 Hz Rumble / DC Offset Filter (Opus Exclusive)
                Rectangle {
                    width: parent.width
                    height: Math.max(subText.implicitHeight, subToggle.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: subText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: subToggle.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("Subsonic rumble & DC filter (20 Hz)")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("64-bit 2nd-order Butterworth 20 Hz high-pass removes DC offset and inaudible sub-20 Hz rumble to protect woofer & headphone headroom.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    Toggle {
                        id: subToggle
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        checked: PlaybackController.subsonicFilter
                        accessibleName: qsTr("Subsonic rumble & DC filter (20 Hz)")
                        onToggled: v => PlaybackController.subsonicFilter = v
                    }
                }

                // 64-bit IEC 60908 Red Book CD 50/15 µs De-Emphasis filter (Opus Exclusive)
                Rectangle {
                    width: parent.width
                    height: Math.max(deEmphText.implicitHeight, deEmphToggle.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: deEmphText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: deEmphToggle.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("Red Book CD De-Emphasis (50/15 µs)")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Applies an exact 64-bit IEC 60908 50/15 µs shelving curve (−10.5 dB treble) to restore vintage 1980s pre-emphasized CD rips. Bit-perfect bypass when off.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    Toggle {
                        id: deEmphToggle
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        checked: PlaybackController.cdDeEmphasis
                        accessibleName: qsTr("Red Book CD De-Emphasis (50/15 µs)")
                        onToggled: v => PlaybackController.cdDeEmphasis = v
                    }
                }

                // 64-bit Quad-style Single-Knob Audiophile Tilt EQ (Opus Exclusive)
                Rectangle {
                    id: tiltEqCard
                    width: parent.width
                    height: tiltCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: tiltCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.margins: Theme.spacing.s16
                        spacing: Theme.spacing.s8

                        Item {
                            width: parent.width
                            height: Math.max(tiltTitleRow.implicitHeight, tiltResetBtn.implicitHeight)

                            Row {
                                id: tiltTitleRow
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s12

                                Label {
                                    text: qsTr("Audiophile Tilt EQ (1 kHz pivot)")
                                    textStyle: Theme.typography.body
                                }
                                Label {
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: {
                                        const db = PlaybackController.tiltDb;
                                        if (Math.abs(db) < 0.05)
                                            return qsTr("0.0 dB (Bit-perfect bypass)");
                                        return db > 0
                                            ? qsTr("+%1 dB (Brighter)").arg(db.toFixed(1))
                                            : qsTr("−%1 dB (Warmer)").arg(Math.abs(db).toFixed(1));
                                    }
                                    textStyle: Theme.typography.caption
                                    tabularNumbers: true
                                    color: Math.abs(PlaybackController.tiltDb) >= 0.05 ? Theme.color.accent : Theme.color.labelSecondary
                                }
                            }

                            Button {
                                id: tiltResetBtn
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                visible: Math.abs(PlaybackController.tiltDb) >= 0.05
                                variant: "plain"
                                text: qsTr("Flat")
                                onClicked: PlaybackController.tiltDb = 0.0
                            }
                        }

                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Single-knob 64-bit Quad-style complementary shelf tilt (−6 to +6 dB). Dial left for richer warmth on bright masters, or right for crisp air on dark headphones without shifting 1 kHz loudness.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }

                        Row {
                            width: parent.width
                            spacing: Theme.spacing.s12

                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Warm −6 dB")
                                textStyle: Theme.typography.caption
                                color: Theme.color.labelTertiary
                            }
                            Slider {
                                anchors.verticalCenter: parent.verticalCenter
                                width: Math.min(280, parent.width - 170)
                                value: (PlaybackController.tiltDb + 6.0) / 12.0
                                accessibleName: qsTr("Audiophile Tilt EQ")
                                onMoved: v => PlaybackController.tiltDb = v * 12.0 - 6.0
                                onCommitted: v => PlaybackController.tiltDb = v * 12.0 - 6.0
                            }
                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Bright +6 dB")
                                textStyle: Theme.typography.caption
                                color: Theme.color.labelTertiary
                            }
                        }
                    }
                }

                // Audiophile double-blind ABX listening test (FEATURE_MATRIX §12)
                Rectangle {
                    width: parent.width
                    height: Math.max(abxText.implicitHeight, abxBtn.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: abxText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: abxBtn.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("ABX blind listening test")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Double-blind live comparison of stretch engines, DSP chains, dither, or upsampling with exact binomial p-value.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    Button {
                        id: abxBtn
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        variant: "secondary"
                        text: qsTr("Launch ABX")
                        onClicked: page.openAbxRequested()
                    }
                }
            }

            // Appearance
            Column {
                id: sectionAppearance
                width: parent.width
                spacing: Theme.spacing.s12

                Label {
                    text: qsTr("Appearance")
                    textStyle: Theme.typography.title2
                }

                Rectangle {
                    width: parent.width
                    height: Math.max(appearanceText.implicitHeight, appearanceControl.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: appearanceText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: appearanceControl.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("Theme")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Follow Windows, or stay in light or dark mode.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    SegmentedControl {
                        id: appearanceControl
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        options: [qsTr("System"), qsTr("Light"), qsTr("Dark")]
                        currentIndex: ["system", "light", "dark"].indexOf(AppSettings.theme)
                        onActivated: index => AppSettings.theme = ["system", "light", "dark"][index]
                    }
                }

                Rectangle {
                    width: parent.width
                    height: Math.max(accentText.implicitHeight, accentRow.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: accentText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: accentRow.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("Accent color")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Pick a global accent tint, or follow each song's cover art dynamically.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    Row {
                        id: accentRow
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s8

                        Repeater {
                            model: [
                                { id: "crimson", label: qsTr("Crimson") },
                                { id: "ocean", label: qsTr("Ocean") },
                                { id: "violet", label: qsTr("Violet") },
                                { id: "emerald", label: qsTr("Emerald") },
                                { id: "amber", label: qsTr("Amber") },
                                { id: "graphite", label: qsTr("Graphite") }
                            ]

                            delegate: Item {
                                id: swatchItem
                                required property var modelData
                                readonly property bool active: AppSettings.accentTheme === String(swatchItem.modelData.id)

                                anchors.verticalCenter: parent.verticalCenter
                                width: 26
                                height: 26

                                Rectangle {
                                    anchors.fill: parent
                                    radius: 13
                                    color: "transparent"
                                    border.width: swatchItem.active ? 2 : 0
                                    border.color: Theme.color.labelPrimary
                                }

                                Rectangle {
                                    anchors.centerIn: parent
                                    width: 18
                                    height: 18
                                    radius: 9
                                    color: Theme.accentSwatchColor(String(swatchItem.modelData.id))
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: AppSettings.accentTheme = String(swatchItem.modelData.id)
                                }
                            }
                        }

                        Button {
                            anchors.verticalCenter: parent.verticalCenter
                            variant: AppSettings.accentTheme === "cover" ? "primary" : "secondary"
                            text: qsTr("Cover Art")
                            onClicked: AppSettings.accentTheme = "cover"
                        }
                    }
                }

                Rectangle {
                    id: backdropCard
                    width: parent.width
                    height: backdropCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Loader {
                        id: backdropDialogLoader
                    }

                    Column {
                        id: backdropCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: Theme.spacing.s16
                        spacing: Theme.spacing.s12

                        Item {
                            width: parent.width
                            height: Math.max(backdropText.implicitHeight, backdropBtns.implicitHeight)

                            Column {
                                id: backdropText
                                anchors.left: parent.left
                                anchors.right: backdropBtns.left
                                anchors.rightMargin: Theme.spacing.s16
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s2

                                Label {
                                    width: parent.width
                                    text: qsTr("Custom background image")
                                    textStyle: Theme.typography.body
                                }
                                Label {
                                    width: parent.width
                                    wrapMode: Text.WordWrap
                                    elide: Text.ElideNone
                                    text: AppSettings.customBackdropPath !== ""
                                        ? AppSettings.customBackdropPath
                                        : qsTr("Overlay a subtle read-only local wallpaper behind the library pages.")
                                    textStyle: Theme.typography.callout
                                    color: Theme.color.labelSecondary
                                }
                            }

                            Row {
                                id: backdropBtns
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s8

                                Button {
                                    variant: "secondary"
                                    text: qsTr("Choose…")
                                    onClicked: {
                                        backdropDialogLoader.setSource("");
                                        backdropDialogLoader.setSource("BackdropFileDialog.qml");
                                    }
                                }

                                Button {
                                    visible: AppSettings.customBackdropPath !== ""
                                    variant: "plain"
                                    text: qsTr("Clear")
                                    onClicked: AppSettings.clearCustomBackdrop()
                                }
                            }
                        }

                        Item {
                            visible: AppSettings.customBackdropPath !== ""
                            width: parent.width
                            height: 24

                            Label {
                                id: opLbl
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Opacity")
                                textStyle: Theme.typography.captionStrong
                                color: Theme.color.labelSecondary
                            }

                            Slider {
                                anchors.left: opLbl.right
                                anchors.leftMargin: Theme.spacing.s12
                                anchors.right: opVal.left
                                anchors.rightMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                value: (AppSettings.customBackdropOpacity - 0.05) / 0.50
                                fillColor: Theme.color.accent
                                accessibleName: qsTr("Background image opacity")
                                onMoved: v => AppSettings.customBackdropOpacity = 0.05 + v * 0.50
                                onCommitted: v => AppSettings.customBackdropOpacity = 0.05 + v * 0.50
                            }

                            Label {
                                id: opVal
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                width: 44
                                horizontalAlignment: Text.AlignRight
                                text: Math.round(AppSettings.customBackdropOpacity * 100) + "%"
                                textStyle: Theme.typography.caption
                                tabularNumbers: true
                                color: Theme.color.labelSecondary
                            }
                        }
                    }
                }

                // Custom JSON theme file import / export (FEATURE_MATRIX §9)
                Rectangle {
                    width: parent.width
                    height: Math.max(customThemeText.implicitHeight, customThemeActions.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Loader {
                        id: themeDialogLoader
                    }

                    Column {
                        id: customThemeText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: customThemeActions.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("Custom theme file (JSON)")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: AppSettings.customThemeName !== ""
                                ? qsTr("Active: %1").arg(AppSettings.customThemeName)
                                : qsTr("Import a .json palette to override accent and surface colors, or export your current theme.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    Row {
                        id: customThemeActions
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s8

                        Button {
                            variant: "secondary"
                            text: qsTr("Import…")
                            onClicked: {
                                themeDialogLoader.setSource("");
                                themeDialogLoader.setSource("ThemeFileDialog.qml", { saveMode: false });
                            }
                        }

                        Button {
                            variant: "secondary"
                            text: qsTr("Export…")
                            onClicked: {
                                themeDialogLoader.setSource("");
                                themeDialogLoader.setSource("ThemeFileDialog.qml", { saveMode: true });
                            }
                        }

                        Button {
                            visible: AppSettings.customThemeName !== ""
                            variant: "plain"
                            text: qsTr("Reset")
                            onClicked: AppSettings.clearCustomTheme()
                        }
                    }
                }

                Rectangle {
                    width: parent.width
                    height: Math.max(videoOptText.implicitHeight, videoOptToggle.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: videoOptText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: videoOptToggle.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("Beatmap background video")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Play synchronized osu! beatmap videos behind Now Playing when available.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    Toggle {
                        id: videoOptToggle
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        checked: PlaybackController.videoBackdropEnabled
                        accessibleName: qsTr("Beatmap background video")
                        onToggled: checked => PlaybackController.videoBackdropEnabled = checked
                    }
                }

                Rectangle {
                    width: parent.width
                    height: Math.max(sbOptText.implicitHeight, sbOptToggle.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: sbOptText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: sbOptToggle.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("Beatmap storyboard")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Render osu! .osb and embedded storyboards behind Now Playing when available.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    Toggle {
                        id: sbOptToggle
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        checked: PlaybackController.storyboardEnabled
                        accessibleName: qsTr("Beatmap storyboard")
                        onToggled: checked => PlaybackController.storyboardEnabled = checked
                    }
                }

                // Beatmap hitsounds card: enable, volume, and beatmap custom sample priority
                Rectangle {
                    width: parent.width
                    height: hsCardCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: hsCardCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.rightMargin: Theme.spacing.s16
                        spacing: Theme.spacing.s12

                        Item {
                            width: parent.width
                            height: Math.max(hsEnableText.implicitHeight, hsEnableToggle.implicitHeight)

                            Column {
                                id: hsEnableText
                                anchors.left: parent.left
                                anchors.right: hsEnableToggle.left
                                anchors.rightMargin: Theme.spacing.s16
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s2

                                Label {
                                    width: parent.width
                                    text: qsTr("Beatmap hitsounds")
                                    textStyle: Theme.typography.body
                                }
                                Label {
                                    width: parent.width
                                    wrapMode: Text.WordWrap
                                    elide: Text.ElideNone
                                    text: qsTr("Play synchronized osu! beatmap hitsounds alongside the music (stays locked across seeks and speed changes).")
                                    textStyle: Theme.typography.callout
                                    color: Theme.color.labelSecondary
                                }
                            }

                            Toggle {
                                id: hsEnableToggle
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                checked: PlaybackController.hitsoundEnabled
                                accessibleName: qsTr("Beatmap hitsounds")
                                onToggled: checked => PlaybackController.hitsoundEnabled = checked
                            }
                        }

                        Rectangle {
                            width: parent.width
                            height: 1
                            color: Theme.color.separator
                        }

                        Item {
                            width: parent.width
                            height: Math.max(hsVolLabel.implicitHeight, hsVolSlider.implicitHeight)

                            Label {
                                id: hsVolLabel
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Hitsound volume")
                                textStyle: Theme.typography.body
                            }

                            Row {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s12

                                Slider {
                                    id: hsVolSlider
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 160
                                    value: Math.max(0, Math.min(1, (PlaybackController.hitsoundGain - 0.05) / 0.95))
                                    stepSize: 0.05
                                    accessibleName: qsTr("Hitsound volume")
                                    fillColor: Theme.color.accent
                                    onMoved: v => PlaybackController.hitsoundGain = 0.05 + v * 0.95
                                }

                                Label {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 40
                                    horizontalAlignment: Text.AlignRight
                                    text: Math.round(PlaybackController.hitsoundGain * 100) + "%"
                                    textStyle: Theme.typography.captionStrong
                                    tabularNumbers: true
                                    color: Theme.color.labelSecondary
                                }
                            }
                        }

                        Rectangle {
                            width: parent.width
                            height: 1
                            color: Theme.color.separator
                        }

                        Item {
                            width: parent.width
                            height: Math.max(hsCustomText.implicitHeight, hsCustomToggle.implicitHeight)

                            Column {
                                id: hsCustomText
                                anchors.left: parent.left
                                anchors.right: hsCustomToggle.left
                                anchors.rightMargin: Theme.spacing.s16
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s2

                                Label {
                                    width: parent.width
                                    text: qsTr("Prefer beatmap custom hitsounds")
                                    textStyle: Theme.typography.body
                                }
                                Label {
                                    width: parent.width
                                    wrapMode: Text.WordWrap
                                    elide: Text.ElideNone
                                    text: qsTr("Prioritize audio samples bundled in the beatmap folder, falling back to the built-in synth for missing sounds.")
                                    textStyle: Theme.typography.callout
                                    color: Theme.color.labelSecondary
                                }
                            }

                            Toggle {
                                id: hsCustomToggle
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                checked: PlaybackController.hitsoundUseBeatmapSamples
                                accessibleName: qsTr("Prefer beatmap custom hitsounds")
                                onToggled: checked => PlaybackController.hitsoundUseBeatmapSamples = checked
                            }
                        }
                    }
                }

                Rectangle {
                    width: parent.width
                    height: Math.max(deskLyricText.implicitHeight, deskLyricToggle.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: deskLyricText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: deskLyricToggle.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("Desktop floating lyrics")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Show a frameless always-on-top lyrics bar over other windows (Ctrl+Shift+L).")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    Toggle {
                        id: deskLyricToggle
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        checked: AppSettings.desktopLyricsOpen
                        accessibleName: qsTr("Desktop floating lyrics")
                        onToggled: checked => AppSettings.desktopLyricsOpen = checked
                    }
                }

                Rectangle {
                    width: parent.width
                    height: Math.max(compactText.implicitHeight, compactToggle.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: compactText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: compactToggle.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("Compact song list")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Use tighter 40 px rows to display more tracks on screen at once.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    Toggle {
                        id: compactToggle
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        checked: AppSettings.compactList
                        accessibleName: qsTr("Compact song list")
                        onToggled: checked => AppSettings.compactList = checked
                    }
                }

                Rectangle {
                    width: parent.width
                    height: closeBehaviorCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: closeBehaviorCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.rightMargin: Theme.spacing.s16
                        spacing: Theme.spacing.s12

                        Column {
                            id: trayText
                            width: parent.width
                            spacing: Theme.spacing.s2

                            Label {
                                width: parent.width
                                text: qsTr("When closing main window")
                                textStyle: Theme.typography.body
                            }
                            Label {
                                width: parent.width
                                wrapMode: Text.WordWrap
                                elide: Text.ElideNone
                                text: qsTr("Choose whether closing the window asks every time, minimizes to the system tray, or quits Opus.")
                                textStyle: Theme.typography.callout
                                color: Theme.color.labelSecondary
                            }
                        }

                        SegmentedControl {
                            id: closeBehaviorControl
                            segmentWidth: 120
                            options: [qsTr("Ask every time"), qsTr("Minimize to tray"), qsTr("Quit")]
                            currentIndex: AppSettings.askOnClose ? 0 : (AppSettings.closeToTray ? 1 : 2)
                            onActivated: index => {
                                if (index === 0) {
                                    AppSettings.askOnClose = true;
                                } else if (index === 1) {
                                    AppSettings.closeToTray = true;
                                    AppSettings.askOnClose = false;
                                } else {
                                    AppSettings.closeToTray = false;
                                    AppSettings.askOnClose = false;
                                }
                            }
                        }
                    }
                }

                Rectangle {
                    width: parent.width
                    height: Math.max(hotkeyText.implicitHeight, hotkeyToggle.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: hotkeyText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: hotkeyToggle.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("Global media hotkeys")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Control playback from any app or full-screen game: Ctrl+Alt+Space (Play/Pause), ←/→ (Track), ↑/↓ (Volume), L (Desktop Lyrics).")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    Toggle {
                        id: hotkeyToggle
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        checked: AppSettings.globalHotkeys
                        accessibleName: qsTr("Global media hotkeys")
                        onToggled: checked => AppSettings.globalHotkeys = checked
                    }
                }

                Rectangle {
                    width: parent.width
                    height: Math.max(60, gamepadCol.implicitHeight + 2 * Theme.spacing.s12)
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: gamepadCol
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: gamepadToggle.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("Gamepad controls (XInput)")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("A / Start: Play · LB / RB: Prev / Next · D-Pad: Volume & Seek · X: Mute · Y: Now Playing")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelSecondary
                        }
                    }

                    Toggle {
                        id: gamepadToggle
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        checked: AppSettings.gamepadControl
                        accessibleName: qsTr("Gamepad controls")
                        onToggled: checked => AppSettings.gamepadControl = checked
                    }
                }

                Rectangle {
                    id: obsOverlayCard
                    property bool copied: false
                    property bool remoteCopied: false
                    width: parent.width
                    height: obsCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Timer {
                        id: obsCopyReset
                        interval: 1600
                        onTriggered: {
                            obsOverlayCard.copied = false;
                            obsOverlayCard.remoteCopied = false;
                        }
                    }

                    Column {
                        id: obsCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: Theme.spacing.s16
                        spacing: Theme.spacing.s12

                        Item {
                            id: sectionNetwork
                            width: parent.width
                            height: Math.max(obsText.implicitHeight, obsControls.implicitHeight)

                            Column {
                                id: obsText
                                anchors.left: parent.left
                                anchors.right: obsControls.left
                                anchors.rightMargin: Theme.spacing.s16
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s2

                                Label {
                                    width: parent.width
                                    text: qsTr("OBS browser source overlay")
                                    textStyle: Theme.typography.body
                                }
                                Label {
                                    width: parent.width
                                    wrapMode: Text.WordWrap
                                    elide: Text.ElideNone
                                    text: qsTr("Localhost-only transparent widget (%1) showing live cover art, track info, and synced lyrics for OBS Studio.")
                                        .arg("http://127.0.0.1:" + AppSettings.obsOverlayPort + "/")
                                    textStyle: Theme.typography.callout
                                    color: Theme.color.labelSecondary
                                }
                            }

                            Row {
                                id: obsControls
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s12

                                Button {
                                    anchors.verticalCenter: parent.verticalCenter
                                    variant: "secondary"
                                    enabled: AppSettings.obsOverlayEnabled
                                    text: obsOverlayCard.copied ? qsTr("Copied") : qsTr("Copy URL")
                                    onClicked: {
                                        AppSettings.copyToClipboard("http://127.0.0.1:" + AppSettings.obsOverlayPort + "/");
                                        obsOverlayCard.copied = true;
                                        obsCopyReset.restart();
                                    }
                                }

                                Toggle {
                                    anchors.verticalCenter: parent.verticalCenter
                                    checked: AppSettings.obsOverlayEnabled
                                    accessibleName: qsTr("OBS browser source overlay")
                                    onToggled: checked => AppSettings.obsOverlayEnabled = checked
                                }
                            }
                        }

                        Rectangle {
                            visible: AppSettings.obsOverlayEnabled
                            width: parent.width
                            height: 1
                            color: Theme.color.separator
                        }

                        Item {
                            visible: AppSettings.obsOverlayEnabled
                            width: parent.width
                            height: Math.max(lanText.implicitHeight, lanControls.implicitHeight)

                            Column {
                                id: lanText
                                anchors.left: parent.left
                                anchors.right: lanControls.left
                                anchors.rightMargin: Theme.spacing.s16
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s2

                                Label {
                                    width: parent.width
                                    text: qsTr("LAN mobile web remote")
                                    textStyle: Theme.typography.body
                                }
                                Label {
                                    width: parent.width
                                    wrapMode: Text.WordWrap
                                    elide: Text.ElideNone
                                    text: AppSettings.obsOverlayLan
                                        ? qsTr("PIN %1 · Open http://%2:%3/remote on any phone on your Wi-Fi.")
                                            .arg(AppSettings.remotePin)
                                            .arg(AppSettings.lanIpAddress())
                                            .arg(AppSettings.obsOverlayPort)
                                        : qsTr("Control Opus from your phone's browser over local Wi-Fi (protected by a 6-digit PIN).")
                                    textStyle: Theme.typography.callout
                                    color: Theme.color.labelSecondary
                                }
                            }

                            Row {
                                id: lanControls
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s12

                                Button {
                                    anchors.verticalCenter: parent.verticalCenter
                                    variant: "secondary"
                                    enabled: AppSettings.obsOverlayLan
                                    text: obsOverlayCard.remoteCopied ? qsTr("Copied") : qsTr("Copy Remote")
                                    onClicked: {
                                        const url = "http://" + AppSettings.lanIpAddress() + ":"
                                            + AppSettings.obsOverlayPort + "/remote?pin=" + AppSettings.remotePin;
                                        AppSettings.copyToClipboard(url);
                                        obsOverlayCard.remoteCopied = true;
                                        obsCopyReset.restart();
                                    }
                                }

                                Toggle {
                                    anchors.verticalCenter: parent.verticalCenter
                                    checked: AppSettings.obsOverlayLan
                                    accessibleName: qsTr("LAN mobile web remote")
                                    onToggled: checked => AppSettings.obsOverlayLan = checked
                                }
                            }
                        }
                    }
                }

                Rectangle {
                    id: scrobbleCard
                    property bool showToken: false
                    width: parent.width
                    height: scrobbleCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: scrobbleCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.rightMargin: Theme.spacing.s16
                        spacing: Theme.spacing.s12

                        Item {
                            width: parent.width
                            height: Math.max(lbText.implicitHeight, lbToggle.implicitHeight)

                            Column {
                                id: lbText
                                anchors.left: parent.left
                                anchors.right: lbToggle.left
                                anchors.rightMargin: Theme.spacing.s16
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s2

                                Label {
                                    width: parent.width
                                    text: qsTr("ListenBrainz / Maloja scrobbling")
                                    textStyle: Theme.typography.body
                                }
                                Label {
                                    width: parent.width
                                    wrapMode: Text.WordWrap
                                    elide: Text.ElideNone
                                    text: qsTr("Submit playing-now and completed listens (with offline retry queue). Off by default.")
                                    textStyle: Theme.typography.callout
                                    color: Theme.color.labelSecondary
                                }
                            }

                            Toggle {
                                id: lbToggle
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                checked: AppSettings.listenBrainzEnabled
                                accessibleName: qsTr("ListenBrainz scrobbling")
                                onToggled: checked => AppSettings.listenBrainzEnabled = checked
                            }
                        }

                        Rectangle {
                            visible: AppSettings.listenBrainzEnabled
                            width: parent.width
                            height: 1
                            color: Theme.color.separator
                        }

                        Column {
                            visible: AppSettings.listenBrainzEnabled
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Row {
                                width: parent.width
                                spacing: Theme.spacing.s8

                                Rectangle {
                                    width: parent.width - showTokenBtn.width - Theme.spacing.s8
                                    height: 34
                                    radius: Theme.radius.r8
                                    color: Theme.color.surfaceRaised
                                    border.width: 1
                                    border.color: lbTokenInput.activeFocus ? Theme.color.accent : Theme.color.separator

                                    TextInput {
                                        id: lbTokenInput
                                        anchors.fill: parent
                                        anchors.leftMargin: Theme.spacing.s12
                                        anchors.rightMargin: Theme.spacing.s12
                                        verticalAlignment: TextInput.AlignVCenter
                                        echoMode: scrobbleCard.showToken ? TextInput.Normal : TextInput.Password
                                        text: AppSettings.listenBrainzToken
                                        color: Theme.color.labelPrimary
                                        selectionColor: Theme.color.fillSelected
                                        selectedTextColor: Theme.color.labelPrimary
                                        font.family: Theme.fontFamily
                                        font.pixelSize: Theme.typography.callout.size
                                        clip: true
                                        onEditingFinished: AppSettings.listenBrainzToken = text

                                        Label {
                                            anchors.fill: parent
                                            verticalAlignment: Text.AlignVCenter
                                            visible: lbTokenInput.text.length === 0
                                            text: qsTr("User token")
                                            textStyle: Theme.typography.callout
                                            color: Theme.color.labelTertiary
                                        }
                                    }
                                }

                                Button {
                                    id: showTokenBtn
                                    anchors.verticalCenter: parent.verticalCenter
                                    variant: "secondary"
                                    text: scrobbleCard.showToken ? qsTr("Hide") : qsTr("Show")
                                    onClicked: scrobbleCard.showToken = !scrobbleCard.showToken
                                }
                            }

                            Rectangle {
                                width: parent.width
                                height: 34
                                radius: Theme.radius.r8
                                color: Theme.color.surfaceRaised
                                border.width: 1
                                border.color: lbUrlInput.activeFocus ? Theme.color.accent : Theme.color.separator

                                TextInput {
                                    id: lbUrlInput
                                    anchors.fill: parent
                                    anchors.leftMargin: Theme.spacing.s12
                                    anchors.rightMargin: Theme.spacing.s12
                                    verticalAlignment: TextInput.AlignVCenter
                                    text: AppSettings.listenBrainzServerUrl
                                    color: Theme.color.labelPrimary
                                    selectionColor: Theme.color.fillSelected
                                    selectedTextColor: Theme.color.labelPrimary
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.typography.callout.size
                                    clip: true
                                    onEditingFinished: AppSettings.listenBrainzServerUrl = text

                                    Label {
                                        anchors.fill: parent
                                        verticalAlignment: Text.AlignVCenter
                                        visible: lbUrlInput.text.length === 0
                                        text: "https://api.listenbrainz.org"
                                        textStyle: Theme.typography.callout
                                        color: Theme.color.labelTertiary
                                    }
                                }
                            }
                        }
                    }
                }

                Rectangle {
                    width: parent.width
                    height: dlnaCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: dlnaCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: Theme.spacing.s16
                        spacing: Theme.spacing.s12

                        Item {
                            width: parent.width
                            height: Math.max(dlnaHeaderText.implicitHeight, dlnaScanBtn.implicitHeight)

                            Column {
                                id: dlnaHeaderText
                                anchors.left: parent.left
                                anchors.right: dlnaScanBtn.left
                                anchors.rightMargin: Theme.spacing.s16
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s2

                                Label {
                                    width: parent.width
                                    text: qsTr("DLNA / UPnP Casting")
                                    textStyle: Theme.typography.body
                                }
                                Label {
                                    width: parent.width
                                    wrapMode: Text.WordWrap
                                    elide: Text.ElideNone
                                    text: qsTr("Discover DLNA / UPnP MediaRenderers on your LAN (WiiM, AVRs, smart speakers, TVs) and stream the current song losslessly via HTTP Range + AVTransport.")
                                    textStyle: Theme.typography.callout
                                    color: Theme.color.labelSecondary
                                }
                            }

                            Button {
                                id: dlnaScanBtn
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                variant: "secondary"
                                text: DlnaCastController.scanning ? qsTr("Scanning…") : qsTr("Scan LAN")
                                enabled: !DlnaCastController.scanning
                                onClicked: DlnaCastController.discoverDevices()
                            }
                        }

                        // Active cast bar
                        Rectangle {
                            visible: DlnaCastController.casting
                            width: parent.width
                            height: Math.max(castStatusLbl.implicitHeight, castBtns.implicitHeight) + 2 * Theme.spacing.s8
                            radius: Theme.radius.r8
                            color: Theme.color.fillSelected

                            Label {
                                id: castStatusLbl
                                anchors.left: parent.left
                                anchors.leftMargin: Theme.spacing.s12
                                anchors.right: castBtns.left
                                anchors.rightMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                text: DlnaCastController.statusMessage
                                textStyle: Theme.typography.caption
                                color: Theme.color.accent
                                elide: Text.ElideRight
                            }

                            Row {
                                id: castBtns
                                anchors.right: parent.right
                                anchors.rightMargin: Theme.spacing.s8
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s8

                                Button {
                                    variant: "secondary"
                                    text: DlnaCastController.paused ? qsTr("Resume") : qsTr("Pause")
                                    onClicked: DlnaCastController.paused ? DlnaCastController.resumeCast() : DlnaCastController.pauseCast()
                                }
                                Button {
                                    variant: "secondary"
                                    text: qsTr("Stop")
                                    onClicked: DlnaCastController.stopCast()
                                }
                            }
                        }

                        // Discovered DLNA renderers
                        Column {
                            visible: DlnaCastController.devices.length > 0
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Repeater {
                                model: DlnaCastController.devices

                                delegate: Rectangle {
                                    id: dlnaRow
                                    required property var modelData
                                    readonly property bool active: DlnaCastController.casting && DlnaCastController.activeDeviceId === dlnaRow.modelData.id

                                    width: parent.width
                                    height: 48
                                    radius: Theme.radius.r8
                                    color: dlnaRow.active ? Theme.color.fillSelected : Theme.color.surfaceContent

                                    Column {
                                        anchors.left: parent.left
                                        anchors.leftMargin: Theme.spacing.s12
                                        anchors.right: castDevBtn.left
                                        anchors.rightMargin: Theme.spacing.s12
                                        anchors.verticalCenter: parent.verticalCenter
                                        spacing: Theme.spacing.s2

                                        Label {
                                            width: parent.width
                                            text: dlnaRow.modelData.name
                                            textStyle: Theme.typography.callout
                                            color: dlnaRow.active ? Theme.color.accent : Theme.color.labelPrimary
                                            elide: Text.ElideRight
                                        }
                                        Label {
                                            width: parent.width
                                            text: (dlnaRow.modelData.model ? dlnaRow.modelData.model + " · " : "") + dlnaRow.modelData.host
                                            textStyle: Theme.typography.caption
                                            color: Theme.color.labelSecondary
                                            elide: Text.ElideRight
                                        }
                                    }

                                    Button {
                                        id: castDevBtn
                                        anchors.right: parent.right
                                        anchors.rightMargin: Theme.spacing.s8
                                        anchors.verticalCenter: parent.verticalCenter
                                        variant: dlnaRow.active ? "primary" : "secondary"
                                        text: dlnaRow.active ? qsTr("Casting") : qsTr("Cast Now")
                                        enabled: PlaybackController.hasTrack
                                        onClicked: DlnaCastController.castTrack(
                                            dlnaRow.modelData.id,
                                            PlaybackController.currentPath,
                                            PlaybackController.title,
                                            PlaybackController.artist)
                                    }
                                }
                            }
                        }

                        Label {
                            visible: DlnaCastController.error !== ""
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: DlnaCastController.error
                            textStyle: Theme.typography.caption
                            color: Theme.color.danger
                        }
                    }
                }

                Rectangle {
                    width: parent.width
                    height: pluginCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: pluginCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: Theme.spacing.s16
                        spacing: Theme.spacing.s12

                        Item {
                            id: sectionPlugins
                            width: parent.width
                            height: Math.max(pluginHeaderText.implicitHeight, pluginHeaderBtns.implicitHeight)

                            Column {
                                id: pluginHeaderText
                                anchors.left: parent.left
                                anchors.right: pluginHeaderBtns.left
                                anchors.rightMargin: Theme.spacing.s16
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s2

                                Label {
                                    width: parent.width
                                    text: qsTr("Plugins (permission-gated)")
                                    textStyle: Theme.typography.body
                                }
                                Label {
                                    width: parent.width
                                    wrapMode: Text.WordWrap
                                    elide: Text.ElideNone
                                    text: qsTr("Run community JavaScript extensions for online lyrics, metadata, or playback automation. Every plugin is disabled by default and restricted to its declared permissions.")
                                    textStyle: Theme.typography.callout
                                    color: Theme.color.labelSecondary
                                }
                            }

                            Row {
                                id: pluginHeaderBtns
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s8

                                Button {
                                    variant: "secondary"
                                    text: qsTr("Create Sample")
                                    onClicked: PluginManager.installSamplePlugin()
                                }
                                Button {
                                    variant: "secondary"
                                    text: qsTr("Install LRCLIB")
                                    onClicked: PluginManager.installLrclibPlugin()
                                }
                                Button {
                                    variant: "secondary"
                                    text: qsTr("Open Folder")
                                    onClicked: PluginManager.openPluginsDirectory()
                                }
                                Button {
                                    variant: "secondary"
                                    text: qsTr("Reload")
                                    onClicked: PluginManager.reloadPlugins()
                                }
                            }
                        }

                        Label {
                            visible: PluginManager.plugins.length === 0
                            width: parent.width
                            text: qsTr("No plugins installed yet. Click \"Create Sample\" to generate a starter plugin.")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelTertiary
                        }

                        Column {
                            visible: PluginManager.plugins.length > 0
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Repeater {
                                model: PluginManager.plugins

                                delegate: Rectangle {
                                    id: plugRow
                                    required property var modelData
                                    readonly property bool configOpen: page.configuringPluginId === plugRow.modelData.id

                                    width: parent.width
                                    height: plugCardCol.implicitHeight + 2 * Theme.spacing.s12
                                    radius: Theme.radius.r8
                                    color: Theme.color.surfaceContent

                                    Column {
                                        id: plugCardCol
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.top: parent.top
                                        anchors.leftMargin: Theme.spacing.s12
                                        anchors.rightMargin: Theme.spacing.s12
                                        anchors.topMargin: Theme.spacing.s12
                                        spacing: Theme.spacing.s12

                                        Item {
                                            width: parent.width
                                            height: Math.max(plugTextCol.implicitHeight, plugActionsRow.implicitHeight)

                                            Column {
                                                id: plugTextCol
                                                anchors.left: parent.left
                                                anchors.right: plugActionsRow.left
                                                anchors.rightMargin: Theme.spacing.s12
                                                anchors.verticalCenter: parent.verticalCenter
                                                spacing: Theme.spacing.s2

                                                Label {
                                                    width: parent.width
                                                    text: plugRow.modelData.name + "  v" + plugRow.modelData.version
                                                        + (plugRow.modelData.author ? " · " + plugRow.modelData.author : "")
                                                    textStyle: Theme.typography.callout
                                                    color: plugRow.modelData.loaded ? Theme.color.accent : Theme.color.labelPrimary
                                                    elide: Text.ElideRight
                                                }
                                                Label {
                                                    visible: (plugRow.modelData.description || "") !== ""
                                                    width: parent.width
                                                    wrapMode: Text.WordWrap
                                                    elide: Text.ElideNone
                                                    text: plugRow.modelData.description
                                                    textStyle: Theme.typography.caption
                                                    color: Theme.color.labelSecondary
                                                }
                                                Label {
                                                    width: parent.width
                                                    text: {
                                                        const perms = (plugRow.modelData.permissions && plugRow.modelData.permissions.length > 0)
                                                            ? plugRow.modelData.permissions.join(", ")
                                                            : qsTr("None");
                                                        const exts = (plugRow.modelData.extensions && plugRow.modelData.extensions.length > 0)
                                                            ? (" · " + qsTr("Formats: %1").arg(plugRow.modelData.extensions.join(" ")))
                                                            : "";
                                                        return qsTr("Permissions: %1").arg(perms) + exts;
                                                    }
                                                    textStyle: Theme.typography.caption
                                                    color: Theme.color.labelTertiary
                                                    elide: Text.ElideRight
                                                }
                                                Label {
                                                    visible: (plugRow.modelData.error || "") !== ""
                                                    width: parent.width
                                                    wrapMode: Text.WordWrap
                                                    elide: Text.ElideNone
                                                    text: plugRow.modelData.error
                                                    textStyle: Theme.typography.caption
                                                    color: Theme.color.danger
                                                }
                                            }

                                            Row {
                                                id: plugActionsRow
                                                anchors.right: parent.right
                                                anchors.verticalCenter: parent.verticalCenter
                                                spacing: Theme.spacing.s8

                                                Button {
                                                    visible: Boolean(plugRow.modelData.configurable)
                                                    variant: plugRow.configOpen ? "primary" : "secondary"
                                                    text: plugRow.configOpen ? qsTr("Close") : qsTr("Configure")
                                                    anchors.verticalCenter: parent.verticalCenter
                                                    onClicked: page.openPluginConfig(plugRow.modelData.id, plugRow.modelData.settings)
                                                }

                                                Toggle {
                                                    id: plugToggle
                                                    anchors.verticalCenter: parent.verticalCenter
                                                    checked: plugRow.modelData.enabled
                                                    accessibleName: plugRow.modelData.name
                                                    onToggled: on => PluginManager.setPluginEnabled(plugRow.modelData.id, on)
                                                }
                                            }
                                        }

                                        Rectangle {
                                            visible: plugRow.configOpen
                                            width: parent.width
                                            height: plugConfigCol.implicitHeight + 2 * Theme.spacing.s12
                                            radius: Theme.radius.r8
                                            color: Theme.color.surfaceSunken
                                            border.width: 1
                                            border.color: Theme.color.separator

                                            Column {
                                                id: plugConfigCol
                                                anchors.left: parent.left
                                                anchors.right: parent.right
                                                anchors.top: parent.top
                                                anchors.margins: Theme.spacing.s12
                                                spacing: Theme.spacing.s12

                                                Repeater {
                                                    model: plugRow.configOpen ? (plugRow.modelData.settings || []) : []

                                                    delegate: Column {
                                                        id: fieldCol
                                                        required property var modelData
                                                        property bool revealSecret: false
                                                        readonly property string fieldKey: String(modelData.key || "")
                                                        readonly property string currentVal: page.pluginDraftValues[fieldKey] !== undefined
                                                            ? String(page.pluginDraftValues[fieldKey])
                                                            : String(modelData.defaultValue || "")

                                                        width: plugConfigCol.width
                                                        spacing: Theme.spacing.s4

                                                        Label {
                                                            width: parent.width
                                                            text: String(fieldCol.modelData.label || fieldCol.fieldKey)
                                                            textStyle: Theme.typography.callout
                                                            color: Theme.color.labelPrimary
                                                        }

                                                        Label {
                                                            visible: String(fieldCol.modelData.description || "") !== ""
                                                            width: parent.width
                                                            wrapMode: Text.WordWrap
                                                            elide: Text.ElideNone
                                                            text: String(fieldCol.modelData.description || "")
                                                            textStyle: Theme.typography.caption
                                                            color: Theme.color.labelSecondary
                                                        }

                                                        Flow {
                                                            visible: fieldCol.modelData.type === "select"
                                                            width: parent.width
                                                            spacing: Theme.spacing.s8

                                                            Repeater {
                                                                model: fieldCol.modelData.type === "select" ? (fieldCol.modelData.options || []) : []

                                                                delegate: Button {
                                                                    required property var modelData
                                                                    readonly property string optVal: String(modelData.value || "")
                                                                    variant: fieldCol.currentVal === optVal ? "primary" : "secondary"
                                                                    text: String(modelData.label || optVal)
                                                                    onClicked: page.setPluginDraftValue(fieldCol.fieldKey, optVal)
                                                                }
                                                            }
                                                        }

                                                        Row {
                                                            visible: fieldCol.modelData.type !== "select"
                                                            width: parent.width
                                                            spacing: Theme.spacing.s8

                                                            Rectangle {
                                                                width: parent.width - (fieldCol.modelData.type === "secret" ? (revealBtn.width + Theme.spacing.s8) : 0)
                                                                height: 34
                                                                radius: Theme.radius.r8
                                                                color: Theme.color.surfaceRaised
                                                                border.width: 1
                                                                border.color: fieldInput.activeFocus ? Theme.color.accent : Theme.color.separator

                                                                TextInput {
                                                                    id: fieldInput
                                                                    anchors.fill: parent
                                                                    anchors.leftMargin: Theme.spacing.s12
                                                                    anchors.rightMargin: Theme.spacing.s12
                                                                    verticalAlignment: TextInput.AlignVCenter
                                                                    echoMode: (fieldCol.modelData.type === "secret" && !fieldCol.revealSecret)
                                                                        ? TextInput.Password : TextInput.Normal
                                                                    color: Theme.color.labelPrimary
                                                                    selectionColor: Theme.color.fillSelected
                                                                    selectedTextColor: Theme.color.labelPrimary
                                                                    font.family: Theme.fontFamily
                                                                    font.pixelSize: Theme.typography.callout.size
                                                                    clip: true
                                                                    Component.onCompleted: text = fieldCol.currentVal
                                                                    onTextEdited: page.setPluginDraftValue(fieldCol.fieldKey, text)

                                                                    Label {
                                                                        anchors.fill: parent
                                                                        verticalAlignment: Text.AlignVCenter
                                                                        visible: fieldInput.text.length === 0
                                                                        text: String(fieldCol.modelData.placeholder || "")
                                                                        textStyle: Theme.typography.caption
                                                                        color: Theme.color.labelTertiary
                                                                        elide: Text.ElideRight
                                                                    }
                                                                }
                                                            }

                                                            Button {
                                                                id: revealBtn
                                                                visible: fieldCol.modelData.type === "secret"
                                                                variant: "secondary"
                                                                text: fieldCol.revealSecret ? qsTr("Hide") : qsTr("Show")
                                                                onClicked: fieldCol.revealSecret = !fieldCol.revealSecret
                                                            }
                                                        }
                                                    }
                                                }

                                                Flow {
                                                    width: parent.width
                                                    spacing: Theme.spacing.s8

                                                    Button {
                                                        variant: "primary"
                                                        text: qsTr("Save")
                                                        onClicked: {
                                                            if (PluginManager.savePluginStorageValues(plugRow.modelData.id, page.pluginDraftValues)) {
                                                                page.pluginConfigSavedNotice = true;
                                                            }
                                                        }
                                                    }

                                                    Repeater {
                                                        model: plugRow.configOpen ? (plugRow.modelData.actions || []) : []

                                                        delegate: Button {
                                                            required property var modelData
                                                            variant: "secondary"
                                                            enabled: !PluginManager.pluginActionRunning
                                                            text: String(modelData.label || modelData.id || "")
                                                            onClicked: {
                                                                PluginManager.savePluginStorageValues(plugRow.modelData.id, page.pluginDraftValues);
                                                                PluginManager.runPluginAction(plugRow.modelData.id, String(modelData.id || ""));
                                                            }
                                                        }
                                                    }

                                                    Label {
                                                        visible: page.pluginConfigSavedNotice
                                                        height: 32
                                                        verticalAlignment: Text.AlignVCenter
                                                        text: qsTr("Saved")
                                                        textStyle: Theme.typography.caption
                                                        color: Theme.color.accent
                                                    }
                                                }

                                                Label {
                                                    visible: PluginManager.pluginActionPluginId === plugRow.modelData.id
                                                        && (PluginManager.pluginActionRunning || PluginManager.pluginActionMessage !== "")
                                                    width: parent.width
                                                    wrapMode: Text.WordWrap
                                                    elide: Text.ElideNone
                                                    text: PluginManager.pluginActionRunning
                                                        ? qsTr("Running…")
                                                        : PluginManager.pluginActionMessage
                                                    textStyle: Theme.typography.caption
                                                    color: PluginManager.pluginActionRunning
                                                        ? Theme.color.labelSecondary
                                                        : (PluginManager.pluginActionOk ? Theme.color.accent : Theme.color.danger)
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                // Get Plugins (PluginCatalog, ADR-0005): plugins from the official source and from
                // sources the user added. Nothing is fetched until Refresh is pressed.
                Rectangle {
                    width: parent.width
                    height: storeCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: storeCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: Theme.spacing.s16
                        spacing: Theme.spacing.s12

                        Item {
                            width: parent.width
                            height: Math.max(storeHeaderText.implicitHeight, storeRefresh.implicitHeight)

                            Column {
                                id: storeHeaderText
                                anchors.left: parent.left
                                anchors.right: storeRefresh.left
                                anchors.rightMargin: Theme.spacing.s16
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s2

                                Label {
                                    width: parent.width
                                    text: qsTr("Get Plugins")
                                    textStyle: Theme.typography.body
                                }
                                Label {
                                    width: parent.width
                                    wrapMode: Text.WordWrap
                                    elide: Text.ElideNone
                                    text: qsTr("Plugins from the official source use open or official services only. Every file is checked against its SHA-256 before it is installed, and new plugins start disabled.")
                                    textStyle: Theme.typography.callout
                                    color: Theme.color.labelSecondary
                                }
                            }
                            Button {
                                id: storeRefresh
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                variant: "secondary"
                                enabled: !PluginCatalog.busy
                                text: PluginCatalog.busy ? qsTr("Loading…") : qsTr("Refresh")
                                onClicked: PluginCatalog.refresh()
                            }
                        }

                        Label {
                            visible: PluginCatalog.status !== ""
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: PluginCatalog.status
                            textStyle: Theme.typography.caption
                            color: Theme.color.danger
                        }
                        Label {
                            visible: PluginCatalog.available.length === 0 && !PluginCatalog.busy
                            width: parent.width
                            text: qsTr("Press Refresh to see the plugins on offer.")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelTertiary
                        }

                        Repeater {
                            model: PluginCatalog.available

                            delegate: Item {
                                id: offer
                                required property var modelData
                                width: storeCol.width
                                height: Math.max(offerText.implicitHeight, offerButton.implicitHeight)

                                Column {
                                    id: offerText
                                    anchors.left: parent.left
                                    anchors.right: offerButton.left
                                    anchors.rightMargin: Theme.spacing.s16
                                    anchors.verticalCenter: parent.verticalCenter
                                    spacing: Theme.spacing.s2

                                    Label {
                                        width: parent.width
                                        text: offer.modelData.name + "  " + offer.modelData.version
                                        content: true
                                        textStyle: Theme.typography.headline
                                    }
                                    Label {
                                        width: parent.width
                                        text: (offer.modelData.official ? qsTr("Official") : qsTr("Third-party · %1").arg(offer.modelData.sourceName))
                                            + (offer.modelData.permissions.length > 0
                                                ? "  ·  " + qsTr("Permissions: %1").arg(offer.modelData.permissions.join(", ")) : "")
                                        textStyle: Theme.typography.caption
                                        color: offer.modelData.official ? Theme.color.accent : Theme.color.warning
                                    }
                                    Label {
                                        visible: offer.modelData.description !== ""
                                        width: parent.width
                                        wrapMode: Text.WordWrap
                                        elide: Text.ElideNone
                                        maximumLineCount: 3
                                        text: offer.modelData.description
                                        content: true
                                        textStyle: Theme.typography.callout
                                        color: Theme.color.labelSecondary
                                    }
                                }
                                Button {
                                    id: offerButton
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    variant: offer.modelData.state === "installed" ? "secondary" : "primary"
                                    enabled: offer.modelData.state !== "installed" && !PluginCatalog.busy
                                    text: offer.modelData.state === "install" ? qsTr("Install")
                                        : offer.modelData.state === "update" ? qsTr("Update")
                                        : qsTr("Installed")
                                    onClicked: PluginCatalog.install(offer.modelData.sourceUrl, offer.modelData.id)
                                }
                            }
                        }

                        Rectangle {
                            width: parent.width
                            height: 1
                            color: Theme.color.separator
                        }

                        Label {
                            width: parent.width
                            text: qsTr("Plugin sources")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("You can add other sources (the https address of an index.json). Opus does not review third-party sources or their plugins: add only sources you trust, and check the permissions a plugin asks for before you enable it.")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelTertiary
                        }

                        Repeater {
                            model: PluginCatalog.sources

                            delegate: Item {
                                id: sourceRow
                                required property string modelData
                                required property int index
                                width: storeCol.width
                                height: Math.max(sourceLabel.implicitHeight, sourceRemove.implicitHeight)

                                Label {
                                    id: sourceLabel
                                    anchors.left: parent.left
                                    anchors.right: sourceRemove.left
                                    anchors.rightMargin: Theme.spacing.s12
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: (sourceRow.index === 0 ? qsTr("Official") + "  ·  " : "") + sourceRow.modelData
                                    elide: Text.ElideMiddle
                                    textStyle: Theme.typography.caption
                                    color: Theme.color.labelSecondary
                                }
                                Button {
                                    id: sourceRemove
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    visible: sourceRow.index > 0
                                    variant: "secondary"
                                    text: qsTr("Remove")
                                    onClicked: PluginCatalog.removeSource(sourceRow.modelData)
                                }
                            }
                        }

                        Row {
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Rectangle {
                                width: parent.width - addSourceButton.implicitWidth - Theme.spacing.s8
                                height: 32
                                radius: Theme.radius.r8
                                color: Theme.color.surfaceRaised
                                border.width: 1
                                border.color: sourceInput.activeFocus ? Theme.color.accent : Theme.color.separator

                                TextInput {
                                    id: sourceInput
                                    property bool rejected: false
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
                                    onTextChanged: rejected = false
                                    onAccepted: addSourceButton.clicked()

                                    Label {
                                        anchors.fill: parent
                                        verticalAlignment: Text.AlignVCenter
                                        visible: sourceInput.text.length === 0
                                        text: qsTr("https://…/index.json")
                                        textStyle: Theme.typography.caption
                                        color: Theme.color.labelTertiary
                                    }
                                }
                            }
                            Button {
                                id: addSourceButton
                                variant: "secondary"
                                text: qsTr("Add Source")
                                onClicked: {
                                    if (PluginCatalog.addSource(sourceInput.text))
                                        sourceInput.text = "";
                                    else
                                        sourceInput.rejected = true;
                                }
                            }
                        }
                        Label {
                            visible: sourceInput.rejected
                            width: parent.width
                            text: qsTr("Enter the https address of an index.json that is not in the list yet.")
                            textStyle: Theme.typography.caption
                            color: Theme.color.danger
                        }
                    }
                }

                Rectangle {
                    width: parent.width
                    height: proxyCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: proxyCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.rightMargin: Theme.spacing.s16
                        spacing: Theme.spacing.s8

                        Label {
                            width: parent.width
                            text: qsTr("Network proxy")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Optional http:// or socks5:// proxy for scrobbling and online streams. Leave blank for direct connection.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }

                        Rectangle {
                            width: parent.width
                            height: 34
                            radius: Theme.radius.r8
                            color: Theme.color.surfaceRaised
                            border.width: 1
                            border.color: proxyInput.activeFocus ? Theme.color.accent : Theme.color.separator

                            TextInput {
                                id: proxyInput
                                anchors.fill: parent
                                anchors.leftMargin: Theme.spacing.s12
                                anchors.rightMargin: Theme.spacing.s12
                                verticalAlignment: TextInput.AlignVCenter
                                text: AppSettings.networkProxyUrl
                                color: Theme.color.labelPrimary
                                selectionColor: Theme.color.fillSelected
                                selectedTextColor: Theme.color.labelPrimary
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.typography.callout.size
                                clip: true
                                onEditingFinished: AppSettings.networkProxyUrl = text

                                Label {
                                    anchors.fill: parent
                                    verticalAlignment: Text.AlignVCenter
                                    visible: proxyInput.text.length === 0
                                    text: qsTr("Direct connection (e.g. socks5://127.0.0.1:1080)")
                                    textStyle: Theme.typography.callout
                                    color: Theme.color.labelTertiary
                                }
                            }
                        }
                    }
                }

                // Online Covers, Artist Info & Lyrics (strictly legal open/public sources + user JS plugins)
                Rectangle {
                    width: parent.width
                    height: onlineSourcesCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: onlineSourcesCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.rightMargin: Theme.spacing.s16
                        spacing: Theme.spacing.s12

                        Column {
                            width: parent.width
                            spacing: Theme.spacing.s2

                            Label {
                                width: parent.width
                                text: qsTr("Online covers, artist info & lyrics")
                                textStyle: Theme.typography.body
                            }
                            Label {
                                width: parent.width
                                wrapMode: Text.WordWrap
                                elide: Text.ElideNone
                                text: qsTr("Choose which public open-data sources Opus may query on demand. Downloaded covers, lyrics and artist bios stay strictly in Opus's local cache and never modify your audio files. Third-party services can be added separately via Plugins.")
                                textStyle: Theme.typography.callout
                                color: Theme.color.labelSecondary
                            }
                        }

                        Repeater {
                            model: [
                                {
                                    key: "lrclib",
                                    title: qsTr("LRCLIB (Open Synced Lyrics)"),
                                    desc: qsTr("Community-maintained synced & plain LRC database (no API key)."),
                                    checked: AppSettings.onlineSourceLrclib
                                },
                                {
                                    key: "itunes",
                                    title: qsTr("iTunes Catalog (Covers & Metadata)"),
                                    desc: qsTr("Public catalog lookup for high-resolution album covers, album titles and genres."),
                                    checked: AppSettings.onlineSourceItunes
                                },
                                {
                                    key: "mb",
                                    title: qsTr("MusicBrainz & Cover Art Archive"),
                                    desc: qsTr("Open music encyclopedia for track metadata, album covers, artist origin, active years and tags."),
                                    checked: AppSettings.onlineSourceMusicBrainz
                                },
                                {
                                    key: "wiki",
                                    title: qsTr("Wikipedia (Artist Bio & Portrait)"),
                                    desc: qsTr("CC-BY-SA artist summaries and portraits matching your interface language."),
                                    checked: AppSettings.onlineSourceWikipedia
                                },
                                {
                                    key: "plugins",
                                    title: qsTr("Installed Plugins (%1 enabled)").arg(PluginManager.enabledCount),
                                    desc: qsTr("Include results from user-installed JS plugins implementing searchLyrics, searchMetadata or searchArtist."),
                                    checked: AppSettings.onlineSourcePlugins
                                }
                            ]

                            delegate: Item {
                                id: onlineSrcRow
                                required property var modelData
                                width: parent.width
                                height: Math.max(onlineSrcTextCol.implicitHeight, onlineSrcToggle.implicitHeight)

                                Column {
                                    id: onlineSrcTextCol
                                    anchors.left: parent.left
                                    anchors.right: onlineSrcToggle.left
                                    anchors.rightMargin: Theme.spacing.s16
                                    anchors.verticalCenter: parent.verticalCenter
                                    spacing: Theme.spacing.s2

                                    Label {
                                        width: parent.width
                                        text: String(onlineSrcRow.modelData.title)
                                        textStyle: Theme.typography.callout
                                    }
                                    Label {
                                        width: parent.width
                                        wrapMode: Text.WordWrap
                                        elide: Text.ElideNone
                                        text: String(onlineSrcRow.modelData.desc)
                                        textStyle: Theme.typography.caption
                                        color: Theme.color.labelSecondary
                                    }
                                }

                                Toggle {
                                    id: onlineSrcToggle
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    checked: Boolean(onlineSrcRow.modelData.checked)
                                    accessibleName: String(onlineSrcRow.modelData.title)
                                    onToggled: next => {
                                        const k = String(onlineSrcRow.modelData.key);
                                        if (k === "lrclib") AppSettings.onlineSourceLrclib = next;
                                        else if (k === "itunes") AppSettings.onlineSourceItunes = next;
                                        else if (k === "mb") AppSettings.onlineSourceMusicBrainz = next;
                                        else if (k === "wiki") AppSettings.onlineSourceWikipedia = next;
                                        else if (k === "plugins") AppSettings.onlineSourcePlugins = next;
                                    }
                                }
                            }
                        }

                        Rectangle {
                            width: parent.width
                            height: 1
                            color: Theme.color.separator
                        }

                        Item {
                            width: parent.width
                            height: Math.max(autoLyrCol.implicitHeight, autoLyrToggle.implicitHeight)

                            Column {
                                id: autoLyrCol
                                anchors.left: parent.left
                                anchors.right: autoLyrToggle.left
                                anchors.rightMargin: Theme.spacing.s16
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s2

                                Label {
                                    width: parent.width
                                    text: qsTr("Auto-fetch missing lyrics on play")
                                    textStyle: Theme.typography.callout
                                }
                                Label {
                                    width: parent.width
                                    wrapMode: Text.WordWrap
                                    elide: Text.ElideNone
                                    text: qsTr("Opt-in: silently check LRCLIB when playing a track with no local lyrics and cache exact matches.")
                                    textStyle: Theme.typography.caption
                                    color: Theme.color.labelSecondary
                                }
                            }

                            Toggle {
                                id: autoLyrToggle
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                checked: AppSettings.onlineAutoFetchLyrics
                                accessibleName: qsTr("Auto-fetch missing lyrics on play")
                                onToggled: next => AppSettings.onlineAutoFetchLyrics = next
                            }
                        }

                        Item {
                            width: parent.width
                            height: Math.max(autoCovCol.implicitHeight, autoCovToggle.implicitHeight)

                            Column {
                                id: autoCovCol
                                anchors.left: parent.left
                                anchors.right: autoCovToggle.left
                                anchors.rightMargin: Theme.spacing.s16
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s2

                                Label {
                                    width: parent.width
                                    text: qsTr("Auto-fetch missing cover art on play")
                                    textStyle: Theme.typography.callout
                                }
                                Label {
                                    width: parent.width
                                    wrapMode: Text.WordWrap
                                    elide: Text.ElideNone
                                    text: qsTr("Opt-in: download and cache album artwork automatically for tracks that have no embedded or folder cover.")
                                    textStyle: Theme.typography.caption
                                    color: Theme.color.labelSecondary
                                }
                            }

                            Toggle {
                                id: autoCovToggle
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                checked: AppSettings.onlineAutoFetchCover
                                accessibleName: qsTr("Auto-fetch missing cover art on play")
                                onToggled: next => AppSettings.onlineAutoFetchCover = next
                            }
                        }
                    }
                }

                // Opus-exclusive 24-bit/48 kHz Audio Hardware Calibration Test Signal Generator
                Rectangle {
                    width: parent.width
                    height: calCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: calCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.rightMargin: Theme.spacing.s16
                        spacing: Theme.spacing.s12

                        Column {
                            width: parent.width
                            spacing: Theme.spacing.s2

                            Label {
                                width: parent.width
                                text: qsTr("Audio Hardware Calibration (Test Signals)")
                                textStyle: Theme.typography.body
                            }
                            Label {
                                width: parent.width
                                wrapMode: Text.WordWrap
                                elide: Text.ElideNone
                                text: qsTr("Generates 24-bit / 48 kHz reference signals in Opus cache to verify DAC levels, L/R wiring, speaker polarity (with Signal Path Phase Meter), and headphone balance.")
                                textStyle: Theme.typography.callout
                                color: Theme.color.labelSecondary
                            }
                        }

                        Flow {
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Button {
                                variant: "secondary"
                                text: qsTr("1 kHz (−12 dB)")
                                onClicked: PlaybackController.playTestSignal("sine1k")
                            }
                            Button {
                                variant: "secondary"
                                text: qsTr("L / R Check")
                                onClicked: PlaybackController.playTestSignal("lr")
                            }
                            Button {
                                variant: "secondary"
                                text: qsTr("Polarity (+ / −)")
                                onClicked: PlaybackController.playTestSignal("polarity")
                            }
                            Button {
                                variant: "secondary"
                                text: qsTr("Pink Noise")
                                onClicked: PlaybackController.playTestSignal("pink")
                            }
                            Button {
                                variant: "secondary"
                                text: qsTr("20–20 kHz Sweep")
                                onClicked: PlaybackController.playTestSignal("sweep")
                            }
                        }
                    }
                }

                // Windows 11 native DWM Mica frame backdrop toggle
                Rectangle {
                    width: parent.width
                    height: Math.max(micaText.implicitHeight, micaToggle.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: micaText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: micaToggle.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("Windows 11 Mica window frame")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Uses native Windows 11 DWM Mica material and rounded corners for the title bar and frame (automatically falls back on Windows 10 or Low-spec mode).")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    Toggle {
                        id: micaToggle
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        checked: AppSettings.micaBackdrop
                        enabled: !AppSettings.reducedEffects
                        accessibleName: qsTr("Windows 11 Mica window frame")
                        onToggled: checked => AppSettings.micaBackdrop = checked
                    }
                }

                Rectangle {
                    width: parent.width
                    height: coverThemeCardCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: coverThemeCardCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.rightMargin: Theme.spacing.s16
                        spacing: Theme.spacing.s12

                        Item {
                            width: parent.width
                            height: coverStyleText.implicitHeight

                            Column {
                                id: coverStyleText
                                anchors.left: parent.left
                                anchors.right: coverStyleCountPill.left
                                anchors.rightMargin: Theme.spacing.s12
                                spacing: Theme.spacing.s2

                                Label {
                                    width: parent.width
                                    text: qsTr("Now Playing visual themes")
                                    textStyle: Theme.typography.body
                                }
                                Label {
                                    width: parent.width
                                    wrapMode: Text.WordWrap
                                    elide: Text.ElideNone
                                    text: qsTr("Choose a built-in cover presentation or any extension-installed visual theme. Outer ring, inner ring, cover, and vinyl rotation speeds can be customized live in Now Playing → Visuals.")
                                    textStyle: Theme.typography.callout
                                    color: Theme.color.labelSecondary
                                }
                            }

                            Rectangle {
                                id: coverStyleCountPill
                                anchors.right: parent.right
                                anchors.top: parent.top
                                width: coverStyleCountLbl.implicitWidth + 2 * Theme.spacing.s8
                                height: 22
                                radius: height / 2
                                color: Theme.color.fillHover

                                Label {
                                    id: coverStyleCountLbl
                                    anchors.centerIn: parent
                                    text: qsTr("%1 installed").arg(AppSettings.availableCoverStyles.length)
                                    textStyle: Theme.typography.caption
                                    color: Theme.color.labelSecondary
                                }
                            }
                        }

                        // Extensible Visual Theme List (scales seamlessly from built-ins to future extensions)
                        Flickable {
                            width: parent.width
                            height: Math.min(settingsThemeListCol.implicitHeight, 260)
                            contentWidth: width
                            contentHeight: settingsThemeListCol.implicitHeight
                            boundsBehavior: Flickable.StopAtBounds
                            clip: true

                            Column {
                                id: settingsThemeListCol
                                width: parent.width
                                spacing: Theme.spacing.s8

                                Repeater {
                                    model: AppSettings.availableCoverStyles

                                    delegate: Rectangle {
                                        id: settingsThemeRow
                                        required property var modelData
                                        readonly property string themeId: String(modelData.id ?? "square")
                                        readonly property bool selected: AppSettings.coverStyle === themeId
                                        readonly property string titleText: themeId === "square"
                                            ? qsTr("Rounded Square")
                                            : (themeId === "orb"
                                                ? qsTr("Beat Orb")
                                                : (themeId === "vinyl"
                                                    ? qsTr("Vinyl Turntable")
                                                    : (themeId === "prism" ? qsTr("Prism Shader") : String(modelData.name ?? themeId))))
                                        readonly property string descText: themeId === "square"
                                            ? qsTr("Apple-style sleeve with rhythmic ambient glow")
                                            : (themeId === "orb"
                                                ? qsTr("Nova Core orb with orbital arcs & radial spectrum")
                                                : (themeId === "vinyl"
                                                    ? qsTr("Spinning 180g grooved vinyl platter & tonearm")
                                                    : (themeId === "prism"
                                                        ? qsTr("Real-time GPU GLSL iridescent plasma shader")
                                                        : String(modelData.description ?? ""))))

                                        width: settingsThemeListCol.width
                                        height: settingsThemeRowText.implicitHeight + 2 * Theme.spacing.s12
                                        radius: Theme.radius.r10
                                        color: selected
                                            ? Qt.rgba(Theme.color.accent.r, Theme.color.accent.g, Theme.color.accent.b, 0.14)
                                            : settingsThemeArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceRaised
                                        border.width: 1
                                        border.color: selected ? Theme.color.accent : Theme.color.separator

                                        Rectangle {
                                            id: settingsThemeRadio
                                            anchors.left: parent.left
                                            anchors.leftMargin: Theme.spacing.s12
                                            anchors.verticalCenter: parent.verticalCenter
                                            width: 14
                                            height: 14
                                            radius: 7
                                            color: "transparent"
                                            border.width: 2
                                            border.color: settingsThemeRow.selected ? Theme.color.accent : Theme.color.labelTertiary

                                            Rectangle {
                                                visible: settingsThemeRow.selected
                                                anchors.centerIn: parent
                                                width: 6
                                                height: 6
                                                radius: 3
                                                color: Theme.color.accent
                                            }
                                        }

                                        Column {
                                            id: settingsThemeRowText
                                            anchors.left: settingsThemeRadio.right
                                            anchors.leftMargin: Theme.spacing.s12
                                            anchors.right: settingsThemeBadge.left
                                            anchors.rightMargin: Theme.spacing.s12
                                            anchors.verticalCenter: parent.verticalCenter
                                            spacing: 2

                                            Label {
                                                width: parent.width
                                                text: settingsThemeRow.titleText
                                                textStyle: settingsThemeRow.selected ? Theme.typography.headline : Theme.typography.body
                                                color: settingsThemeRow.selected ? Theme.color.accent : Theme.color.labelPrimary
                                                elide: Text.ElideRight
                                            }
                                            Label {
                                                visible: text !== ""
                                                width: parent.width
                                                text: settingsThemeRow.descText
                                                textStyle: Theme.typography.caption
                                                color: Theme.color.labelSecondary
                                                elide: Text.ElideRight
                                            }
                                        }

                                        Rectangle {
                                            id: settingsThemeBadge
                                            anchors.right: parent.right
                                            anchors.rightMargin: Theme.spacing.s12
                                            anchors.verticalCenter: parent.verticalCenter
                                            width: settingsThemeBadgeLbl.implicitWidth + 2 * Theme.spacing.s8
                                            height: 20
                                            radius: height / 2
                                            color: Boolean(settingsThemeRow.modelData.builtIn)
                                                ? Theme.color.surfaceSunken
                                                : Qt.rgba(Theme.color.accent.r, Theme.color.accent.g, Theme.color.accent.b, 0.16)

                                            Label {
                                                id: settingsThemeBadgeLbl
                                                anchors.centerIn: parent
                                                text: Boolean(settingsThemeRow.modelData.builtIn) ? qsTr("Built-in") : qsTr("Extension")
                                                textStyle: Theme.typography.micro
                                                color: Boolean(settingsThemeRow.modelData.builtIn)
                                                    ? Theme.color.labelSecondary : Theme.color.accent
                                            }
                                        }

                                        MouseArea {
                                            id: settingsThemeArea
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: AppSettings.coverStyle = settingsThemeRow.themeId
                                        }
                                    }
                                }
                            }
                        }

                        Flow {
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Button {
                                variant: "secondary"
                                text: qsTr("Install Retro Cassette")
                                onClicked: {
                                    if (AppSettings.installSampleVisualTheme()) {
                                        AppSettings.coverStyle = "ext.retro-cassette";
                                    }
                                }
                            }
                            Button {
                                variant: "secondary"
                                text: qsTr("Open Themes Folder")
                                onClicked: AppSettings.openThemesDirectory()
                            }
                            Button {
                                variant: "secondary"
                                text: qsTr("Reload Themes")
                                onClicked: AppSettings.reloadExtensionThemes()
                            }
                        }
                    }
                }

                Rectangle {
                    width: parent.width
                    height: Math.max(companionText.implicitHeight, companionToggle.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: companionText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: companionToggle.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("Cross-source rhythm-game companion")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("When playing local lossless or music files, automatically borrow exact timing points, Kiai glow, background video, storyboard, and hitsounds from any matching indexed osu! or Malody chart while keeping bit-perfect local audio.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    Toggle {
                        id: companionToggle
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        checked: AppSettings.crossSourceCompanion
                        accessibleName: qsTr("Cross-source rhythm-game companion")
                        onToggled: checked => AppSettings.crossSourceCompanion = checked
                    }
                }

                // Display frame rate limit (default = Native VSync / Follow screen)
                Rectangle {
                    width: parent.width
                    height: fpsCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: fpsCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.margins: Theme.spacing.s16
                        spacing: Theme.spacing.s8

                        Label {
                            width: parent.width
                            text: qsTr("Display frame rate limit")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Follows your monitor's native VSync refresh rate by default (60–240 Hz). Capping FPS reduces GPU and battery usage on high-refresh displays.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                        SegmentedControl {
                            width: Math.min(parent.width, 380)
                            segmentWidth: Math.floor((Math.min(parent.width, 380) - 4) / 4)
                            options: [qsTr("Follow Screen"), "120 FPS", "60 FPS", "30 FPS"]
                            currentIndex: {
                                const fps = AppSettings.targetFps;
                                return fps === 120 ? 1 : fps === 60 ? 2 : fps === 30 ? 3 : 0;
                            }
                            onActivated: index => {
                                const caps = [0, 120, 60, 30];
                                AppSettings.targetFps = caps[index];
                            }
                        }
                    }
                }

                Rectangle {
                    width: parent.width
                    height: Math.max(perfText.implicitHeight, perfToggle.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: perfText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: perfToggle.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("Low-spec mode (reduce blur & motion)")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Disables live frosted-glass backdrop blurs and spring animations to reduce GPU and battery usage.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    Toggle {
                        id: perfToggle
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        checked: AppSettings.reducedEffects
                        accessibleName: qsTr("Low-spec mode")
                        onToggled: checked => AppSettings.reducedEffects = checked
                    }
                }
            }

            // Maintenance (two-step confirmation; never touches user music files)
            Column {
                id: maintSection
                width: parent.width
                spacing: Theme.spacing.s12
                property bool confirmClearCache: false
                property bool confirmRebuild: false
                property bool diagnosticsCopied: false

                Timer {
                    id: copiedResetTimer
                    interval: 2000
                    onTriggered: maintSection.diagnosticsCopied = false
                }

                Component.onCompleted: PluginManager.refreshCacheStats()

                function formatCacheSize(bytes): string {
                    const b = Number(bytes ?? 0);
                    if (b < 1024)
                        return b + " B";
                    if (b < 1024 * 1024)
                        return (b / 1024).toFixed(1) + " KB";
                    if (b < 1024 * 1024 * 1024)
                        return (b / (1024 * 1024)).toFixed(1) + " MB";
                    return (b / (1024 * 1024 * 1024)).toFixed(2) + " GB";
                }

                Label {
                    text: qsTr("Maintenance")
                    textStyle: Theme.typography.title2
                }

                // Online & Cover Storage Cache Panel (live disk usage + configurable stream cap + 1-click clear)
                Rectangle {
                    width: parent.width
                    height: cacheCardCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: cacheCardCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: Theme.spacing.s16
                        spacing: Theme.spacing.s12

                        Item {
                            width: parent.width
                            height: 28

                            Label {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Cache & Offline Storage") + " · " + maintSection.formatCacheSize(PluginManager.cacheStats.totalBytes)
                                textStyle: Theme.typography.headline
                            }

                            Row {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s8

                                Button {
                                    height: 28
                                    variant: "plain"
                                    text: qsTr("Refresh")
                                    onClicked: PluginManager.refreshCacheStats()
                                }

                                Button {
                                    id: cacheBtn
                                    height: 28
                                    variant: maintSection.confirmClearCache ? "primary" : "secondary"
                                    text: maintSection.confirmClearCache ? qsTr("Click Again to Clear All") : qsTr("Clear All")
                                    onClicked: {
                                        if (maintSection.confirmClearCache) {
                                            maintSection.confirmClearCache = false;
                                            LibraryModel.clearCoverCache();
                                            PluginManager.clearAllOnlineCaches();
                                        } else {
                                            maintSection.confirmClearCache = true;
                                        }
                                    }
                                }
                            }
                        }

                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Local thumbnails: %1  ·  Remote covers: %2  ·  Online streams: %3  ·  MV backdrops: %4  ·  Cloud playlists: %5")
                                .arg(maintSection.formatCacheSize(PluginManager.cacheStats.thumbsBytes))
                                .arg(maintSection.formatCacheSize(PluginManager.cacheStats.remoteCoversBytes))
                                .arg(maintSection.formatCacheSize(PluginManager.cacheStats.streamsBytes))
                                .arg(maintSection.formatCacheSize(PluginManager.cacheStats.mvBytes))
                                .arg(maintSection.formatCacheSize(PluginManager.cacheStats.cloudBytes))
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelSecondary
                        }

                        Flow {
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Label {
                                height: 28
                                verticalAlignment: Text.AlignVCenter
                                text: qsTr("Online stream cache limit:")
                                textStyle: Theme.typography.caption
                                color: Theme.color.labelSecondary
                            }

                            Repeater {
                                model: [
                                    { label: qsTr("Off"), mb: 0 },
                                    { label: "256 MB", mb: 256 },
                                    { label: "512 MB", mb: 512 },
                                    { label: "1 GB", mb: 1024 },
                                    { label: "2 GB", mb: 2048 }
                                ]
                                delegate: Rectangle {
                                    id: capChip
                                    required property var modelData
                                    readonly property bool selected: AppSettings.streamCacheMaxMb === Number(capChip.modelData.mb)
                                    height: 28
                                    width: capLbl.implicitWidth + 2 * Theme.spacing.s12
                                    radius: height / 2
                                    color: selected ? Theme.color.fillSelected
                                        : capArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceRaised
                                    border.width: 1
                                    border.color: selected ? Theme.color.accent : Theme.color.separator

                                    Label {
                                        id: capLbl
                                        anchors.centerIn: parent
                                        text: String(capChip.modelData.label)
                                        textStyle: Theme.typography.caption
                                        color: capChip.selected ? Theme.color.accent : Theme.color.labelSecondary
                                    }
                                    MouseArea {
                                        id: capArea
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: AppSettings.streamCacheMaxMb = Number(capChip.modelData.mb)
                                    }
                                }
                            }
                        }

                        Flow {
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Button {
                                height: 28
                                variant: "secondary"
                                text: qsTr("Clear Streams")
                                onClicked: PluginManager.clearStreamCache()
                            }
                            Button {
                                height: 28
                                variant: "secondary"
                                text: qsTr("Clear Remote Covers")
                                onClicked: PluginManager.clearRemoteCoverCache()
                            }
                            Button {
                                height: 28
                                variant: "secondary"
                                text: qsTr("Clear MV Cache")
                                onClicked: PluginManager.clearMvCache()
                            }
                            Button {
                                height: 28
                                variant: "secondary"
                                text: qsTr("Clear Cloud Cache")
                                onClicked: PluginManager.clearCloudCache()
                            }
                            Button {
                                height: 28
                                variant: "secondary"
                                text: qsTr("Clear Thumbnails")
                                onClicked: {
                                    LibraryModel.clearCoverCache();
                                    PluginManager.refreshCacheStats();
                                }
                            }
                        }
                    }
                }

                Rectangle {
                    width: parent.width
                    height: Math.max(rebuildText.implicitHeight, rebuildBtn.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: rebuildText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: rebuildBtn.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("Rebuild library index")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Re-scans all configured folders from scratch without deleting loved songs, playlists, or loudness cache.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    Button {
                        id: rebuildBtn
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        variant: maintSection.confirmRebuild ? "primary" : "secondary"
                        enabled: !LibraryModel.scanning
                        text: maintSection.confirmRebuild ? qsTr("Click Again to Rebuild") : qsTr("Rebuild Index")
                        onClicked: {
                            if (maintSection.confirmRebuild) {
                                maintSection.confirmRebuild = false;
                                LibraryModel.rebuildLibrary();
                            } else {
                                maintSection.confirmRebuild = true;
                            }
                        }
                    }
                }

                Rectangle {
                    id: relinkCard
                    property string statusMessage: ""
                    width: parent.width
                    height: Math.max(relinkText.implicitHeight, relinkBtn.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: relinkText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: relinkBtn.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("Re-link moved files")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: relinkCard.statusMessage !== ""
                                ? relinkCard.statusMessage
                                : qsTr("Re-attaches loved songs, ratings, playlists, and tag overrides when music folders move to a new drive or path.")
                            textStyle: Theme.typography.callout
                            color: relinkCard.statusMessage !== "" ? Theme.color.accent : Theme.color.labelSecondary
                        }
                    }

                    Button {
                        id: relinkBtn
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        variant: "secondary"
                        enabled: LibraryModel.totalCount > 0
                        text: qsTr("Re-Link")
                        onClicked: {
                            const res = UserLibrary.relinkMissingTracks(LibraryModel.allTrackPaths());
                            const linked = Number(res.relinkedCount ?? 0);
                            const missing = Number(res.missingCount ?? 0);
                            if (linked > 0 && missing > 0) {
                                relinkCard.statusMessage = qsTr("Re-linked %1 moved tracks (%2 still unmatched).")
                                    .arg(linked).arg(missing);
                            } else if (linked > 0) {
                                relinkCard.statusMessage = qsTr("Re-linked %1 moved tracks successfully.").arg(linked);
                            } else if (missing > 0) {
                                relinkCard.statusMessage = qsTr("No automatic match found for %1 missing entries.").arg(missing);
                            } else {
                                relinkCard.statusMessage = qsTr("All tracked songs are already linked.");
                            }
                        }
                    }
                }

                Rectangle {
                    width: parent.width
                    height: Math.max(diagText.implicitHeight, diagBtn.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: diagText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: diagBtn.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("System & audio diagnostics")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Copies OS, Qt, library counts, WASAPI output, and active DSP chain summary to the clipboard.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    Button {
                        id: diagBtn
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        variant: "secondary"
                        text: maintSection.diagnosticsCopied ? qsTr("Copied") : qsTr("Copy Diagnostics")
                        onClicked: {
                            const report = AppSettings.systemDiagnostics()
                                + "\nLibrary: " + LibraryModel.totalCount + " songs (" + LibraryModel.folders.length + " folders)"
                                + "\nOutput: " + (PlaybackController.outputDevice !== "" ? PlaybackController.outputDevice : "Idle")
                                + " | Exclusive: " + (PlaybackController.exclusiveMode ? "on" : "off")
                                + " | Buffer: " + PlaybackController.bufferMs + " ms"
                                + " | Bit-perfect: " + (PlaybackController.bitPerfect ? "yes" : "no")
                                + "\nSpeed: " + PlaybackController.speed.toFixed(2) + "x"
                                + " | Pitch: " + PlaybackController.pitchSemitones.toFixed(1) + " st"
                                + " | EQ: " + (PlaybackController.eqActive ? PlaybackController.eqPreset : "off")
                                + " | RG: " + PlaybackController.replayGainMode;
                            AppSettings.copyToClipboard(report);
                            maintSection.diagnosticsCopied = true;
                            copiedResetTimer.restart();
                        }
                    }
                }

                Rectangle {
                    width: parent.width
                    height: Math.max(backupText.implicitHeight, backupActions.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: backupText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: backupActions.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("Backup & restore user data")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Export or restore loved songs, playlists, smart views, play stats, lyric offsets, and per-song speed settings as JSON.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    Row {
                        id: backupActions
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s8

                        Button {
                            variant: "secondary"
                            text: qsTr("Export")
                            onClicked: {
                                backupDialogLoader.setSource("");
                                backupDialogLoader.setSource("BackupFileDialog.qml", { mode: "export" });
                            }
                        }
                        Button {
                            variant: "secondary"
                            text: qsTr("Restore…")
                            onClicked: {
                                backupDialogLoader.setSource("");
                                backupDialogLoader.setSource("BackupFileDialog.qml", { mode: "import" });
                            }
                        }
                    }
                }

                Rectangle {
                    width: parent.width
                    height: settingsSnapCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: settingsSnapCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: Theme.spacing.s16
                        spacing: Theme.spacing.s8

                        Item {
                            width: parent.width
                            height: Math.max(settingsSnapText.implicitHeight, settingsSnapActions.implicitHeight)

                            Column {
                                id: settingsSnapText
                                anchors.left: parent.left
                                anchors.right: settingsSnapActions.left
                                anchors.rightMargin: Theme.spacing.s16
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s2

                                Label {
                                    width: parent.width
                                    text: qsTr("Portable settings snapshot (.ini)")
                                    textStyle: Theme.typography.body
                                }
                                Label {
                                    width: parent.width
                                    wrapMode: Text.WordWrap
                                    elide: Text.ElideNone
                                    text: qsTr("Export or import all appearance, DSP, audio, and shortcut preferences in a single portable .ini file.")
                                    textStyle: Theme.typography.callout
                                    color: Theme.color.labelSecondary
                                }
                            }

                            Row {
                                id: settingsSnapActions
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s8

                                Button {
                                    variant: "secondary"
                                    text: qsTr("Export .ini")
                                    onClicked: {
                                        backupDialogLoader.setSource("");
                                        backupDialogLoader.setSource("BackupFileDialog.qml", { mode: "exportSettings" });
                                    }
                                }
                                Button {
                                    variant: "secondary"
                                    text: qsTr("Import .ini…")
                                    onClicked: {
                                        backupDialogLoader.setSource("");
                                        backupDialogLoader.setSource("BackupFileDialog.qml", { mode: "importSettings" });
                                    }
                                }
                            }
                        }

                        Label {
                            visible: page.settingsSnapshotNotice !== ""
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: page.settingsSnapshotNotice
                            textStyle: Theme.typography.caption
                            color: page.settingsSnapshotError ? Theme.color.danger : Theme.color.success
                        }
                    }
                }

                Rectangle {
                    width: parent.width
                    height: migrationCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: migrationCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: Theme.spacing.s16
                        spacing: Theme.spacing.s8

                        Item {
                            width: parent.width
                            height: Math.max(migrationText.implicitHeight, migrationBtn.implicitHeight)

                            Column {
                                id: migrationText
                                anchors.left: parent.left
                                anchors.right: migrationBtn.left
                                anchors.rightMargin: Theme.spacing.s16
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s2

                                Label {
                                    width: parent.width
                                    text: qsTr("Migrate from another player")
                                    textStyle: Theme.typography.body
                                }
                                Label {
                                    width: parent.width
                                    wrapMode: Text.WordWrap
                                    elide: Text.ElideNone
                                    text: qsTr("Import playlists, star ratings, loved flags, and play counts from Apple Music / iTunes Library XML, XSPF (.xspf), or PLS (.pls) files (read-only).")
                                    textStyle: Theme.typography.callout
                                    color: Theme.color.labelSecondary
                                }
                            }

                            Button {
                                id: migrationBtn
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                variant: "secondary"
                                text: qsTr("Import…")
                                onClicked: {
                                    migrationDialogLoader.setSource("");
                                    migrationDialogLoader.setSource("PlaylistFileDialog.qml", { mode: "importThirdParty" });
                                }
                            }
                        }

                        Label {
                            visible: page.migrationNotice !== ""
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: page.migrationNotice
                            textStyle: Theme.typography.caption
                            color: page.migrationNoticeError ? Theme.color.danger : Theme.color.accent
                        }
                    }
                }
            }

            // Language
            Column {
                width: parent.width
                spacing: Theme.spacing.s12

                Label {
                    text: qsTr("Language")
                    textStyle: Theme.typography.title2
                }

                Rectangle {
                    width: parent.width
                    height: Math.max(languageText.implicitHeight, languageControl.implicitHeight) + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: languageText
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: languageControl.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s2

                        Label {
                            width: parent.width
                            text: qsTr("Interface language")
                            textStyle: Theme.typography.body
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Changes take effect right away without restarting.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    SegmentedControl {
                        id: languageControl
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        segmentWidth: 96
                        options: LanguageManager.languageNames
                        currentIndex: LanguageManager.languageCodes.indexOf(LanguageManager.language)
                        onActivated: index => LanguageManager.language = LanguageManager.languageCodes[index]
                    }
                }
            }

            // About: version, and the "Appropriate Legal Notices" an interactive GPL program shows
            // (GPL-3.0 §5(d)): copyright, no warranty, the license and where the source is.
            Column {
                id: aboutSection

                readonly property string sourceUrl: "https://github.com/cux-rn/Opus"

                width: parent.width
                spacing: Theme.spacing.s12

                Label {
                    text: qsTr("About")
                    textStyle: Theme.typography.title2
                }

                Rectangle {
                    width: parent.width
                    height: aboutColumn.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: aboutColumn
                        x: Theme.spacing.s16
                        y: Theme.spacing.s16
                        width: parent.width - 2 * Theme.spacing.s16
                        spacing: Theme.spacing.s8

                        Label {
                            width: parent.width
                            text: qsTr("Opus %1").arg(Qt.application.version)
                            textStyle: Theme.typography.headline
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("Copyright © 2026 the Opus contributors. Opus is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License, version 3 or (at your option) any later version. It comes with ABSOLUTELY NO WARRANTY.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }

                        // Updates (UpdateChecker): status, the automatic check, and the newer release.
                        Item {
                            width: parent.width
                            height: Math.max(updateText.implicitHeight, updateControls.implicitHeight)

                            Column {
                                id: updateText
                                anchors.left: parent.left
                                anchors.right: updateControls.left
                                anchors.rightMargin: Theme.spacing.s16
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s2

                                Label {
                                    width: parent.width
                                    wrapMode: Text.WordWrap
                                    elide: Text.ElideNone
                                    text: {
                                        switch (UpdateChecker.state) {
                                        case "checking":
                                            return qsTr("Checking for updates…");
                                        case "upToDate":
                                            return qsTr("Opus is up to date.");
                                        case "available":
                                            return qsTr("Opus %1 is available.").arg(UpdateChecker.latestVersion);
                                        case "error":
                                            return qsTr("Couldn't check for updates: %1").arg(UpdateChecker.errorText);
                                        default:
                                            return UpdateChecker.autoCheck ? qsTr("Opus checks for updates once a day.")
                                                                           : qsTr("Automatic update checks are off.");
                                        }
                                    }
                                    textStyle: Theme.typography.body
                                    color: UpdateChecker.state === "available" ? Theme.color.accent : Theme.color.labelPrimary
                                }
                                Label {
                                    width: parent.width
                                    wrapMode: Text.WordWrap
                                    elide: Text.ElideNone
                                    text: qsTr("The check asks github.com for the latest release. Nothing about you or your library is sent, and nothing is downloaded until you choose to.")
                                    textStyle: Theme.typography.caption
                                    color: Theme.color.labelTertiary
                                }
                            }

                            Row {
                                id: updateControls
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s12

                                Button {
                                    anchors.verticalCenter: parent.verticalCenter
                                    variant: "secondary"
                                    enabled: UpdateChecker.state !== "checking"
                                    text: qsTr("Check for Updates")
                                    onClicked: UpdateChecker.checkNow()
                                }
                                Toggle {
                                    anchors.verticalCenter: parent.verticalCenter
                                    checked: UpdateChecker.autoCheck
                                    accessibleName: qsTr("Check for updates automatically")
                                    onToggled: checked => UpdateChecker.autoCheck = checked
                                }
                            }
                        }
                        Flow {
                            width: parent.width
                            visible: UpdateChecker.state === "available"
                            spacing: Theme.spacing.s8

                            Button {
                                variant: "primary"
                                text: qsTr("Download Opus %1").arg(UpdateChecker.latestVersion)
                                onClicked: Qt.openUrlExternally(UpdateChecker.releaseUrl)
                            }
                            Button {
                                variant: "secondary"
                                visible: UpdateChecker.showNotice
                                text: qsTr("Skip This Version")
                                onClicked: UpdateChecker.skipLatest()
                            }
                        }
                        Flow {
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Button {
                                variant: "secondary"
                                text: qsTr("Source Code")
                                onClicked: Qt.openUrlExternally(aboutSection.sourceUrl)
                            }
                            Button {
                                variant: "secondary"
                                text: qsTr("License")
                                onClicked: Qt.openUrlExternally(AppSettings.bundledDocumentUrl(
                                    "LICENSE.txt", aboutSection.sourceUrl + "/blob/main/LICENSE"))
                            }
                            Button {
                                variant: "secondary"
                                text: qsTr("Third-Party Licenses")
                                onClicked: Qt.openUrlExternally(AppSettings.bundledDocumentUrl(
                                    "THIRD_PARTY_NOTICES.txt", aboutSection.sourceUrl + "/blob/main/THIRD_PARTY_NOTICES.md"))
                            }
                            Button {
                                variant: "secondary"
                                text: qsTr("Open Logs Folder")
                                onClicked: Qt.openUrlExternally(AppSettings.logFolderUrl())
                            }
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("When reporting a problem, attach opus.log from the logs folder (and the .dmp file if Opus crashed).")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelTertiary
                        }
                    }
                }
            }
        }
    }

    Loader {
        id: folderPicker
        active: false
        source: "FolderPicker.qml" // by name: the dialogs plugin loads on first use, not at startup
    }

    Loader {
        id: backupDialogLoader
    }

    Connections {
        target: backupDialogLoader.item
        ignoreUnknownSignals: true
        function onFinished(ok, mode) {
            if (mode === "exportSettings") {
                page.settingsSnapshotError = !ok;
                page.settingsSnapshotNotice = ok
                    ? qsTr("Settings snapshot exported successfully.")
                    : qsTr("Could not export settings snapshot.");
            } else if (mode === "importSettings") {
                page.settingsSnapshotError = !ok;
                page.settingsSnapshotNotice = ok
                    ? qsTr("Settings snapshot imported. Interface preferences updated immediately.")
                    : qsTr("Could not import settings snapshot. Check that the file is a valid .ini snapshot.");
            }
        }
    }

    Loader {
        id: migrationDialogLoader
    }

    Connections {
        target: migrationDialogLoader.item
        ignoreUnknownSignals: true
        function onThirdPartyImportCompleted(result) {
            if (result && result.ok) {
                page.migrationNoticeError = false;
                page.migrationNotice = qsTr("Imported %1 playlists, %2 ratings, %3 loved tracks, and %4 play counts.")
                    .arg(result.playlistsImported || 0)
                    .arg(result.tracksRated || 0)
                    .arg(result.tracksLoved || 0)
                    .arg(result.playCountsMerged || 0);
            } else {
                page.migrationNoticeError = true;
                page.migrationNotice = (result && result.error) ? result.error : qsTr("Failed to import library file.");
            }
        }
    }

    Loader {
        id: irDialogLoader
    }

    Loader {
        id: healthReportDialogLoader
    }
}
