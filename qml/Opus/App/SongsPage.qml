// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import Opus.Design

/// Every song in the active scope (Songs, Recently Added, Loved, Playlist, osu! Collection, or an
/// Artist / Album detail page), filtered by the sidebar search. Double-click or Enter plays a song;
/// right-click or the hover "…" button opens the track action menu.
Item {
    id: page

    /// Space kept free at the bottom for the floating player bar.
    property real bottomInset: 0
    /// The page title: "Songs", or an artist, album, playlist or collection name.
    property string title: qsTr("Songs")
    property string titleFont: ""
    /// Shows a back button before the title (detail pages).
    property bool showBack: false
    /// False while the page is hidden: the list then holds no rows at all.
    property bool listActive: true
    /// Shown centered when the list has zero rows and no search filter is active.
    property string emptyMessage: ""

    /// Track action menu state.
    property bool menuOpen: false
    property int menuRow: -1
    property string menuPath: ""
    readonly property bool menuIsOnline: page.menuPath.startsWith("online://")
        || page.menuPath.startsWith("http://") || page.menuPath.startsWith("https://")
    property string menuTitle: ""
    property string menuArtist: ""
    property string menuAlbum: ""
    property string menuSource: ""
    property string menuMapper: ""
    property real menuBpm: 0
    property real menuX: 0
    property real menuY: 0
    /// Explicit confirmation modal state for moving a local song file to the OS Recycle Bin.
    property bool deleteConfirmOpen: false
    property string deleteConfirmPath: ""
    property string deleteConfirmTitle: ""
    property string deleteConfirmArtist: ""
    property string deleteConfirmSource: ""
    property string deleteConfirmError: ""
    /// Inline playlist rename state.
    property bool renamingPlaylist: false
    /// Overflow popover menu for secondary playlist / batch header actions.
    property bool headerMenuOpen: false
    readonly property bool hasHeaderOverflowActions: LibraryModel.scopeKind === "playlist"
        || LibraryModel.scopeKind === "album"
        || LibraryModel.scopeKind === "osuCollection"
        || LibraryModel.count >= 4
        || (LibraryModel.count > 0 && (LibraryModel.scopeKind !== "" || LibraryModel.filter.trim() !== "" || LibraryModel.quickFilter !== ""))
    readonly property string headerFeedbackText: {
        if (page.dedupFeedback !== "")
            return page.dedupFeedback;
        if (page.bpmSortFeedback !== "")
            return page.bpmSortFeedback;
        if (page.batchTagFeedback !== "")
            return page.batchTagFeedback;
        if (page.queueBatchFeedback !== "")
            return page.queueBatchFeedback;
        if (page.tracklistCopied)
            return qsTr("Copied");
        return "";
    }
    /// Active saved smart view id when viewing a saved filter preset.
    property string activeSavedViewId: ""
    property bool savingView: false
    property bool showQueryGuide: false
    property bool recapCopied: false
    property bool tracklistCopied: false
    property string historyExportStatus: ""
    property string dedupFeedback: ""
    property bool playlistBpmDesc: false
    property string bpmSortFeedback: ""
    property string queueBatchFeedback: ""
    property bool batchTagging: false
    property string batchTagFeedback: ""
    property int recapDays: 0 // 0 = All Time, 30 = Monthly, 7 = Weekly
    property string osuExportNotice: ""
    property bool osuExportNoticeError: false
    property int locatedFlashRow: -1
    property int listRevision: 0

    readonly property int currentTrackRow: {
        void page.listRevision;
        void LibraryModel.count;
        void LibraryModel.sortBy;
        void LibraryModel.sortDescending;
        void LibraryModel.scopeKind;
        void LibraryModel.scopeKey;
        void LibraryModel.filter;
        void LibraryModel.quickFilter;
        void PluginManager.activeOnlineTrackKey;
        if (!page.listActive || !PlaybackController.hasTrack)
            return -1;
        if (PlaybackController.currentPath !== "") {
            const localRow = LibraryModel.rowOfPath(PlaybackController.currentPath);
            if (localRow >= 0)
                return localRow;
        }
        if (PluginManager.activeOnlineTrackKey !== "")
            return LibraryModel.rowOfPath(PluginManager.activeOnlineTrackKey);
        return -1;
    }

    function locateCurrentTrack(): bool {
        if (!PlaybackController.hasTrack)
            return false;
        let row = PlaybackController.currentPath !== "" ? LibraryModel.rowOfPath(PlaybackController.currentPath) : -1;
        if (row < 0 && PluginManager.activeOnlineTrackKey !== "")
            row = LibraryModel.rowOfPath(PluginManager.activeOnlineTrackKey);
        if (row < 0 && LibraryModel.filter.trim() !== "") {
            LibraryModel.filter = "";
            row = PlaybackController.currentPath !== "" ? LibraryModel.rowOfPath(PlaybackController.currentPath) : -1;
            if (row < 0 && PluginManager.activeOnlineTrackKey !== "")
                row = LibraryModel.rowOfPath(PluginManager.activeOnlineTrackKey);
        }
        if (row < 0)
            return false;
        list.stopWheelSpring();
        list.positionViewAtIndex(row, ListView.Center);
        list.stopWheelSpring();
        list.currentIndex = row;
        page.locatedFlashRow = row;
        locatedFlashReset.restart();
        return true;
    }

    Timer {
        id: locatedFlashReset
        interval: 1600
        onTriggered: page.locatedFlashRow = -1
    }

    Timer {
        id: recapCopyReset
        interval: 1600
        onTriggered: page.recapCopied = false
    }
    Timer {
        id: tracklistCopyReset
        interval: 1600
        onTriggered: page.tracklistCopied = false
    }
    Timer {
        id: historyExportReset
        interval: 2200
        onTriggered: page.historyExportStatus = ""
    }
    Timer {
        id: dedupFeedbackReset
        interval: 2200
        onTriggered: page.dedupFeedback = ""
    }
    Timer {
        id: bpmSortFeedbackReset
        interval: 2200
        onTriggered: page.bpmSortFeedback = ""
    }
    Timer {
        id: queueBatchFeedbackReset
        interval: 1800
        onTriggered: page.queueBatchFeedback = ""
    }
    Timer {
        id: batchTagFeedbackReset
        interval: 2000
        onTriggered: page.batchTagFeedback = ""
    }
    readonly property bool sortable: LibraryModel.scopeKind === "" || LibraryModel.scopeKind === "loved"
        || LibraryModel.scopeKind === "artist" || LibraryModel.scopeKind === "osuCollection"

    signal back()
    signal playlistCreated(string id, string name)
    signal playlistRenamed(string name)
    signal playlistDeleted()
    signal exportPlaylistRequested(string id, string name)
    signal exportOsuCollectionRequested(string id, string name)
    signal savedViewCreated(string id, string name)
    signal savedViewDeleted()
    signal goToGroupRequested(string kind, string path)
    signal fileInfoRequested(string path, string title, string artist, string album, string source, string mapper, real bpm)
    signal customizeCategoriesRequested()

    function shortFolderChipLabel(path: string, musicFolders: var): string {
        const clean = path.replace(/\\/g, "/").replace(/\/+$/, "");
        const parts = clean.split("/").filter(p => p.length > 0);
        if (parts.length === 0)
            return path;
        const base = parts[parts.length - 1];
        let dup = 0;
        for (let i = 0; i < musicFolders.length; ++i) {
            const p = String(musicFolders[i].path ?? "").replace(/\\/g, "/").replace(/\/+$/, "");
            const ps = p.split("/").filter(x => x.length > 0);
            if (ps.length > 0 && ps[ps.length - 1].toLowerCase() === base.toLowerCase())
                dup += 1;
        }
        if (dup > 1 && parts.length >= 2)
            return parts[parts.length - 2] + "/" + base;
        return base;
    }

    readonly property var quickFilterItems: {
        const items = [{ id: "", label: qsTr("All") }];
        const h = LibraryModel.libraryHealth;
        const folders = LibraryModel.folderEntries;

        if (AppSettings.showFolderCategories) {
            // 1. Rhythm-game sources appear ONLY when the user's library actually contains tracks from them.
            if (Number(h.osuStableCount ?? 0) > 0)
                items.push({ id: "osu", label: "osu!" });
            if (Number(h.lazerCount ?? 0) > 0)
                items.push({ id: "lazer", label: "osu! lazer" });
            if (Number(h.malodyCount ?? 0) > 0)
                items.push({ id: "malody", label: "Malody" });
            if (Number(h.stepmaniaCount ?? 0) > 0)
                items.push({ id: "stepmania", label: "StepMania" });
            if (Number(h.quaverCount ?? 0) > 0)
                items.push({ id: "quaver", label: "Quaver" });
            if (Number(h.taikoCount ?? 0) > 0)
                items.push({ id: "taiko", label: "Taiko" });
            if (Number(h.gdCount ?? 0) > 0)
                items.push({ id: "gd", label: "Geometry Dash" });

            // 2. Plain music folders follow the directories added in Settings -> Library.
            const musicFolders = [];
            for (let i = 0; i < folders.length; ++i) {
                if (String(folders[i].kind ?? "") === "music")
                    musicFolders.push(folders[i]);
            }
            for (let i = 0; i < musicFolders.length; ++i) {
                const p = String(musicFolders[i].path ?? "");
                if (p !== "") {
                    items.push({ id: "dir:" + p, label: page.shortFolderChipLabel(p, musicFolders) });
                }
            }
        }

        // 3. Enabled built-in smart categories (configurable in Settings -> Library).
        const builtins = AppSettings.enabledBuiltinCategories;
        const hasBuiltin = function(id) {
            for (let i = 0; i < builtins.length; ++i) {
                if (builtins[i] === id)
                    return true;
            }
            return false;
        };
        if (hasBuiltin("lossless") && (Number(h.losslessCount ?? 0) > 0 || LibraryModel.quickFilter === "lossless"))
            items.push({ id: "lossless", label: qsTr("Lossless") });
        if (hasBuiltin("unheard"))
            items.push({ id: "unheard", label: qsTr("Unheard") });
        if (hasBuiltin("topRated"))
            items.push({ id: "topRated", label: qsTr("Rated 4★+") });
        if (hasBuiltin("highBpm"))
            items.push({ id: "highBpm", label: qsTr("180+ BPM") });
        if (hasBuiltin("visuals"))
            items.push({ id: "visuals", label: qsTr("Video / SB") });

        // 4. User-defined custom categories from Settings -> Library.
        const custom = AppSettings.customSongCategories;
        for (let i = 0; i < custom.length; ++i) {
            const c = custom[i];
            const cid = String(c.id ?? "");
            const cname = String(c.name ?? "");
            if (cid !== "" && cname !== "") {
                items.push({ id: "custom:" + cid, label: cname });
            }
        }
        return items;
    }

    Connections {
        target: AppSettings
        function onSongCategoriesChanged(): void {
            LibraryModel.refreshQuickFilter();
        }
    }

    function formatTotalDuration(seconds: real): string {
        if (!(seconds > 0))
            return "";
        const totalMin = Math.floor(seconds / 60);
        const hours = Math.floor(totalMin / 60);
        const mins = totalMin % 60;
        if (hours > 0)
            return qsTr("%1h %2m").arg(hours).arg(mins);
        if (totalMin > 0)
            return qsTr("%1 min").arg(totalMin);
        return qsTr("%1 s").arg(Math.round(seconds));
    }

    property real scopeOpacity: 1.0
    property real scopeSlideY: 0.0

    ParallelAnimation {
        id: scopeSwitchAnim
        NumberAnimation {
            target: page
            property: "scopeOpacity"
            from: 0.0
            to: 1.0
            duration: 200
            easing.type: Easing.BezierSpline
            easing.bezierCurve: Motion.easeStandard
        }
        NumberAnimation {
            target: page
            property: "scopeSlideY"
            from: 6.0
            to: 0.0
            duration: 220
            easing.type: Easing.BezierSpline
            easing.bezierCurve: Motion.easeStandard
        }
    }

    onTitleChanged: {
        renamingPlaylist = false;
        savingView = false;
        dedupFeedback = "";
        bpmSortFeedback = "";
        playlistBpmDesc = false;
        historyExportStatus = "";
        osuExportNotice = "";
        osuExportNoticeError = false;
        if (page.visible && !Motion.reduceMotion)
            scopeSwitchAnim.restart();
    }

    function suggestedViewName(): string {
        const q = LibraryModel.filter.trim();
        const qf = LibraryModel.quickFilter;
        let qfLabel = "";
        if (qf !== "") {
            const items = page.quickFilterItems;
            for (let i = 0; i < items.length; ++i) {
                if (items[i].id === qf) {
                    qfLabel = items[i].label;
                    break;
                }
            }
        }
        if (q !== "" && qfLabel !== "")
            return q + " · " + qfLabel;
        return q !== "" ? q : qfLabel;
    }

    function openTrackMenu(rowIndex: int, trackPath: string, trackTitle: string, trackArtist: string,
                           trackAlbum: string, trackSource: string, trackMapper: string, trackBpm: real,
                           px: real, py: real) {
        page.menuRow = rowIndex;
        page.menuPath = trackPath;
        page.menuTitle = trackTitle;
        page.menuArtist = trackArtist;
        page.menuAlbum = trackAlbum;
        page.menuSource = trackSource;
        page.menuMapper = trackMapper;
        page.menuBpm = trackBpm;
        page.menuX = px;
        page.menuY = py;
        menuFlick.contentY = 0;
        page.menuOpen = true;
    }

    Column {
        id: header
        x: Theme.spacing.s32
        y: Theme.spacing.s24
        width: page.width - 2 * Theme.spacing.s32
        spacing: Theme.spacing.s4
        opacity: page.scopeOpacity
        transform: Translate { y: page.scopeSlideY }

        Item {
            width: parent.width
            height: Math.max(titleRow.implicitHeight, headerActions.implicitHeight)

            Row {
                id: titleRow
                anchors.left: parent.left
                anchors.right: headerActions.left
                anchors.rightMargin: Theme.spacing.s16
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.spacing.s8
                clip: true

                IconButton {
                    anchors.verticalCenter: parent.verticalCenter
                    visible: page.showBack
                    iconName: "chevronLeft"
                    accessibleName: qsTr("Back")
                    onClicked: page.back()
                }
                Label {
                    anchors.verticalCenter: parent.verticalCenter
                    visible: !page.renamingPlaylist
                    width: Math.max(40, parent.width - (page.showBack ? 44 : 0))
                    text: page.title
                    family: page.titleFont
                    textStyle: Theme.typography.largeTitle
                    elide: Text.ElideRight
                }
                Rectangle {
                    visible: page.renamingPlaylist
                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.min(340, Math.max(160, parent.width - (page.showBack ? 44 : 0)))
                    height: 38
                    radius: Theme.radius.r8
                    color: Theme.color.surfaceSunken
                    border.width: 1.5
                    border.color: Theme.color.accent

                    TextInput {
                        id: renameInput
                        anchors.fill: parent
                        anchors.leftMargin: Theme.spacing.s12
                        anchors.rightMargin: Theme.spacing.s12
                        verticalAlignment: Text.AlignVCenter
                        color: Theme.color.labelPrimary
                        selectionColor: Theme.color.fillSelected
                        selectedTextColor: Theme.color.labelPrimary
                        font.family: Fonts.uiFamily
                        font.pixelSize: Theme.typography.title2.size
                        font.weight: Theme.typography.title2.weight
                        selectByMouse: true
                        clip: true

                        function commitRename() {
                            const nextName = text.trim();
                            page.renamingPlaylist = false;
                            if (nextName !== "" && nextName !== page.title) {
                                UserLibrary.renamePlaylist(LibraryModel.scopeKey, nextName);
                                page.playlistRenamed(nextName);
                            }
                        }

                        Keys.onReturnPressed: commitRename()
                        Keys.onEnterPressed: commitRename()
                        Keys.onEscapePressed: page.renamingPlaylist = false
                    }
                }
            }

            Row {
                id: headerActions
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.spacing.s8

                Button {
                    visible: LibraryModel.count > 0 && !page.renamingPlaylist
                    variant: "primary"
                    iconName: "play"
                    text: qsTr("Play")
                    onClicked: list.playRowAt(0, LibraryModel.pathAt(0))
                }
                Button {
                    visible: LibraryModel.count > 1 && !page.renamingPlaylist
                    variant: "secondary"
                    iconName: "shuffle"
                    text: qsTr("Shuffle")
                    onClicked: PlaybackController.playShuffledFromLibrary(LibraryModel)
                }
                Button {
                    visible: page.currentTrackRow >= 0 && !page.renamingPlaylist
                    variant: "secondary"
                    iconName: "locate"
                    text: qsTr("Locate")
                    Accessible.name: qsTr("Jump to currently playing song")
                    onClicked: page.locateCurrentTrack()
                }
                LoveButton {
                    visible: LibraryModel.scopeKind === "album" || LibraryModel.scopeKind === "artist"
                    anchors.verticalCenter: parent.verticalCenter
                    iconSize: 20
                    iconColor: Theme.color.labelSecondary
                    hoverColor: Theme.color.fillHover
                    loved: UserLibrary.revision >= 0
                        && UserLibrary.isGroupLoved(LibraryModel.scopeKind, LibraryModel.scopeKey)
                    onToggled: UserLibrary.toggleGroupLove(LibraryModel.scopeKind, LibraryModel.scopeKey)
                }
                Button {
                    visible: LibraryModel.scopeKind === "osuCollection" && !page.renamingPlaylist
                    variant: "secondary"
                    iconName: "playlist"
                    text: qsTr("Copy to Playlist")
                    onClicked: {
                        const tracks = LibraryModel.osuCollectionTrackPaths(LibraryModel.scopeKey);
                        const id = UserLibrary.createPlaylist(LibraryModel.scopeName, tracks);
                        if (id !== "")
                            page.playlistCreated(id, LibraryModel.scopeName);
                    }
                }
                Button {
                    visible: LibraryModel.count > 0 && !page.renamingPlaylist && page.width >= 760
                        && (LibraryModel.scopeKind !== "" || LibraryModel.filter.trim() !== "" || LibraryModel.quickFilter !== "")
                    variant: "secondary"
                    iconName: "queue"
                    text: page.queueBatchFeedback !== "" ? page.queueBatchFeedback : qsTr("+ Queue")
                    Accessible.name: qsTr("Append all visible songs to Up Next queue")
                    onClicked: {
                        const n = PlaybackController.enqueueAllFromLibrary(LibraryModel);
                        if (n > 0) {
                            page.queueBatchFeedback = qsTr("Queued %1").arg(n);
                            queueBatchFeedbackReset.restart();
                        }
                    }
                }
                Button {
                    visible: LibraryModel.scopeKind !== "playlist" && LibraryModel.scopeKind !== "osuCollection"
                        && LibraryModel.count > 0 && !page.renamingPlaylist && !page.batchTagging && page.width >= 880
                        && (LibraryModel.scopeKind !== "" || LibraryModel.filter.trim() !== "" || LibraryModel.quickFilter !== "")
                    variant: "secondary"
                    iconName: "playlist"
                    text: qsTr("Save Playlist")
                    Accessible.name: qsTr("Create a new playlist from all visible songs")
                    onClicked: {
                        const tracks = LibraryModel.sortedVisiblePaths(LibraryModel.sortBy, LibraryModel.sortDescending);
                        const plName = LibraryModel.scopeKind !== "" ? page.title : page.suggestedViewName();
                        const id = UserLibrary.createPlaylist(plName, tracks);
                        if (id !== "")
                            page.playlistCreated(id, plName);
                    }
                }
                Rectangle {
                    visible: page.batchTagging
                    anchors.verticalCenter: parent.verticalCenter
                    width: 148
                    height: 30
                    radius: Theme.radius.r8
                    color: Theme.color.surfaceSunken
                    border.width: 1.5
                    border.color: Theme.color.accent

                    TextInput {
                        id: batchTagInput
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

                        Label {
                            visible: batchTagInput.text.length === 0
                            anchors.fill: parent
                            verticalAlignment: Text.AlignVCenter
                            text: qsTr("#tag + Enter")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelTertiary
                        }

                        function commitBatchTag() {
                            const tag = text.trim();
                            page.batchTagging = false;
                            if (tag === "")
                                return;
                            const paths = LibraryModel.sortedVisiblePaths(LibraryModel.sortBy, LibraryModel.sortDescending);
                            const n = UserLibrary.addTagToTracks(paths, tag);
                            page.batchTagFeedback = n > 0 ? qsTr("Tagged %1").arg(n) : qsTr("Already tagged");
                            batchTagFeedbackReset.restart();
                        }

                        Keys.onReturnPressed: commitBatchTag()
                        Keys.onEnterPressed: commitBatchTag()
                        Keys.onEscapePressed: page.batchTagging = false
                    }
                }
                Button {
                    visible: LibraryModel.scopeKind === "playlist" && page.renamingPlaylist
                    variant: "primary"
                    text: qsTr("Save")
                    onClicked: renameInput.commitRename()
                }
                Button {
                    visible: page.activeSavedViewId !== "" && !page.renamingPlaylist
                    variant: "plain"
                    text: qsTr("Delete View")
                    onClicked: {
                        UserLibrary.deleteSmartView(page.activeSavedViewId);
                        page.savedViewDeleted();
                    }
                }
                IconButton {
                    id: headerMoreBtn
                    visible: page.hasHeaderOverflowActions && !page.renamingPlaylist
                    anchors.verticalCenter: parent.verticalCenter
                    width: 34
                    height: 34
                    iconName: "more"
                    iconSize: 18
                    iconColor: page.headerMenuOpen ? Theme.color.accent : Theme.color.labelPrimary
                    highlighted: page.headerMenuOpen
                    accessibleName: qsTr("More actions")
                    onClicked: page.headerMenuOpen = !page.headerMenuOpen
                }
            }
        }

        Item {
            width: parent.width
            height: Math.max(countLabel.implicitHeight, sortRow.implicitHeight)

            Label {
                id: countLabel
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                text: {
                    const filtered = LibraryModel.filter.trim() !== "" || (LibraryModel.scopeKind === "" && LibraryModel.quickFilter !== "");
                    const count = filtered
                        ? qsTr("%n matching songs", "", LibraryModel.count)
                        : qsTr("%n songs", "", LibraryModel.scopeKind !== "" ? LibraryModel.count : LibraryModel.totalCount);
                    const dur = page.formatTotalDuration(LibraryModel.totalDurationSeconds);
                    let base = dur !== "" ? (count + " · " + dur) : count;
                    if (LibraryModel.count > 0 && LibraryModel.visibleLosslessPercent > 0)
                        base += " · " + qsTr("%1% lossless").arg(LibraryModel.visibleLosslessPercent);
                    if (LibraryModel.count > 0 && LibraryModel.visibleAverageBpm > 0)
                        base += " · " + qsTr("~%1 BPM").arg(LibraryModel.visibleAverageBpm);
                    return LibraryModel.scanning ? base + " · " + qsTr("Updating…") : base;
                }
                textStyle: Theme.typography.callout
                tabularNumbers: true
                color: Theme.color.labelSecondary
            }

            Rectangle {
                id: headerFeedbackPill
                opacity: page.headerFeedbackText !== "" ? 1.0 : 0.0
                visible: opacity > 0.01
                anchors.left: countLabel.right
                anchors.leftMargin: Theme.spacing.s8
                anchors.verticalCenter: parent.verticalCenter
                width: feedbackPillLbl.implicitWidth + Theme.spacing.s12
                height: 20
                radius: 10
                color: Theme.color.fillSelected

                Behavior on opacity {
                    NumberAnimation {
                        duration: Motion.reduceMotion ? 0 : Motion.durationShort
                        easing.type: Easing.BezierSpline
                        easing.bezierCurve: Motion.easeStandard
                    }
                }

                Label {
                    id: feedbackPillLbl
                    anchors.centerIn: parent
                    text: page.headerFeedbackText
                    textStyle: Theme.typography.captionStrong
                    color: Theme.color.accent
                }
            }

            Row {
                id: sortRow
                visible: page.sortable && LibraryModel.count > 1
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.spacing.s4

                Repeater {
                    model: [
                        { id: "title", label: qsTr("Title") },
                        { id: "artist", label: qsTr("Artist") },
                        { id: "duration", label: qsTr("Duration") },
                        { id: "bpm", label: qsTr("BPM") },
                        { id: "stars", label: qsTr("Stars") },
                        { id: "rating", label: qsTr("Rating") },
                        { id: "plays", label: qsTr("Plays") },
                        { id: "added", label: qsTr("Added") }
                    ]

                    delegate: Rectangle {
                        id: sortChip
                        required property var modelData
                        readonly property bool active: LibraryModel.sortBy === modelData.id

                        width: sortChipLabel.implicitWidth + 2 * Theme.spacing.s8
                        height: 24
                        radius: Theme.radius.r8
                        color: active ? Theme.color.fillSelected
                            : sortArea.containsMouse ? Theme.color.fillHover : "transparent"

                        Label {
                            id: sortChipLabel
                            anchors.centerIn: parent
                            text: sortChip.active
                                ? sortChip.modelData.label + (LibraryModel.sortDescending ? " ↓" : " ↑")
                                : sortChip.modelData.label
                            textStyle: sortChip.active ? Theme.typography.captionStrong : Theme.typography.caption
                            color: sortChip.active ? Theme.color.accent : Theme.color.labelSecondary
                        }

                        MouseArea {
                            id: sortArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: LibraryModel.sortBy = sortChip.modelData.id
                        }
                    }
                }
            }
        }

        Rectangle {
            visible: page.osuExportNotice !== ""
            width: parent.width
            height: noticeRow.implicitHeight + Theme.spacing.s8 * 2
            radius: Theme.radius.r8
            color: page.osuExportNoticeError ? Theme.color.surfaceSunken : Theme.color.fillSelected

            Row {
                id: noticeRow
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.leftMargin: Theme.spacing.s12
                anchors.rightMargin: Theme.spacing.s8
                spacing: Theme.spacing.s8

                Label {
                    anchors.verticalCenter: parent.verticalCenter
                    width: parent.width - noticeDismiss.width - Theme.spacing.s8
                    wrapMode: Text.WordWrap
                    elide: Text.ElideNone
                    text: page.osuExportNotice
                    textStyle: Theme.typography.caption
                    color: page.osuExportNoticeError ? Theme.color.accent : Theme.color.labelPrimary
                }

                IconButton {
                    id: noticeDismiss
                    anchors.verticalCenter: parent.verticalCenter
                    width: 24
                    height: 24
                    iconSize: 12
                    iconName: "close"
                    iconColor: Theme.color.labelSecondary
                    accessibleName: qsTr("Dismiss notice")
                    onClicked: page.osuExportNotice = ""
                }
            }
        }

        // Artist Biography & Profile banner when viewing an Artist detail page (Wikipedia + MusicBrainz + Plugins)
        Rectangle {
            id: artistBanner
            visible: LibraryModel.scopeKind === "artist" && page.title.trim() !== ""
            width: parent.width
            height: artistBannerCol.implicitHeight + 2 * Theme.spacing.s12
            radius: Theme.radius.r12
            color: Theme.color.surfaceSunken

            readonly property var info: (UserLibrary.revision >= 0 && LibraryModel.scopeKind === "artist")
                ? UserLibrary.artistInfo(page.title)
                : ({})

            Column {
                id: artistBannerCol
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: Theme.spacing.s12
                spacing: Theme.spacing.s8

                Row {
                    width: parent.width
                    spacing: Theme.spacing.s12

                    Rectangle {
                        visible: String(artistBanner.info.imageUrl ?? "") !== ""
                        width: 56
                        height: 56
                        radius: 28
                        color: Theme.color.surfaceRaised
                        clip: true
                        anchors.verticalCenter: parent.verticalCenter

                        Image {
                            anchors.fill: parent
                            source: String(artistBanner.info.imageUrl ?? "")
                            fillMode: Image.PreserveAspectCrop
                            asynchronous: true
                        }
                    }

                    Column {
                        width: parent.width
                            - (String(artistBanner.info.imageUrl ?? "") !== "" ? (56 + Theme.spacing.s12) : 0)
                            - artistFetchBtn.width - Theme.spacing.s12
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s4

                        Label {
                            width: parent.width
                            text: {
                                if (!Boolean(artistBanner.info.hasInfo))
                                    return qsTr("Fetch public artist biography, tags and portrait on demand.");
                                let parts = [];
                                const c = String(artistBanner.info.country ?? "");
                                const y = String(artistBanner.info.activeYears ?? "");
                                const t = String(artistBanner.info.tags ?? "");
                                if (c !== "") parts.push(c);
                                if (y !== "") parts.push(y);
                                if (t !== "") parts.push(t);
                                return parts.length > 0 ? parts.join(" · ") : qsTr("Artist profile cached");
                            }
                            textStyle: Theme.typography.captionStrong
                            color: Boolean(artistBanner.info.hasInfo) ? Theme.color.accent : Theme.color.labelSecondary
                            elide: Text.ElideRight
                        }

                        Label {
                            visible: Boolean(artistBanner.info.hasInfo)
                                && String(artistBanner.info.bio ?? "") !== ""
                            width: parent.width
                            wrapMode: Text.WordWrap
                            maximumLineCount: 3
                            elide: Text.ElideRight
                            text: String(artistBanner.info.bio ?? "")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelPrimary
                        }
                    }

                    Button {
                        id: artistFetchBtn
                        anchors.verticalCenter: parent.verticalCenter
                        variant: "secondary"
                        height: 30
                        enabled: !OnlineEnrichmentClient.artistFetching
                        text: OnlineEnrichmentClient.artistFetching
                            ? qsTr("Fetching…")
                            : (Boolean(artistBanner.info.hasInfo) ? qsTr("Refresh Info") : qsTr("Fetch Artist Info"))
                        onClicked: OnlineEnrichmentClient.fetchArtistInfo(
                            page.title,
                            LanguageManager.effectiveLanguage,
                            UserLibrary,
                            PluginManager)
                    }
                }

                Label {
                    visible: OnlineEnrichmentClient.artistError !== ""
                    width: parent.width
                    wrapMode: Text.WordWrap
                    text: OnlineEnrichmentClient.artistError
                    textStyle: Theme.typography.caption
                    color: Theme.color.labelSecondary
                }
            }
        }

        // Listening Insights / Weekly & Monthly Recap strip on History & Most Played (FEATURE_MATRIX §6)
        Rectangle {
            id: recapCard
            visible: LibraryModel.scopeKind === "history" || LibraryModel.scopeKind === "mostPlayed"
            width: parent.width
            height: recapCol.implicitHeight + Theme.spacing.s12 * 2
            radius: Theme.radius.r12
            color: Theme.color.surfaceSunken

            // Re-evaluate automatically whenever playCountChanged (via listeningStats) or recapDays changes.
            readonly property var st: {
                void UserLibrary.listeningStats;
                return UserLibrary.listeningStatsForDays(page.recapDays);
            }

            Column {
                id: recapCol
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.margins: Theme.spacing.s12
                spacing: Theme.spacing.s12

                Item {
                    width: parent.width
                    height: Math.max(recapPeriodControl.implicitHeight, recapActionsRow.implicitHeight)

                    SegmentedControl {
                        id: recapPeriodControl
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        segmentWidth: 74
                        options: [qsTr("All Time"), qsTr("30 Days"), qsTr("7 Days")]
                        currentIndex: page.recapDays === 30 ? 1 : page.recapDays === 7 ? 2 : 0
                        onActivated: index => {
                            const periods = [0, 30, 7];
                            page.recapDays = periods[index];
                        }
                    }

                    Row {
                        id: recapActionsRow
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s8

                        Button {
                            variant: "secondary"
                            text: page.historyExportStatus !== "" ? page.historyExportStatus : qsTr("Export .csv")
                            Accessible.name: qsTr("Export timestamped listening history archive as CSV")
                            onClicked: {
                                historyExportDialogLoader.source = "";
                                historyExportDialogLoader.setSource("HistoryExportFileDialog.qml");
                            }
                        }

                        Button {
                            id: copyRecapBtn
                            variant: "secondary"
                            text: page.recapCopied ? qsTr("Copied") : qsTr("Copy Recap")
                            onClicked: {
                                UserLibrary.copyListeningRecapForDays(page.recapDays, LibraryModel.visibleTrackMetadata());
                                page.recapCopied = true;
                                recapCopyReset.restart();
                            }
                        }
                    }
                }

                Row {
                    id: recapMetrics
                    spacing: Theme.spacing.s20

                    Repeater {
                        model: [
                            { label: qsTr("Total Plays"), value: String(Number(recapCard.st.totalPlays ?? 0)) },
                            { label: qsTr("Songs Played"), value: String(Number(recapCard.st.uniquePlayed ?? 0)) },
                            { label: qsTr("Active Days"), value: String(Number(recapCard.st.activeDays ?? 0)) },
                            { label: qsTr("Streak"), value: qsTr("%1 d").arg(Number(recapCard.st.streakDays ?? 0)) },
                            { label: qsTr("Loved"), value: String(Number(recapCard.st.lovedCount ?? 0)) },
                            { label: qsTr("Rated"), value: String(Number(recapCard.st.ratedCount ?? 0)) }
                        ]

                        delegate: Column {
                            id: statCol
                            required property var modelData
                            spacing: Theme.spacing.s2

                            Label {
                                text: statCol.modelData.label
                                textStyle: Theme.typography.caption
                                color: Theme.color.labelSecondary
                            }
                            Label {
                                text: statCol.modelData.value
                                textStyle: Theme.typography.headline
                                tabularNumbers: true
                            }
                        }
                    }
                }

                // 24-Hour Listening Activity Clock Histogram (Opus Exclusive)
                Column {
                    visible: Number(recapCard.st.maxHourPlays ?? 0) > 0
                    width: parent.width
                    spacing: Theme.spacing.s4

                    Item {
                        width: parent.width
                        height: clockTitleLbl.implicitHeight

                        Label {
                            id: clockTitleLbl
                            anchors.left: parent.left
                            text: qsTr("24-Hour Listening Clock")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelSecondary
                        }
                        Label {
                            anchors.right: parent.right
                            readonly property int pk: Number(recapCard.st.peakHour ?? -1)
                            visible: pk >= 0
                            text: pk >= 0
                                ? qsTr("Peak: %1:00").arg(pk < 10 ? ("0" + pk) : String(pk))
                                : ""
                            textStyle: Theme.typography.captionStrong
                            tabularNumbers: true
                            color: Theme.color.accent
                        }
                    }

                    Row {
                        id: hourBarRow
                        width: parent.width
                        height: 36
                        spacing: 3

                        Repeater {
                            model: recapCard.st.hourlyPlays || []

                            delegate: Item {
                                id: hSlot
                                required property int index
                                required property var modelData
                                readonly property int plays: Number(hSlot.modelData)
                                readonly property real ratio: Math.max(0.0, Math.min(1.0, plays / Math.max(1, Number(recapCard.st.maxHourPlays ?? 1))))
                                readonly property bool isPeak: hSlot.index === Number(recapCard.st.peakHour ?? -1) && plays > 0

                                width: Math.max(4, (hourBarRow.width - 23 * hourBarRow.spacing) / 24)
                                height: hourBarRow.height

                                Rectangle {
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.bottom: parent.bottom
                                    height: hSlot.plays > 0 ? Math.max(4, Math.round(hSlot.height * hSlot.ratio)) : 2
                                    radius: 2
                                    color: hSlot.isPeak ? Theme.color.accent
                                        : (hSlot.plays > 0 ? Theme.color.labelSecondary : Theme.color.separator)
                                    opacity: hSlot.isPeak ? 1.0 : (hSlot.plays > 0 ? 0.55 : 0.45)
                                }
                            }
                        }
                    }

                    Item {
                        width: parent.width
                        height: hTick0.implicitHeight

                        Label {
                            id: hTick0
                            anchors.left: parent.left
                            text: "00:00"
                            textStyle: Theme.typography.micro
                            tabularNumbers: true
                            color: Theme.color.labelTertiary
                        }
                        Label {
                            x: parent.width * 0.25 - width / 2
                            text: "06:00"
                            textStyle: Theme.typography.micro
                            tabularNumbers: true
                            color: Theme.color.labelTertiary
                        }
                        Label {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: "12:00"
                            textStyle: Theme.typography.micro
                            tabularNumbers: true
                            color: Theme.color.labelTertiary
                        }
                        Label {
                            x: parent.width * 0.75 - width / 2
                            text: "18:00"
                            textStyle: Theme.typography.micro
                            tabularNumbers: true
                            color: Theme.color.labelTertiary
                        }
                        Label {
                            anchors.right: parent.right
                            text: "23:00"
                            textStyle: Theme.typography.micro
                            tabularNumbers: true
                            color: Theme.color.labelTertiary
                        }
                    }
                }
            }
        }

        // Dynamic folder-following & customizable quick filter strip on the main Songs page
        Flow {
            width: parent.width
            topPadding: Theme.spacing.s8
            spacing: Theme.spacing.s8
            visible: LibraryModel.scopeKind === ""

            Repeater {
                model: page.quickFilterItems

                delegate: Rectangle {
                    id: qfChip
                    required property var modelData
                    readonly property bool active: LibraryModel.quickFilter === modelData.id

                    width: qfLabel.implicitWidth + 2 * Theme.spacing.s12
                    height: 26
                    radius: height / 2
                    color: active ? Theme.color.fillSelected
                        : qfArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceSunken

                    Label {
                        id: qfLabel
                        anchors.centerIn: parent
                        text: qfChip.modelData.label
                        textStyle: qfChip.active ? Theme.typography.captionStrong : Theme.typography.caption
                        color: qfChip.active ? Theme.color.accent : Theme.color.labelSecondary
                    }
                    MouseArea {
                        id: qfArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: LibraryModel.quickFilter = qfChip.modelData.id
                    }
                }
            }

            // Quick jump to Settings -> Library to toggle built-ins or add custom categories
            Rectangle {
                width: manageCatRow.implicitWidth + 2 * Theme.spacing.s12
                height: 26
                radius: height / 2
                color: manageCatArea.containsMouse ? Theme.color.fillHover : "transparent"
                border.width: 1
                border.color: Theme.color.separator

                Row {
                    id: manageCatRow
                    anchors.centerIn: parent
                    spacing: Theme.spacing.s4

                    Icon {
                        anchors.verticalCenter: parent.verticalCenter
                        name: "plus"
                        size: 12
                        color: Theme.color.labelSecondary
                    }
                    Label {
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Categories")
                        textStyle: Theme.typography.caption
                        color: Theme.color.labelSecondary
                    }
                }

                MouseArea {
                    id: manageCatArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: page.customizeCategoriesRequested()
                }
            }

            // Personal #tag quick-filter pills (appears automatically once the user adds personal tags)
            Repeater {
                model: {
                    void UserLibrary.revision;
                    const tags = UserLibrary.allTags();
                    return tags.length > 12 ? tags.slice(0, 12) : tags;
                }

                delegate: Rectangle {
                    id: tagFilterChip
                    required property string modelData
                    readonly property string token: "#" + tagFilterChip.modelData
                    readonly property bool active: LibraryModel.filter.trim().toLowerCase() === tagFilterChip.token.toLowerCase()

                    width: tagChipLabel.implicitWidth + 2 * Theme.spacing.s12
                    height: 26
                    radius: height / 2
                    color: active ? Theme.color.fillSelected
                        : tagChipArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceSunken
                    border.width: active ? 1 : 0
                    border.color: Theme.color.accent

                    Label {
                        id: tagChipLabel
                        anchors.centerIn: parent
                        text: tagFilterChip.token
                        textStyle: tagFilterChip.active ? Theme.typography.captionStrong : Theme.typography.caption
                        color: tagFilterChip.active ? Theme.color.accent : Theme.color.labelSecondary
                    }
                    MouseArea {
                        id: tagChipArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: LibraryModel.filter = tagFilterChip.active ? "" : tagFilterChip.token
                    }
                }
            }

            // Save active filter/search/sort combination as a pinned Smart View
            Rectangle {
                id: saveViewPill
                readonly property bool hasActiveFilter: LibraryModel.filter.trim() !== "" || LibraryModel.quickFilter !== ""
                visible: hasActiveFilter && page.activeSavedViewId === "" && !page.savingView
                width: saveViewLabel.implicitWidth + 2 * Theme.spacing.s12
                height: 26
                radius: height / 2
                color: saveViewArea.containsMouse ? Theme.color.fillSelected : "transparent"
                border.width: 1
                border.color: Theme.color.accent

                Label {
                    id: saveViewLabel
                    anchors.centerIn: parent
                    text: qsTr("+ Save View")
                    textStyle: Theme.typography.captionStrong
                    color: Theme.color.accent
                }

                MouseArea {
                    id: saveViewArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        saveViewInput.text = page.suggestedViewName();
                        page.savingView = true;
                        saveViewInput.forceActiveFocus();
                        saveViewInput.selectAll();
                    }
                }
            }

            Rectangle {
                visible: page.savingView && page.activeSavedViewId === ""
                width: 176
                height: 26
                radius: height / 2
                color: Theme.color.surfaceSunken
                border.width: 1.5
                border.color: Theme.color.accent

                TextInput {
                    id: saveViewInput
                    anchors.fill: parent
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.rightMargin: Theme.spacing.s12
                    verticalAlignment: TextInput.AlignVCenter
                    color: Theme.color.labelPrimary
                    selectionColor: Theme.color.fillSelected
                    selectedTextColor: Theme.color.labelPrimary
                    font.family: Fonts.uiFamily
                    font.pixelSize: Theme.typography.caption.size
                    selectByMouse: true
                    clip: true

                    function commitSaveView() {
                        const viewName = text.trim();
                        page.savingView = false;
                        if (viewName === "")
                            return;
                        const id = UserLibrary.saveSmartView(
                            viewName, LibraryModel.filter, LibraryModel.quickFilter,
                            LibraryModel.sortBy, LibraryModel.sortDescending);
                        if (id !== "")
                            page.savedViewCreated(id, viewName);
                    }

                    Keys.onReturnPressed: commitSaveView()
                    Keys.onEnterPressed: commitSaveView()
                    Keys.onEscapePressed: page.savingView = false
                }
            }

            // Read-only smart deduplicate view toggle: hides lower-quality duplicate copies (Opus Exclusive)
            Rectangle {
                id: hideDupsToggle
                width: hideDupsLbl.implicitWidth + 2 * Theme.spacing.s12
                height: 26
                radius: height / 2
                color: LibraryModel.hideDuplicates ? Theme.color.fillSelected
                    : hideDupsArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceSunken
                border.width: LibraryModel.hideDuplicates ? 1 : 0
                border.color: Theme.color.accent

                Label {
                    id: hideDupsLbl
                    anchors.centerIn: parent
                    text: LibraryModel.hideDuplicates ? qsTr("Dups Hidden") : qsTr("Hide Dups")
                    textStyle: LibraryModel.hideDuplicates ? Theme.typography.captionStrong : Theme.typography.caption
                    color: LibraryModel.hideDuplicates ? Theme.color.accent : Theme.color.labelSecondary
                }
                MouseArea {
                    id: hideDupsArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: LibraryModel.hideDuplicates = !LibraryModel.hideDuplicates
                }
            }

            // Toggle SmartQuery syntax cheat sheet (Opus Exclusive)
            Rectangle {
                id: queryGuideToggle
                width: queryGuideLbl.implicitWidth + 2 * Theme.spacing.s12
                height: 26
                radius: height / 2
                color: page.showQueryGuide ? Theme.color.fillSelected
                    : queryGuideArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceSunken
                border.width: page.showQueryGuide ? 1 : 0
                border.color: Theme.color.accent

                Label {
                    id: queryGuideLbl
                    anchors.centerIn: parent
                    text: page.showQueryGuide ? qsTr("Hide Syntax") : qsTr("Syntax ?")
                    textStyle: page.showQueryGuide ? Theme.typography.captionStrong : Theme.typography.caption
                    color: page.showQueryGuide ? Theme.color.accent : Theme.color.labelSecondary
                }
                MouseArea {
                    id: queryGuideArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: page.showQueryGuide = !page.showQueryGuide
                }
            }

            // One-click reset whenever any search query, quick filter, or Hide Dups mode is active
            Rectangle {
                id: clearFiltersPill
                visible: LibraryModel.filter.trim() !== "" || LibraryModel.quickFilter !== "" || LibraryModel.hideDuplicates
                width: clearFiltersLbl.implicitWidth + 2 * Theme.spacing.s12
                height: 26
                radius: height / 2
                color: clearFiltersArea.containsMouse ? Theme.color.fillSelected : "transparent"
                border.width: 1
                border.color: Theme.color.separator

                Label {
                    id: clearFiltersLbl
                    anchors.centerIn: parent
                    text: qsTr("× Clear Filters")
                    textStyle: Theme.typography.caption
                    color: Theme.color.labelSecondary
                }
                MouseArea {
                    id: clearFiltersArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        LibraryModel.filter = "";
                        LibraryModel.quickFilter = "";
                        LibraryModel.hideDuplicates = false;
                    }
                }
            }
        }

        // Expandable SmartQuery Cheat Sheet: click any token to run it immediately.
        Rectangle {
            id: queryGuideCard
            visible: page.showQueryGuide && LibraryModel.scopeKind === ""
            width: parent.width
            height: queryGuideCol.implicitHeight + 2 * Theme.spacing.s12
            radius: Theme.radius.r12
            color: Theme.color.surfaceSunken
            border.width: 1
            border.color: Theme.color.separator

            Column {
                id: queryGuideCol
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.margins: Theme.spacing.s12
                spacing: Theme.spacing.s8

                Label {
                    width: parent.width
                    wrapMode: Text.WordWrap
                    elide: Text.ElideNone
                    text: qsTr("SmartQuery syntax — combine space-separated tokens, prefix with − to exclude, or click an example:")
                    textStyle: Theme.typography.caption
                    color: Theme.color.labelSecondary
                }

                Flow {
                    width: parent.width
                    spacing: Theme.spacing.s8

                    Repeater {
                        model: [
                            { q: "bpm:180..220", desc: qsTr("BPM range") },
                            { q: "sr:>=5", desc: qsTr("5★+ beatmaps") },
                            { q: "mode:mania", desc: qsTr("osu!mania") },
                            { q: "dur:>=5m", desc: qsTr("5 min+") },
                            { q: "size:>20mb", desc: qsTr("Large file") },
                            { q: "rating:>=4", desc: qsTr("My rating 4★+") },
                            { q: "is:lossless", desc: qsTr("Lossless") },
                            { q: "is:unheard", desc: qsTr("Unheard") },
                            { q: "has:video", desc: qsTr("Has video") },
                            { q: "has:rates", desc: qsTr("Rate packs") },
                            { q: "is:cue", desc: qsTr("CUE tracks") },
                            { q: "plays:>=5", desc: qsTr("Frequent") },
                            { q: "added:30d", desc: qsTr("Last 30 days") },
                            { q: "folder:ost", desc: qsTr("By folder") },
                            { q: "no:art", desc: qsTr("Missing cover") },
                            { q: "-source:osu", desc: qsTr("Exclude osu!") }
                        ]

                        delegate: Rectangle {
                            id: exChip
                            required property var modelData
                            readonly property bool active: LibraryModel.filter.trim() === modelData.q

                            width: exRow.implicitWidth + 2 * Theme.spacing.s12
                            height: 26
                            radius: Theme.radius.r8
                            color: active ? Theme.color.fillSelected
                                : exArea.containsMouse ? Theme.color.fillHover : Theme.color.bgWindow
                            border.width: 1
                            border.color: active ? Theme.color.accent : Theme.color.separator

                            Row {
                                id: exRow
                                anchors.centerIn: parent
                                spacing: Theme.spacing.s8

                                Label {
                                    text: exChip.modelData.q
                                    textStyle: Theme.typography.captionStrong
                                    color: exChip.active ? Theme.color.accent : Theme.color.labelPrimary
                                }
                                Label {
                                    text: exChip.modelData.desc
                                    textStyle: Theme.typography.micro
                                    color: Theme.color.labelTertiary
                                }
                            }
                            MouseArea {
                                id: exArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: LibraryModel.filter = exChip.active ? "" : exChip.modelData.q
                            }
                        }
                    }
                }
            }
        }
    }

    OpusListView {
        id: list
        anchors.top: header.bottom
        anchors.topMargin: Theme.spacing.s16
        anchors.left: parent.left
        anchors.leftMargin: Theme.spacing.s16
        anchors.right: parent.right
        anchors.rightMargin: Theme.spacing.s16
        anchors.bottom: parent.bottom
        bottomMargin: page.bottomInset
        opacity: page.scopeOpacity
        transform: Translate { y: page.scopeSlideY }
        model: page.listActive ? LibraryModel : null
        currentIndex: -1
        activeFocusOnTab: true
        // A new or refiltered list starts with nothing selected (ListView would pick row 0).
        onModelChanged: {
            currentIndex = -1;
            cancelPlaylistDrag();
        }

        readonly property bool playlistReorderable: LibraryModel.scopeKind === "playlist"
            && LibraryModel.count > 1 && LibraryModel.filter.trim() === ""
        readonly property real rowStride: AppSettings.compactList ? 40 : 52
        property int dragFromIndex: -1
        property int dragToIndex: -1
        property string dragPath: ""
        property string dragTitle: ""
        property string dragArtist: ""
        property url dragArtwork
        property real dragPointerY: 0

        function cancelPlaylistDrag() {
            dragFromIndex = -1;
            dragToIndex = -1;
            dragPath = "";
            dragTitle = "";
            dragArtist = "";
            dragArtwork = "";
        }

        function updatePlaylistDrag(sceneY: real) {
            if (dragFromIndex < 0)
                return;
            const localPt = list.mapFromItem(null, 0, sceneY);
            dragPointerY = Math.max(0, Math.min(list.height, localPt.y));
            const contentYPos = list.contentY + dragPointerY;
            const rawIdx = Math.floor(contentYPos / list.rowStride);
            dragToIndex = Math.max(0, Math.min(LibraryModel.count - 1, rawIdx));
        }

        function finishPlaylistDrag() {
            const from = dragFromIndex;
            const to = dragToIndex;
            const path = dragPath;
            cancelPlaylistDrag();
            if (from >= 0 && to >= 0 && from !== to && path !== "") {
                UserLibrary.moveTrackInPlaylist(LibraryModel.scopeKey, path, to - from);
                list.currentIndex = to;
            }
        }

        Timer {
            id: dragAutoScroll
            interval: 16
            repeat: true
            running: list.dragFromIndex >= 0
            onTriggered: {
                const edge = 44;
                const maxY = Math.max(0, list.contentHeight - list.height + list.bottomMargin);
                let delta = 0;
                if (list.dragPointerY < edge) {
                    delta = -((edge - list.dragPointerY) / edge) * 14;
                } else if (list.dragPointerY > list.height - edge) {
                    delta = ((list.dragPointerY - (list.height - edge)) / edge) * 14;
                }
                if (delta !== 0) {
                    list.contentY = Math.max(0, Math.min(maxY, list.contentY + delta));
                    const rawIdx = Math.floor((list.contentY + list.dragPointerY) / list.rowStride);
                    list.dragToIndex = Math.max(0, Math.min(LibraryModel.count - 1, rawIdx));
                }
            }
        }

        // Smooth glowing drop insertion indicator inside the list viewport
        Item {
            id: dropIndicator
            parent: list.contentItem
            z: 9
            visible: list.dragFromIndex >= 0 && list.dragToIndex >= 0 && list.dragToIndex !== list.dragFromIndex
            x: Theme.spacing.s8
            width: list.width - 2 * Theme.spacing.s8
            height: 6
            y: (list.dragToIndex > list.dragFromIndex ? (list.dragToIndex + 1) : list.dragToIndex) * list.rowStride - 3

            Behavior on y {
                enabled: !Motion.reduceMotion
                NumberAnimation { duration: Motion.durationMicro; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
            }

            Rectangle {
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                width: 6
                height: 6
                radius: 3
                color: Theme.color.accent
            }
            Rectangle {
                anchors.left: parent.left
                anchors.leftMargin: 5
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                height: 2
                radius: 1
                color: Theme.color.accent
            }
        }

        // Elevated floating drag ghost card following the cursor
        Item {
            id: dragGhost
            z: 10
            visible: list.dragFromIndex >= 0
            x: Theme.spacing.s4
            width: list.width - 2 * Theme.spacing.s4
            height: list.rowStride
            y: Math.max(0, Math.min(list.height - height, list.dragPointerY - height / 2))

            Rectangle {
                anchors.fill: parent
                anchors.topMargin: 3
                anchors.bottomMargin: -3
                anchors.leftMargin: 2
                anchors.rightMargin: 2
                radius: Theme.radius.r10
                color: Theme.color.shadow
                opacity: 0.55
            }

            Rectangle {
                anchors.fill: parent
                radius: Theme.radius.r10
                color: Theme.color.surfaceRaised
                border.width: 1
                border.color: Theme.color.accent

                Icon {
                    x: Theme.spacing.s8
                    anchors.verticalCenter: parent.verticalCenter
                    name: "grip"
                    size: 14
                    color: Theme.color.accent
                }

                Artwork {
                    id: ghostArt
                    x: Theme.spacing.s32
                    anchors.verticalCenter: parent.verticalCenter
                    width: AppSettings.compactList ? 28 : 36
                    height: AppSettings.compactList ? 28 : 36
                    source: list.dragArtwork
                }

                Column {
                    anchors.left: ghostArt.right
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.right: ghostRankPill.left
                    anchors.rightMargin: Theme.spacing.s12
                    anchors.verticalCenter: parent.verticalCenter

                    Label {
                        width: parent.width
                        text: list.dragTitle
                        textStyle: AppSettings.compactList ? Theme.typography.callout : Theme.typography.body
                        color: Theme.color.labelPrimary
                    }
                    Label {
                        width: parent.width
                        visible: !AppSettings.compactList && list.dragArtist !== ""
                        text: list.dragArtist
                        textStyle: Theme.typography.callout
                        color: Theme.color.labelSecondary
                    }
                }

                Rectangle {
                    id: ghostRankPill
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.spacing.s12
                    anchors.verticalCenter: parent.verticalCenter
                    width: ghostRankLabel.implicitWidth + 2 * Theme.spacing.s8
                    height: ghostRankLabel.implicitHeight + Theme.spacing.s4
                    radius: height / 2
                    color: Theme.color.accentFill

                    Label {
                        id: ghostRankLabel
                        anchors.centerIn: parent
                        text: "#" + (list.dragToIndex + 1)
                        textStyle: Theme.typography.caption
                        tabularNumbers: true
                        color: Theme.color.onAccentFill
                    }
                }
            }
        }

        Connections {
            target: LibraryModel
            function onModelReset() {
                list.currentIndex = -1;
                list.cancelPlaylistDrag();
                page.listRevision += 1;
            }
            function onLayoutChanged() {
                page.listRevision += 1;
            }
        }

        function playRowAt(rowIdx: int, rowPath: string): void {
            if (rowPath.startsWith("online://")) {
                const meta = UserLibrary.onlineTrackMeta(rowPath);
                if (meta && String(meta.title ?? "") !== "") {
                    PluginManager.playOnlineTrackList(
                        [meta], 0, PlaybackController, LyricsModel, AppSettings.networkProxyUrl);
                }
                return;
            }
            PlaybackController.playFromLibrary(LibraryModel, rowIdx);
        }

        Keys.onReturnPressed: {
            if (currentIndex >= 0)
                playRowAt(currentIndex, LibraryModel.pathAt(currentIndex));
        }
        Keys.onEnterPressed: {
            if (currentIndex >= 0)
                playRowAt(currentIndex, LibraryModel.pathAt(currentIndex));
        }
        Keys.onEscapePressed: event => {
            if (list.dragFromIndex >= 0) {
                list.cancelPlaylistDrag();
                event.accepted = true;
                return;
            }
            if (page.menuOpen) {
                page.menuOpen = false;
                event.accepted = true;
                return;
            }
            event.accepted = page.showBack;
            if (page.showBack)
                page.back();
        }

        delegate: TrackRow {
            id: row

            // Roles that match TrackRow's own properties fill them directly.
            required title
            required artist
            required artwork
            required duration
            required titleFont
            required artistFont
            required property int index
            required property string album
            required property string source
            required property string mapper
            required property real bpm
            required property real starRating
            required property int gameMode
            required property int speedVersions
            required property string path

            width: ListView.view.width
            versions: row.speedVersions
            detail: {
                if (row.source.startsWith("online:")) {
                    const plat = row.source.slice(7);
                    return row.album !== "" ? (row.album + " · " + plat) : plat;
                }
                if (row.source === "online")
                    return row.album !== "" ? (row.album + " · " + qsTr("Online")) : qsTr("Online");
                if (row.album !== "")
                    return row.album;
                if (row.source === "folder")
                    return "";
                const srcName = row.source === "osu" ? "osu!"
                    : row.source === "lazer" ? "osu! lazer"
                    : row.source === "stepmania" ? "StepMania"
                    : row.source === "quaver" ? "Quaver"
                    : row.source === "taiko" ? "Taiko"
                    : row.source === "gd" ? "Geometry Dash"
                    : "Malody";
                return srcName
                    + (row.starRating > 0.01 ? " · ★ " + row.starRating.toFixed(2) : "")
                    + (row.bpm > 0 ? " · " + Math.round(row.bpm) + " BPM" : "");
            }
            detailFont: row.album !== "" ? Fonts.familyFor(row.album) : ""
            selected: ListView.isCurrentItem
            current: PlaybackController.hasTrack && (
                row.path === PlaybackController.currentPath
                || (row.path.startsWith("online://") && PluginManager.activeOnlineTrackKey === row.path))
            locatedFlash: row.index === page.locatedFlashRow
            showActions: true
            compact: AppSettings.compactList
            reorderable: list.playlistReorderable
            dragging: list.dragFromIndex === row.index
            loved: UserLibrary.revision >= 0 && UserLibrary.isLoved(row.path)

            onClicked: {
                list.currentIndex = row.index;
                list.forceActiveFocus(Qt.MouseFocusReason);
            }
            onActivated: list.playRowAt(row.index, row.path)
            onLoveToggled: UserLibrary.toggleLove(row.path)
            onMenuRequested: (mx, my) => {
                const pt = row.mapToItem(page, mx, my);
                page.openTrackMenu(row.index, row.path, row.title, row.artist, row.album, row.source, row.mapper, row.bpm, pt.x, pt.y);
            }
            onReorderStarted: sceneY => {
                list.dragFromIndex = row.index;
                list.dragToIndex = row.index;
                list.dragPath = row.path;
                list.dragTitle = row.title;
                list.dragArtist = row.artist;
                list.dragArtwork = row.artwork;
                list.updatePlaylistDrag(sceneY);
            }
            onReorderMoved: sceneY => list.updatePlaylistDrag(sceneY)
            onReorderFinished: list.finishPlaylistDrag()
        }
    }

    Label {
        anchors.centerIn: list
        visible: LibraryModel.count === 0 && (LibraryModel.filter.trim() !== "" || page.emptyMessage !== "")
        text: LibraryModel.filter.trim() !== ""
            ? qsTr("No songs match “%1”").arg(LibraryModel.filter.trim())
            : page.emptyMessage
        textStyle: Theme.typography.body
        color: Theme.color.labelSecondary
    }

    // Floating quick-jump pill for long local playlists / Songs lists: fades in automatically
    // whenever the currently playing song is scrolled out of view.
    Rectangle {
        id: localLocateFab
        readonly property bool playingOffscreen: {
            if (!page.listActive || page.currentTrackRow < 0 || LibraryModel.count <= 12)
                return false;
            const topY = page.currentTrackRow * list.rowStride;
            const botY = topY + list.rowStride;
            const viewTop = list.contentY;
            const viewBot = list.contentY + Math.max(0, list.height - page.bottomInset);
            return botY < viewTop + 8 || topY > viewBot - 8;
        }
        anchors.right: parent.right
        anchors.rightMargin: Theme.spacing.s24
        anchors.bottom: parent.bottom
        anchors.bottomMargin: page.bottomInset + Theme.spacing.s16
        z: 8
        height: 36
        width: localLocateRow.implicitWidth + 2 * Theme.spacing.s12
        radius: height / 2
        color: localLocateArea.pressed
            ? Theme.color.fillPressed
            : localLocateArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceRaised
        border.width: 1
        border.color: localLocateArea.containsMouse ? Theme.color.accent : Theme.color.glassEdge
        opacity: playingOffscreen ? 1.0 : 0.0
        visible: opacity > 0.01
        enabled: playingOffscreen

        Behavior on opacity {
            NumberAnimation {
                duration: Motion.reduceMotion ? 0 : Motion.durationShort
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Motion.easeStandard
            }
        }

        Row {
            id: localLocateRow
            anchors.centerIn: parent
            spacing: Theme.spacing.s8

            Icon {
                anchors.verticalCenter: parent.verticalCenter
                name: "locate"
                size: 15
                color: Theme.color.accent
            }
            Label {
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("Locate #%1").arg(page.currentTrackRow + 1)
                textStyle: Theme.typography.captionStrong
                tabularNumbers: true
                color: Theme.color.labelPrimary
            }
        }

        MouseArea {
            id: localLocateArea
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: page.locateCurrentTrack()
        }
    }

    // Track action popover menu (DESIGN_SYSTEM §7.4 / §10: spring unfold from anchor)
    Spring {
        id: menuPop
        spec: Motion.interactive
        target: page.menuOpen ? 1.0 : 0.0
    }

    MouseArea {
        anchors.fill: parent
        visible: page.menuOpen
        z: 5
        onClicked: page.menuOpen = false
    }

    Rectangle {
        id: menuCard
        readonly property real safeBottom: Math.max(Theme.spacing.s16 + 120, page.height - page.bottomInset - Theme.spacing.s12)
        readonly property real maxMenuHeight: Math.max(120, safeBottom - Theme.spacing.s16)
        opacity: page.menuOpen ? 1.0 : 0.0
        visible: opacity > 0.01
        enabled: page.menuOpen
        z: 12
        width: 232
        height: Math.min(maxMenuHeight, menuColumn.implicitHeight + 2 * Theme.spacing.s8)
        x: Math.max(Theme.spacing.s16, Math.min(page.width - width - Theme.spacing.s16, page.menuX))
        y: Math.max(Theme.spacing.s16, Math.min(safeBottom - height, page.menuY))
        radius: Theme.radius.r12
        color: Theme.color.surfaceRaised
        border.width: 1
        border.color: Theme.color.glassEdge
        clip: true
        transformOrigin: Item.TopLeft
        scale: Motion.reduceMotion ? 1.0 : (0.94 + menuPop.value * 0.06)
        transform: Translate { y: Motion.reduceMotion ? 0 : (1.0 - menuPop.value) * -6 }

        Behavior on opacity {
            NumberAnimation {
                duration: Motion.reduceMotion ? 0 : (page.menuOpen ? 130 : 90)
                easing.type: Easing.BezierSpline
                easing.bezierCurve: page.menuOpen ? Motion.easeStandard : Motion.easeExit
            }
        }

        Flickable {
            id: menuFlick
            anchors.fill: parent
            anchors.margins: Theme.spacing.s8
            contentWidth: width
            contentHeight: menuColumn.implicitHeight
            clip: true
            interactive: false
            boundsBehavior: Flickable.StopAtBounds

            WheelScroller {
                flickable: menuFlick
            }

            Column {
                id: menuColumn
                width: menuFlick.width
                spacing: Theme.spacing.s2

            // Play Next
            Rectangle {
                width: parent.width
                height: 32
                radius: Theme.radius.r8
                color: playNextArea.containsMouse ? Theme.color.fillHover : "transparent"

                Label {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.rightMargin: Theme.spacing.s12
                    text: qsTr("Play Next")
                    textStyle: Theme.typography.callout
                }
                MouseArea {
                    id: playNextArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        if (page.menuPath.startsWith("online://")) {
                            const meta = UserLibrary.onlineTrackMeta(page.menuPath);
                            if (meta && String(meta.title ?? "") !== "")
                                PluginManager.playNextOnlineTrack(meta);
                        } else {
                            PlaybackController.playNextFromLibrary(LibraryModel, page.menuRow);
                        }
                        page.menuOpen = false;
                    }
                }
            }

            // Add to Up Next
            Rectangle {
                width: parent.width
                height: 32
                radius: Theme.radius.r8
                color: queueArea.containsMouse ? Theme.color.fillHover : "transparent"

                Label {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.rightMargin: Theme.spacing.s12
                    text: qsTr("Add to Up Next")
                    textStyle: Theme.typography.callout
                }
                MouseArea {
                    id: queueArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        if (page.menuPath.startsWith("online://")) {
                            const meta = UserLibrary.onlineTrackMeta(page.menuPath);
                            if (meta && String(meta.title ?? "") !== "")
                                PluginManager.enqueueOnlineTrack(meta);
                        } else {
                            PlaybackController.enqueueFromLibrary(LibraryModel, page.menuRow);
                        }
                        page.menuOpen = false;
                    }
                }
            }

            // Love / Unlove
            Rectangle {
                width: parent.width
                height: 32
                radius: Theme.radius.r8
                color: loveArea.containsMouse ? Theme.color.fillHover : "transparent"

                Label {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.rightMargin: Theme.spacing.s12
                    text: (UserLibrary.revision >= 0 && UserLibrary.isLoved(page.menuPath))
                        ? qsTr("Remove from Loved") : qsTr("Love")
                    textStyle: Theme.typography.callout
                }
                MouseArea {
                    id: loveArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        UserLibrary.toggleLove(page.menuPath);
                        page.menuOpen = false;
                    }
                }
            }

            // Filter similar BPM (+/- 8 BPM) for instant DJ / rhythm-game tempo matching
            Rectangle {
                visible: page.menuBpm > 0.5
                width: parent.width
                height: 32
                radius: Theme.radius.r8
                color: simBpmArea.containsMouse ? Theme.color.fillHover : "transparent"

                Label {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.rightMargin: Theme.spacing.s12
                    text: qsTr("Similar BPM (%1 ± 8)").arg(Math.round(page.menuBpm))
                    textStyle: Theme.typography.callout
                }
                MouseArea {
                    id: simBpmArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        const lo = Math.max(1, Math.round(page.menuBpm) - 8);
                        const hi = Math.round(page.menuBpm) + 8;
                        LibraryModel.filter = "bpm:" + lo + ".." + hi;
                        page.menuOpen = false;
                    }
                }
            }

            // Go to Artist detail page (Apple Music-style direct navigation)
            Rectangle {
                visible: !page.menuIsOnline && page.menuArtist !== "" && page.menuArtist !== "Various Artists" && LibraryModel.scopeKind !== "artist"
                width: parent.width
                height: 32
                radius: Theme.radius.r8
                color: goArtistArea.containsMouse ? Theme.color.fillHover : "transparent"

                Label {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.rightMargin: Theme.spacing.s12
                    text: qsTr("Go to Artist")
                    textStyle: Theme.typography.callout
                }
                MouseArea {
                    id: goArtistArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        page.goToGroupRequested("artist", page.menuPath);
                        page.menuOpen = false;
                    }
                }
            }

            // Go to Album detail page
            Rectangle {
                visible: !page.menuIsOnline && page.menuAlbum !== "" && LibraryModel.scopeKind !== "album"
                width: parent.width
                height: 32
                radius: Theme.radius.r8
                color: goAlbumArea.containsMouse ? Theme.color.fillHover : "transparent"

                Label {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.rightMargin: Theme.spacing.s12
                    text: qsTr("Go to Album")
                    textStyle: Theme.typography.callout
                }
                MouseArea {
                    id: goAlbumArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        page.goToGroupRequested("album", page.menuPath);
                        page.menuOpen = false;
                    }
                }
            }

            // Filter by Artist (SmartQuery artist: predicate)
            Rectangle {
                visible: page.menuArtist !== "" && page.menuArtist !== "Various Artists"
                width: parent.width
                height: 32
                radius: Theme.radius.r8
                color: artistFilterArea.containsMouse ? Theme.color.fillHover : "transparent"

                Label {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.rightMargin: Theme.spacing.s12
                    text: qsTr("Filter Artist: %1").arg(page.menuArtist)
                    textStyle: Theme.typography.callout
                }
                MouseArea {
                    id: artistFilterArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        const a = page.menuArtist.trim();
                        LibraryModel.filter = a.indexOf(" ") >= 0 ? ("artist:\"" + a + "\"") : ("artist:" + a);
                        page.menuOpen = false;
                    }
                }
            }

            // Filter by Album (SmartQuery album: predicate)
            Rectangle {
                visible: page.menuAlbum !== ""
                width: parent.width
                height: 32
                radius: Theme.radius.r8
                color: albumFilterArea.containsMouse ? Theme.color.fillHover : "transparent"

                Label {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.rightMargin: Theme.spacing.s12
                    text: qsTr("Filter Album: %1").arg(page.menuAlbum)
                    textStyle: Theme.typography.callout
                }
                MouseArea {
                    id: albumFilterArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        const al = page.menuAlbum.trim();
                        LibraryModel.filter = al.indexOf(" ") >= 0 ? ("album:\"" + al + "\"") : ("album:" + al);
                        page.menuOpen = false;
                    }
                }
            }

            // Filter by rhythm-game beatmap mapper
            Rectangle {
                visible: page.menuMapper !== ""
                width: parent.width
                height: 32
                radius: Theme.radius.r8
                color: mapperFilterArea.containsMouse ? Theme.color.fillHover : "transparent"

                Label {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.rightMargin: Theme.spacing.s12
                    text: qsTr("Filter Mapper: %1").arg(page.menuMapper)
                    textStyle: Theme.typography.callout
                }
                MouseArea {
                    id: mapperFilterArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        const m = page.menuMapper.trim();
                        LibraryModel.filter = m.indexOf(" ") >= 0 ? ("mapper:\"" + m + "\"") : ("mapper:" + m);
                        page.menuOpen = false;
                    }
                }
            }

            // File Info
            Rectangle {
                visible: !page.menuIsOnline
                width: parent.width
                height: 32
                radius: Theme.radius.r8
                color: infoArea.containsMouse ? Theme.color.fillHover : "transparent"

                Label {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.rightMargin: Theme.spacing.s12
                    text: qsTr("File Info")
                    textStyle: Theme.typography.callout
                }
                MouseArea {
                    id: infoArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        page.fileInfoRequested(page.menuPath, page.menuTitle, page.menuArtist, page.menuAlbum,
                            page.menuSource, page.menuMapper, page.menuBpm);
                        page.menuOpen = false;
                    }
                }
            }

            // Copy Title — Artist
            Rectangle {
                visible: page.menuTitle !== ""
                width: parent.width
                height: 32
                radius: Theme.radius.r8
                color: copyMetaArea.containsMouse ? Theme.color.fillHover : "transparent"

                Label {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.rightMargin: Theme.spacing.s12
                    text: qsTr("Copy Title — Artist")
                    textStyle: Theme.typography.callout
                }
                MouseArea {
                    id: copyMetaArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        const txt = page.menuArtist !== ""
                            ? (page.menuTitle + " — " + page.menuArtist)
                            : page.menuTitle;
                        AppSettings.copyToClipboard(txt);
                        page.menuOpen = false;
                    }
                }
            }

            // Direct Reveal in Windows Explorer (read-only)
            Rectangle {
                visible: page.menuPath !== "" && !page.menuIsOnline
                width: parent.width
                height: 32
                radius: Theme.radius.r8
                color: revealArea.containsMouse ? Theme.color.fillHover : "transparent"

                Label {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.rightMargin: Theme.spacing.s12
                    text: qsTr("Show in Explorer")
                    textStyle: Theme.typography.callout
                }
                MouseArea {
                    id: revealArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        PlaybackController.showInExplorer(page.menuPath);
                        page.menuOpen = false;
                    }
                }
            }

            // Reorder within active user playlist
            Rectangle {
                visible: LibraryModel.scopeKind === "playlist" && page.menuRow > 0
                width: parent.width
                height: 32
                radius: Theme.radius.r8
                color: moveUpPlArea.containsMouse ? Theme.color.fillHover : "transparent"

                Label {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.rightMargin: Theme.spacing.s12
                    text: qsTr("Move Up")
                    textStyle: Theme.typography.callout
                }
                MouseArea {
                    id: moveUpPlArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        UserLibrary.moveTrackInPlaylist(LibraryModel.scopeKey, page.menuPath, -1);
                        page.menuOpen = false;
                    }
                }
            }

            Rectangle {
                visible: LibraryModel.scopeKind === "playlist" && page.menuRow + 1 < LibraryModel.count
                width: parent.width
                height: 32
                radius: Theme.radius.r8
                color: moveDownPlArea.containsMouse ? Theme.color.fillHover : "transparent"

                Label {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.rightMargin: Theme.spacing.s12
                    text: qsTr("Move Down")
                    textStyle: Theme.typography.callout
                }
                MouseArea {
                    id: moveDownPlArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        UserLibrary.moveTrackInPlaylist(LibraryModel.scopeKey, page.menuPath, 1);
                        page.menuOpen = false;
                    }
                }
            }

            // Remove from active user playlist
            Rectangle {
                visible: LibraryModel.scopeKind === "playlist"
                width: parent.width
                height: 32
                radius: Theme.radius.r8
                color: removePlArea.containsMouse ? Theme.color.fillHover : "transparent"

                Label {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.rightMargin: Theme.spacing.s12
                    text: qsTr("Remove from Playlist")
                    textStyle: Theme.typography.callout
                    color: Theme.color.danger
                }
                MouseArea {
                    id: removePlArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        UserLibrary.removeTrackFromPlaylist(LibraryModel.scopeKey, page.menuPath);
                        page.menuOpen = false;
                    }
                }
            }

            // Add to any user playlist
            Repeater {
                model: UserLibrary.playlists

                delegate: Rectangle {
                    id: addPlRow
                    required property var modelData

                    width: menuColumn.width
                    height: 32
                    radius: Theme.radius.r8
                    color: addPlArea.containsMouse ? Theme.color.fillHover : "transparent"

                    Label {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: Theme.spacing.s12
                        anchors.rightMargin: Theme.spacing.s12
                        content: true
                        text: qsTr("Add to “%1”").arg(addPlRow.modelData.name)
                        textStyle: Theme.typography.callout
                    }
                    MouseArea {
                        id: addPlArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            UserLibrary.addTrackToPlaylist(addPlRow.modelData.id, page.menuPath);
                            page.menuOpen = false;
                        }
                    }
                }
            }

            // Destructive action: Move local song file to OS Recycle Bin (with explicit confirmation)
            Rectangle {
                visible: page.menuPath !== "" && !page.menuIsOnline
                width: menuColumn.width
                height: 1
                color: Theme.color.separator
            }

            Rectangle {
                visible: page.menuPath !== "" && !page.menuIsOnline
                width: menuColumn.width
                height: 32
                radius: Theme.radius.r8
                color: deleteMenuArea.containsMouse
                    ? Qt.rgba(Theme.color.danger.r, Theme.color.danger.g, Theme.color.danger.b, 0.14)
                    : "transparent"

                Label {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.rightMargin: Theme.spacing.s12
                    text: qsTr("Move to Recycle Bin…")
                    textStyle: Theme.typography.callout
                    color: Theme.color.danger
                }
                MouseArea {
                    id: deleteMenuArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        page.deleteConfirmPath = page.menuPath;
                        page.deleteConfirmTitle = page.menuTitle;
                        page.deleteConfirmArtist = page.menuArtist;
                        page.deleteConfirmSource = page.menuSource;
                        page.deleteConfirmError = "";
                        page.menuOpen = false;
                        page.deleteConfirmOpen = true;
                    }
                }
            }
            }
        }
    }

    // Explicit Recycle Bin confirmation dialog
    Spring {
        id: deleteModalPop
        spec: Motion.snappy
        target: page.deleteConfirmOpen ? 1.0 : 0.0
    }

    Rectangle {
        anchors.fill: parent
        z: 20
        color: Qt.rgba(0, 0, 0, 0.48)
        opacity: page.deleteConfirmOpen ? 1.0 : 0.0
        visible: opacity > 0.01
        enabled: page.deleteConfirmOpen

        Behavior on opacity {
            NumberAnimation {
                duration: Motion.reduceMotion ? 0 : 150
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Motion.easeStandard
            }
        }

        MouseArea {
            anchors.fill: parent
            onClicked: page.deleteConfirmOpen = false
        }

        Rectangle {
            anchors.centerIn: parent
            width: Math.min(440, page.width - 2 * Theme.spacing.s24)
            height: deleteModalCol.implicitHeight + 2 * Theme.spacing.s24
            radius: Theme.radius.r16
            color: Theme.color.surfaceRaised
            border.width: 1
            border.color: Theme.color.glassEdge
            scale: Motion.reduceMotion ? 1.0 : (0.94 + deleteModalPop.value * 0.06)

            MouseArea {
                anchors.fill: parent
            }

            Column {
                id: deleteModalCol
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.leftMargin: Theme.spacing.s24
                anchors.rightMargin: Theme.spacing.s24
                spacing: Theme.spacing.s12

                Label {
                    width: parent.width
                    text: qsTr("Move Song to Recycle Bin?")
                    textStyle: Theme.typography.title2
                }

                Label {
                    width: parent.width
                    wrapMode: Text.WordWrap
                    elide: Text.ElideNone
                    text: page.deleteConfirmArtist !== ""
                        ? (page.deleteConfirmTitle + " — " + page.deleteConfirmArtist)
                        : page.deleteConfirmTitle
                    textStyle: Theme.typography.headline
                }

                Label {
                    width: parent.width
                    wrapMode: Text.WordWrap
                    elide: Text.ElideNone
                    text: page.deleteConfirmPath
                    textStyle: Theme.typography.caption
                    color: Theme.color.labelTertiary
                }

                Label {
                    width: parent.width
                    wrapMode: Text.WordWrap
                    elide: Text.ElideNone
                    text: page.deleteConfirmSource !== "" && page.deleteConfirmSource !== "folder"
                        ? qsTr("This audio belongs to a rhythm-game beatmap folder (%1). Moving it to the Recycle Bin may affect that beatmap, and you can restore it from the Recycle Bin anytime.").arg(page.deleteConfirmSource)
                        : qsTr("The audio file (and any matching .lrc sidecar) will be moved to the Windows Recycle Bin and can be restored anytime.")
                    textStyle: Theme.typography.callout
                    color: page.deleteConfirmSource !== "" && page.deleteConfirmSource !== "folder"
                        ? "#F5C469" : Theme.color.labelSecondary
                }

                Label {
                    visible: page.deleteConfirmError !== ""
                    width: parent.width
                    wrapMode: Text.WordWrap
                    elide: Text.ElideNone
                    text: page.deleteConfirmError
                    textStyle: Theme.typography.captionStrong
                    color: Theme.color.danger
                }

                Row {
                    anchors.right: parent.right
                    spacing: Theme.spacing.s8
                    topPadding: Theme.spacing.s8

                    Button {
                        variant: "secondary"
                        text: qsTr("Cancel")
                        onClicked: page.deleteConfirmOpen = false
                    }

                    Rectangle {
                        height: 36
                        width: confirmDelLbl.implicitWidth + 2 * Theme.spacing.s16
                        radius: Theme.radius.r8
                        color: confirmDelArea.containsMouse
                            ? Qt.lighter(Theme.color.danger, 1.08)
                            : Theme.color.danger

                        Label {
                            id: confirmDelLbl
                            anchors.centerIn: parent
                            text: qsTr("Move to Recycle Bin")
                            textStyle: Theme.typography.calloutStrong
                            color: "#ffffff"
                        }
                        MouseArea {
                            id: confirmDelArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                PlaybackController.stopIfPlayingPath(page.deleteConfirmPath);
                                const res = LibraryModel.moveTrackToTrash(page.deleteConfirmPath);
                                if (res && res.ok) {
                                    page.deleteConfirmOpen = false;
                                } else {
                                    page.deleteConfirmError = String((res && res.error) || qsTr("Failed to delete file."));
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // Overflow action popover menu for playlist & batch header operations (keeps top bar clean & zero-overflow)
    Spring {
        id: headerMenuPop
        spec: Motion.snappy
        target: page.headerMenuOpen ? 1.0 : 0.0
    }

    MouseArea {
        anchors.fill: parent
        visible: page.headerMenuOpen
        z: 29
        onClicked: page.headerMenuOpen = false
    }

    Rectangle {
        id: headerMenuCard
        z: 30
        opacity: page.headerMenuOpen ? 1.0 : 0.0
        visible: opacity > 0.01
        enabled: page.headerMenuOpen
        anchors.right: parent.right
        anchors.rightMargin: Theme.spacing.s32
        y: header.y + headerActions.height + Theme.spacing.s8
        width: 224
        height: Math.min(page.height - y - page.bottomInset - Theme.spacing.s12, headerMenuCol.implicitHeight + 2 * Theme.spacing.s8)
        radius: Theme.radius.r12
        color: Theme.color.surfaceRaised
        border.width: 1
        border.color: Theme.color.separator
        transformOrigin: Item.TopRight
        scale: Motion.reduceMotion ? 1.0 : (0.94 + headerMenuPop.value * 0.06)
        transform: Translate { y: Motion.reduceMotion ? 0 : (1.0 - headerMenuPop.value) * -6 }

        Behavior on opacity {
            NumberAnimation {
                duration: Motion.reduceMotion ? 0 : (page.headerMenuOpen ? 130 : 90)
                easing.type: Easing.BezierSpline
                easing.bezierCurve: page.headerMenuOpen ? Motion.easeStandard : Motion.easeExit
            }
        }

        component HeaderMenuItem: Rectangle {
            id: hmItem
            property string label: ""
            property bool danger: false
            signal triggered()

            width: headerMenuCol.width
            height: 32
            radius: Theme.radius.r6
            color: hmArea.containsMouse ? Theme.color.fillHover : "transparent"

            Label {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: Theme.spacing.s12
                anchors.rightMargin: Theme.spacing.s12
                anchors.verticalCenter: parent.verticalCenter
                text: hmItem.label
                textStyle: Theme.typography.callout
                color: hmItem.danger ? Theme.color.danger : Theme.color.labelPrimary
                elide: Text.ElideRight
            }

            MouseArea {
                id: hmArea
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: {
                    page.headerMenuOpen = false;
                    hmItem.triggered();
                }
            }
        }

        Flickable {
            anchors.fill: parent
            anchors.margins: Theme.spacing.s8
            contentWidth: width
            contentHeight: headerMenuCol.implicitHeight
            flickableDirection: Flickable.VerticalFlick
            clip: true

            Column {
                id: headerMenuCol
                width: parent.width
                spacing: 2

                HeaderMenuItem {
                    visible: LibraryModel.count >= 4
                    label: qsTr("Auto-Mix")
                    onTriggered: PlaybackController.startAutoMix(LibraryModel, "steady", 30)
                }
                HeaderMenuItem {
                    visible: LibraryModel.count >= 4
                    label: qsTr("Discover")
                    onTriggered: PlaybackController.startDiscoveryShuffle(LibraryModel, 50)
                }
                HeaderMenuItem {
                    visible: LibraryModel.count > 0 && page.width < 760
                        && (LibraryModel.scopeKind !== "" || LibraryModel.filter.trim() !== "" || LibraryModel.quickFilter !== "")
                    label: qsTr("+ Queue")
                    onTriggered: {
                        const n = PlaybackController.enqueueAllFromLibrary(LibraryModel);
                        if (n > 0) {
                            page.queueBatchFeedback = qsTr("Queued %1").arg(n);
                            queueBatchFeedbackReset.restart();
                        }
                    }
                }
                HeaderMenuItem {
                    visible: LibraryModel.scopeKind !== "playlist" && LibraryModel.scopeKind !== "osuCollection"
                        && LibraryModel.count > 0 && page.width < 880
                        && (LibraryModel.scopeKind !== "" || LibraryModel.filter.trim() !== "" || LibraryModel.quickFilter !== "")
                    label: qsTr("Save Playlist")
                    onTriggered: {
                        const tracks = LibraryModel.sortedVisiblePaths(LibraryModel.sortBy, LibraryModel.sortDescending);
                        const plName = LibraryModel.scopeKind !== "" ? page.title : page.suggestedViewName();
                        const id = UserLibrary.createPlaylist(plName, tracks);
                        if (id !== "")
                            page.playlistCreated(id, plName);
                    }
                }
                HeaderMenuItem {
                    visible: LibraryModel.count > 0
                        && (LibraryModel.scopeKind !== "" || LibraryModel.filter.trim() !== "" || LibraryModel.quickFilter !== "")
                    label: qsTr("+ Tag All")
                    onTriggered: {
                        batchTagInput.text = "";
                        page.batchTagging = true;
                        batchTagInput.forceActiveFocus();
                    }
                }

                Rectangle {
                    visible: LibraryModel.scopeKind === "playlist" && LibraryModel.count > 1
                    width: parent.width
                    height: 1
                    color: Theme.color.separator
                }

                HeaderMenuItem {
                    visible: LibraryModel.scopeKind === "playlist" && LibraryModel.count > 1
                    label: qsTr("Sort by BPM")
                    onTriggered: {
                        const paths = LibraryModel.sortedVisiblePaths("bpm", page.playlistBpmDesc);
                        UserLibrary.reorderPlaylist(LibraryModel.scopeKey, paths);
                        page.bpmSortFeedback = page.playlistBpmDesc ? qsTr("BPM ↓") : qsTr("BPM ↑");
                        page.playlistBpmDesc = !page.playlistBpmDesc;
                        bpmSortFeedbackReset.restart();
                    }
                }
                HeaderMenuItem {
                    visible: LibraryModel.scopeKind === "playlist" && LibraryModel.count > 1
                    label: qsTr("Reverse")
                    onTriggered: UserLibrary.reversePlaylist(LibraryModel.scopeKey)
                }
                HeaderMenuItem {
                    visible: LibraryModel.scopeKind === "playlist" && LibraryModel.count > 1
                    label: qsTr("Shuffle Order")
                    onTriggered: UserLibrary.shufflePlaylist(LibraryModel.scopeKey)
                }
                HeaderMenuItem {
                    visible: LibraryModel.scopeKind === "playlist" && LibraryModel.count > 1
                    label: qsTr("Deduplicate")
                    onTriggered: {
                        const removed = UserLibrary.deduplicatePlaylist(LibraryModel.scopeKey,
                                                                        LibraryModel.visibleTrackMetadata());
                        page.dedupFeedback = removed > 0
                            ? qsTr("Removed %1").arg(removed)
                            : qsTr("No duplicates");
                        dedupFeedbackReset.restart();
                    }
                }

                Rectangle {
                    visible: LibraryModel.scopeKind === "playlist"
                        || ((LibraryModel.scopeKind === "album" || LibraryModel.scopeKind === "osuCollection") && LibraryModel.count > 0)
                    width: parent.width
                    height: 1
                    color: Theme.color.separator
                }

                HeaderMenuItem {
                    visible: LibraryModel.scopeKind === "playlist" && LibraryModel.count > 0
                    label: qsTr("Duplicate")
                    onTriggered: {
                        const newId = UserLibrary.duplicatePlaylist(LibraryModel.scopeKey, qsTr("Copy"));
                        if (newId !== "")
                            page.playlistCreated(newId, page.title + " (" + qsTr("Copy") + ")");
                    }
                }
                HeaderMenuItem {
                    visible: (LibraryModel.scopeKind === "playlist" || LibraryModel.scopeKind === "album"
                              || LibraryModel.scopeKind === "osuCollection") && LibraryModel.count > 0
                    label: qsTr("Copy List")
                    onTriggered: {
                        UserLibrary.copyTracklistMarkdown(page.title, LibraryModel.visibleTrackMetadata());
                        page.tracklistCopied = true;
                        tracklistCopyReset.restart();
                    }
                }
                HeaderMenuItem {
                    visible: LibraryModel.scopeKind === "playlist" && LibraryModel.count > 0
                    label: qsTr("Export")
                    onTriggered: page.exportPlaylistRequested(LibraryModel.scopeKey, page.title)
                }
                HeaderMenuItem {
                    visible: LibraryModel.scopeKind === "playlist" && LibraryModel.count > 0
                    label: qsTr("Export to osu!")
                    onTriggered: page.exportOsuCollectionRequested(LibraryModel.scopeKey, page.title)
                }
                HeaderMenuItem {
                    visible: LibraryModel.scopeKind === "playlist"
                    label: qsTr("Rename")
                    onTriggered: {
                        renameInput.text = page.title;
                        page.renamingPlaylist = true;
                        renameInput.forceActiveFocus();
                        renameInput.selectAll();
                    }
                }

                Rectangle {
                    visible: LibraryModel.scopeKind === "playlist"
                    width: parent.width
                    height: 1
                    color: Theme.color.separator
                }

                HeaderMenuItem {
                    visible: LibraryModel.scopeKind === "playlist"
                    danger: true
                    label: qsTr("Delete Playlist")
                    onTriggered: {
                        page.renamingPlaylist = false;
                        UserLibrary.deletePlaylist(LibraryModel.scopeKey);
                        page.playlistDeleted();
                    }
                }
            }
        }
    }

    Loader {
        id: historyExportDialogLoader
    }

    Connections {
        target: historyExportDialogLoader.item
        ignoreUnknownSignals: true

        function onFinished(ok: bool) {
            page.historyExportStatus = ok ? qsTr("Exported") : qsTr("Export failed");
            historyExportReset.restart();
            historyExportDialogLoader.source = "";
        }
    }
}
