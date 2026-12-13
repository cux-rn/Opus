// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import Opus.Design

/// The main window: sidebar, page area and the floating player bar.
Window {
    id: root

    property bool showGallery: false
    property bool nowPlayingOpen: false
    property bool cinemaMode: false
    property bool orbStageMode: false
    property bool queueOpen: false
    property bool signalPathOpen: false
    property bool speedOpen: false
    property bool eqOpen: false
    property bool abxOpen: false
    readonly property bool textInputFocused: root.activeFocusItem !== null
        && (root.activeFocusItem instanceof TextInput || root.activeFocusItem instanceof TextEdit)
    property bool trackInfoOpen: false
    property bool paletteOpen: false
    property bool shortcutsOpen: false
    property bool addToPlaylistOpen: false
    property bool closeDialogOpen: false
    property bool closeDialogForceExit: false
    property bool _opusForceQuit: false
    property bool closeChoiceTray: true
    property bool closeDontAskAgain: false
    property real lastMuteVolume: 0.8
    property string osuExportNotice: ""
    property bool osuExportNoticeError: false
    /// The page on screen: "songs", "recent", "loved", "history", "albums", "artists", "playlist", "osuCollection" or "settings".
    property alias page: sidebar.current
    readonly property bool onSongList: sidebar.current === "songs" || sidebar.current === "recent"
        || sidebar.current === "loved" || sidebar.current === "history" || sidebar.current === "mostPlayed"
        || sidebar.current === "playlist" || sidebar.current === "osuCollection"
        || sidebar.current === "savedView"
    /// Read by the native side to tint the Windows title bar (see src/app/WindowChromeBinder).
    readonly property bool darkChrome: Theme.dark || root.nowPlayingOpen
    readonly property color chromeColor: root.nowPlayingOpen ? Theme.darkPalette.bgWindow : Theme.color.bgWindow
    readonly property bool micaChrome: AppSettings.micaBackdrop && !AppSettings.reducedEffects && !root.nowPlayingOpen

    /// Narrow-window breakpoint (DESIGN_SYSTEM §8.1): collapses sidebar into a 64 px icon rail.
    readonly property bool compactWindow: root.width < 960

    function locateCurrentTrack(): void {
        if (!PlaybackController.hasTrack)
            return;
        if (root.nowPlayingOpen)
            root.nowPlayingOpen = false;
        if (root.showGallery)
            root.showGallery = false;
        const radioPage = radioLoader.item as RadioPage;
        if (radioLoader.shown && radioPage && radioPage.showingOpenCloudPlaylist) {
            if (radioPage.locateCurrentTrack())
                return;
        }
        const songsPage = songsLoader.item as SongsPage;
        if (songsLoader.listActive && songsPage) {
            if (songsPage.locateCurrentTrack())
                return;
        }
        for (let i = 0; i < groupsRepeater.count; ++i) {
            const loader = groupsRepeater.itemAt(i) as Loader;
            const grpPage = loader ? (loader.item as GroupsPage) : null;
            if (loader && loader.visible && grpPage && grpPage.locateCurrentTrack())
                return;
        }
        if (PluginManager.activeCloudPlaylistName !== "" && PluginManager.onlineQueueCount > 0) {
            sidebar.select("online");
            Qt.callLater(function() {
                const rp = radioLoader.item as RadioPage;
                if (rp)
                    rp.locateCurrentTrack();
            });
            return;
        }
        if (LibraryModel.totalCount > 0) {
            sidebar.select("songs");
            Qt.callLater(function() {
                const sp = songsLoader.item as SongsPage;
                if (sp)
                    sp.locateCurrentTrack();
            });
        }
    }

    width: 1280
    height: 820
    minimumWidth: 720
    minimumHeight: 600
    // Shown by main.cpp once the startup probe is connected, so the first frame is never missed.
    visible: false
    title: qsTr("Opus")
    color: Theme.color.bgWindow

    function applyCustomThemeToTokens() {
        const t = AppSettings.customTheme;
        Theme.customAccent = (t.accent && String(t.accent).length > 0) ? String(t.accent) : "transparent";
        Theme.customBgWindow = (t.bgWindow && String(t.bgWindow).length > 0) ? String(t.bgWindow) : "transparent";
        Theme.customSurfaceSidebar = (t.surfaceSidebar && String(t.surfaceSidebar).length > 0) ? String(t.surfaceSidebar) : "transparent";
        Theme.customSurfaceContent = (t.surfaceContent && String(t.surfaceContent).length > 0) ? String(t.surfaceContent) : "transparent";
    }

    Component.onCompleted: {
        Theme.mode = AppSettings.theme;
        Theme.accentPreset = AppSettings.accentTheme;
        Theme.coverAccent = PlaybackController.coverAccent;
        root.applyCustomThemeToTokens();
        Motion.reduceMotion = AppSettings.reducedEffects;
        Qt.callLater(function() {
            PluginManager.restoreOnlineSession(LyricsModel);
        });
    }

    onClosing: close => {
        if (root.closeDialogForceExit || Boolean(root._opusForceQuit)) {
            close.accepted = true;
            return;
        }
        if (!AppSettings.askOnClose) {
            if (AppSettings.closeToTray) {
                close.accepted = false;
                root.hide();
            } else {
                close.accepted = true;
                PluginManager.saveOnlineSession();
                root._opusForceQuit = true;
                root.closeDialogForceExit = true;
                AppSettings.quitApplication();
            }
            return;
        }
        close.accepted = false;
        root.closeChoiceTray = AppSettings.closeToTray;
        root.closeDontAskAgain = false;
        root.closeDialogOpen = true;
        if (!root.visible)
            root.show();
        root.raise();
        root.requestActivate();
    }

    Connections {
        target: AppSettings
        function onThemeChanged() {
            Theme.mode = AppSettings.theme;
        }
        function onAccentThemeChanged() {
            Theme.accentPreset = AppSettings.accentTheme;
        }
        function onCustomThemeChanged() {
            root.applyCustomThemeToTokens();
        }
        function onReducedEffectsChanged() {
            Motion.reduceMotion = AppSettings.reducedEffects;
        }
        function onRestoreMainWindowRequested() {
            root.show();
            root.raise();
            root.requestActivate();
        }
        function onTrayMenuRequested(globalX: int, globalY: int) {
            trayMenuLoader.pendingX = globalX;
            trayMenuLoader.pendingY = globalY;
            trayMenuLoader.hasPendingOpen = true;
            if (!trayMenuLoader.active) {
                trayMenuLoader.active = true;
            }
            const win = trayMenuLoader.item as TrayMenuWindow;
            if (win) {
                trayMenuLoader.hasPendingOpen = false;
                win.openAt(globalX, globalY);
            }
        }
    }

    Connections {
        target: PlaybackController
        function onTrackChanged() {
            const p = PlaybackController.currentPath;
            LyricsModel.trackPath = p;
            const normP = p.replace(/\\/g, "/").toLowerCase();
            const isEphemeral = p === ""
                || normP.startsWith("http://")
                || normP.startsWith("https://")
                || normP.startsWith("online://")
                || normP.indexOf("/cache/streams/") >= 0;
            if (!isEphemeral)
                UserLibrary.recordPlay(p);
        }
        function onCoverAccentChanged() {
            Theme.coverAccent = PlaybackController.coverAccent;
        }
        function onQueueEnded() {
            if (PlaybackController.autoContinue && PluginManager.onlineQueueCount === 0 && LibraryModel.totalCount > 0) {
                PlaybackController.startAutoMix(LibraryModel, "steady", 30);
            }
        }
    }

    Connections {
        target: UserLibrary
        function onLovedChanged() {
            LibraryModel.refreshScope();
        }
        function onPlaylistsChanged() {
            LibraryModel.refreshScope();
        }
        function onPlayCountChanged() {
            LibraryModel.refreshPlayCountScope();
        }
        function onMetadataOverridesChanged() {
            LibraryModel.applyMetadataOverrides();
        }
        function onPlaylistImported(id, name) {
            root.nowPlayingOpen = false;
            root.showGallery = false;
            sidebar.selectPlaylist(id, name);
        }
    }

    function tryShareLocalLibraryLyrics(): void {
        if (!AppSettings.crossSourceCompanion || !PlaybackController.hasTrack
            || LyricsModel.hasLyrics || LibraryModel.totalCount <= 0)
            return;
        LibraryModel.requestSharedLocalLyricsAsync(
            PlaybackController.title,
            PlaybackController.artist,
            PlaybackController.currentPath,
            PlaybackController.duration);
    }

    Connections {
        target: LyricsModel
        function onDiskLoadFinished(found: bool) {
            if (!found)
                root.tryShareLocalLibraryLyrics();
        }
    }

    Connections {
        target: LibraryModel
        function onSharedLocalLyricsReady(forTrackPath: string, lyricsText: string) {
            if (forTrackPath === PlaybackController.currentPath && !LyricsModel.hasLyrics && lyricsText !== "")
                LyricsModel.loadLrcText(lyricsText);
        }
        function onReadyChanged() {
            if (LibraryModel.ready && LibraryModel.totalCount > 0) {
                if (!PluginManager.hasSavedOnlineSession())
                    PlaybackController.restoreLastSession(LibraryModel);
                root.tryShareLocalLibraryLyrics();
            }
        }
        function onCountChanged() {
            if (LibraryModel.ready && LibraryModel.totalCount > 0 && !PluginManager.hasSavedOnlineSession())
                PlaybackController.restoreLastSession(LibraryModel);
        }
    }

    /// Whether the library page `name` ("songs", "albums", "artists") is the one on screen.
    function showing(name: string): bool {
        return !root.showGallery && LibraryModel.totalCount > 0 && sidebar.current === name;
    }

    function applyPageScope() {
        if (sidebar.current === "recent")
            LibraryModel.setScope("recent", "", "");
        else if (sidebar.current === "loved")
            LibraryModel.setScope("loved", "", "");
        else if (sidebar.current === "history")
            LibraryModel.setScope("history", "", "");
        else if (sidebar.current === "mostPlayed")
            LibraryModel.setScope("mostPlayed", "", "");
        else if (sidebar.current === "playlist")
            LibraryModel.setScope("playlist", sidebar.activeCollectionKey, sidebar.activeCollectionName);
        else if (sidebar.current === "osuCollection")
            LibraryModel.setScope("osuCollection", sidebar.activeCollectionKey, sidebar.activeCollectionName);
        else
            LibraryModel.clearScope();
    }

    function closeFloatingPanels() {
        root.queueOpen = false;
        root.signalPathOpen = false;
        root.speedOpen = false;
        root.eqOpen = false;
        root.abxOpen = false;
        root.trackInfoOpen = false;
    }

    onNowPlayingOpenChanged: {
        if (!nowPlayingOpen) {
            cinemaMode = false;
            orbStageMode = false;
        }
        sharedCoverFlight.launch(nowPlayingOpen);
    }

    function toggleCinemaMode() {
        const next = !root.cinemaMode;
        if (next) {
            closeFloatingPanels();
            root.orbStageMode = false;
            if (!PlaybackController.videoBackdropEnabled && !PlaybackController.storyboardEnabled) {
                if (PlaybackController.hasVideo)
                    PlaybackController.videoBackdropEnabled = true;
                if (PlaybackController.hasStoryboard)
                    PlaybackController.storyboardEnabled = true;
            }
            root.cinemaMode = true;
            root.nowPlayingOpen = true;
        } else {
            root.cinemaMode = false;
        }
    }

    function toggleOrbStageMode() {
        const next = !root.orbStageMode;
        if (next) {
            closeFloatingPanels();
            root.cinemaMode = false;
            root.orbStageMode = true;
            root.nowPlayingOpen = true;
        } else {
            root.orbStageMode = false;
        }
    }

    Connections {
        target: PlaybackController
        function onCurrentPathChanged() {
            if (root.cinemaMode && !PlaybackController.hasVideo && !PlaybackController.hasStoryboard)
                root.cinemaMode = false;
        }
    }

    function toggleQueue() {
        const next = !root.queueOpen;
        closeFloatingPanels();
        root.queueOpen = next;
    }

    function toggleSignalPath() {
        const next = !root.signalPathOpen;
        closeFloatingPanels();
        root.signalPathOpen = next;
    }

    function toggleSpeed() {
        const next = !root.speedOpen;
        closeFloatingPanels();
        root.speedOpen = next;
    }

    function toggleEq() {
        const next = !root.eqOpen;
        closeFloatingPanels();
        root.eqOpen = next;
    }

    function toggleAbx() {
        const next = !root.abxOpen;
        closeFloatingPanels();
        root.abxOpen = next;
    }

    function openFileInfo(path: string, title: string, artist: string, album: string, source: string, mapper: string, bpm: real) {
        closeFloatingPanels();
        PlaybackController.inspectFile(path, title, artist, album, source, mapper, bpm);
        root.trackInfoOpen = true;
    }

    function openGroupDetail(kind: string, path: string) {
        const info = LibraryModel.groupInfoForPath(path, kind);
        if (!info || !info.key)
            return;
        root.nowPlayingOpen = false;
        root.showGallery = false;
        closeFloatingPanels();
        sidebar.setSearchText("");
        LibraryModel.filter = "";
        LibraryModel.quickFilter = "";
        sidebar.select(kind === "album" ? "albums" : "artists");
        LibraryModel.setScope(kind, info.key, info.name);
    }

    function openImportPlaylistDialog() {
        if (playlistImportModalLoader.source === "")
            playlistImportModalLoader.setSource("PlaylistImportModal.qml");
        const modal = playlistImportModalLoader.item as PlaylistImportModal;
        if (modal)
            modal.resetAndOpen();
    }

    function openImportPlaylistFileDialog() {
        playlistDialogLoader.setSource("");
        playlistDialogLoader.setSource("PlaylistFileDialog.qml", { mode: "import", playlistId: "" });
    }

    function openExportPlaylistDialog(id: string) {
        playlistDialogLoader.setSource("");
        playlistDialogLoader.setSource("PlaylistFileDialog.qml", { mode: "export", playlistId: id, playlistName: "" });
    }

    function openExportOsuCollectionDialog(id: string, name: string) {
        playlistDialogLoader.setSource("");
        playlistDialogLoader.setSource("PlaylistFileDialog.qml", { mode: "exportOsu", playlistId: id, playlistName: name });
    }

    readonly property bool immersiveFullScreen: root.visibility === Window.FullScreen
    property bool nativeFullScreenHandled: false
    signal nativeFullScreenRequested(bool enter, bool restoreMaximized)
    property bool preFullScreenMaximized: false
    property int preFullScreenX: 0
    property int preFullScreenY: 0
    property int preFullScreenWidth: 1280
    property int preFullScreenHeight: 820
    property bool hasPreFullScreenGeometry: false

    function enterFullScreen() {
        if (root.visibility === Window.FullScreen)
            return;
        root.preFullScreenMaximized = (root.visibility === Window.Maximized);
        if (!root.preFullScreenMaximized) {
            root.preFullScreenX = root.x;
            root.preFullScreenY = root.y;
            root.preFullScreenWidth = root.width;
            root.preFullScreenHeight = root.height;
            root.hasPreFullScreenGeometry = true;
        }
        if (root.nativeFullScreenHandled) {
            root.nativeFullScreenRequested(true, root.preFullScreenMaximized);
        } else {
            root.showFullScreen();
        }
    }

    function exitFullScreen() {
        if (root.visibility !== Window.FullScreen)
            return;
        if (root.preFullScreenMaximized) {
            if (root.nativeFullScreenHandled) {
                root.nativeFullScreenRequested(false, true);
            } else {
                root.showMaximized();
                Qt.callLater(function() {
                    if (root.visibility !== Window.Maximized)
                        root.showMaximized();
                });
            }
        } else {
            if (root.nativeFullScreenHandled) {
                root.nativeFullScreenRequested(false, false);
            } else {
                root.showNormal();
            }
            if (root.hasPreFullScreenGeometry) {
                const sx = root.preFullScreenX;
                const sy = root.preFullScreenY;
                const sw = root.preFullScreenWidth;
                const sh = root.preFullScreenHeight;
                Qt.callLater(function() {
                    if (root.visibility === Window.Windowed) {
                        root.x = sx;
                        root.y = sy;
                        root.width = sw;
                        root.height = sh;
                    }
                });
            }
        }
    }

    function toggleFullScreen() {
        if (root.visibility === Window.FullScreen) {
            root.exitFullScreen();
        } else {
            root.enterFullScreen();
        }
    }

    AppSidebar {
        id: sidebar
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        compact: root.compactWindow
        width: root.compactWindow ? 64 : 240
        galleryOpen: root.showGallery
        fullScreen: root.immersiveFullScreen
        onGalleryToggled: root.showGallery = !root.showGallery
        onFullScreenToggled: root.toggleFullScreen()
        onPageSelected: {
            root.showGallery = false;
            root.applyPageScope();
        }
        onImportPlaylistRequested: root.openImportPlaylistDialog()
        onCommandPaletteRequested: root.paletteOpen = true
        onSavedViewActivated: view => {
            root.showGallery = false;
            sidebar.selectSavedView(view.id, view.name);
            sidebar.setSearchText(view.filter);
            LibraryModel.filter = view.filter;
            LibraryModel.quickFilter = view.quickFilter;
            LibraryModel.sortBy = view.sortBy;
            LibraryModel.sortDescending = view.sortDescending;
        }
        onCurrentChanged: root.applyPageScope()

        Behavior on width {
            NumberAnimation {
                duration: Motion.reduceMotion ? 0 : Motion.durationShort
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Motion.easeStandard
            }
        }
    }

    // Spatial depth when Now Playing glides over the library (DESIGN_SYSTEM §7.4).
    Spring {
        id: stageDepth
        spec: Motion.smooth
        target: root.nowPlayingOpen ? 1 : 0
    }

    Item {
        id: main
        anchors.left: sidebar.right
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom

        Rectangle {
            id: pages
            anchors.fill: parent
            color: Theme.color.surfaceContent
            transformOrigin: Item.Center
            scale: Motion.reduceMotion ? 1.0 : (1.0 - stageDepth.value * 0.032)

            // Optional user-chosen local ambient wallpaper (strictly read-only, async decoded).
            Image {
                anchors.fill: parent
                visible: AppSettings.customBackdropPath !== ""
                source: AppSettings.customBackdropUrl
                fillMode: Image.PreserveAspectCrop
                asynchronous: true
                smooth: true
                opacity: AppSettings.customBackdropOpacity
            }

            // Nothing until the library has answered (cache or first scan), so the empty state never
            // flashes up in front of a library that is about to appear. Lazy URL avoids compiling
            // EmptyLibrary.qml when the user already has a library.
            Loader {
                id: emptyLoader

                readonly property bool hasOnlineOnlyHistory: (sidebar.current === "history" || sidebar.current === "mostPlayed" || sidebar.current === "loved")
                    && LibraryModel.count > 0
                readonly property bool shown: !root.showGallery && sidebar.current !== "settings"
                    && sidebar.current !== "radio" && sidebar.current !== "online"
                    && LibraryModel.ready && LibraryModel.totalCount === 0 && !hasOnlineOnlyHistory

                anchors.fill: parent
                active: shown || opacity > 0.01
                source: "EmptyLibrary.qml"
                opacity: shown ? 1 : 0
                visible: opacity > 0.01
                transform: Translate { y: Motion.reduceMotion ? 0 : emptyRise.value * 10 }

                Spring {
                    id: emptyRise
                    spec: Motion.smooth
                    target: emptyLoader.shown ? 0 : 1
                }

                Binding {
                    target: emptyLoader.item
                    property: "bottomInset"
                    value: playerBar.height + Theme.spacing.s32
                    when: emptyLoader.item !== null
                }

                Behavior on opacity {
                    NumberAnimation { duration: Motion.reduceMotion ? 0 : Motion.durationMedium; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
                }
            }

            // SongsPage is loaded by URL the moment the catalog arrives (not before Frame 1).
            Loader {
                id: songsLoader

                readonly property bool listActive: !root.showGallery
                    && (LibraryModel.totalCount > 0
                        || ((sidebar.current === "history" || sidebar.current === "mostPlayed" || sidebar.current === "loved")
                            && LibraryModel.count > 0))
                    && root.onSongList
                property bool built: false

                anchors.fill: parent
                active: built || listActive
                onListActiveChanged: if (listActive) built = true
                source: "SongsPage.qml"
                opacity: listActive ? 1 : 0
                visible: opacity > 0.01
                transform: Translate { y: Motion.reduceMotion ? 0 : songsRise.value * 10 }

                Spring {
                    id: songsRise
                    spec: Motion.smooth
                    target: songsLoader.listActive ? 0 : 1
                }

                Binding {
                    target: songsLoader.item
                    property: "bottomInset"
                    value: playerBar.height + Theme.spacing.s32
                    when: songsLoader.item !== null
                }
                Binding {
                    target: songsLoader.item
                    property: "title"
                    value: sidebar.current === "recent" ? qsTr("Recently Added")
                        : sidebar.current === "loved" ? qsTr("Loved")
                        : sidebar.current === "history" ? qsTr("History")
                        : sidebar.current === "mostPlayed" ? qsTr("Most Played")
                        : (sidebar.current === "playlist" || sidebar.current === "osuCollection" || sidebar.current === "savedView")
                            ? sidebar.activeCollectionName
                        : qsTr("Songs")
                    when: songsLoader.item !== null
                }
                Binding {
                    target: songsLoader.item
                    property: "titleFont"
                    value: (sidebar.current === "playlist" || sidebar.current === "osuCollection" || sidebar.current === "savedView")
                        ? Fonts.familyFor(sidebar.activeCollectionName) : ""
                    when: songsLoader.item !== null
                }
                Binding {
                    target: songsLoader.item
                    property: "activeSavedViewId"
                    value: sidebar.current === "savedView" ? sidebar.activeCollectionKey : ""
                    when: songsLoader.item !== null
                }
                Binding {
                    target: songsLoader.item
                    property: "emptyMessage"
                    value: sidebar.current === "loved" ? qsTr("Click the heart on any song to keep it here.")
                        : sidebar.current === "history" ? qsTr("Songs you play will appear here.")
                        : sidebar.current === "mostPlayed" ? qsTr("Your most played songs will rank here as you listen.")
                        : sidebar.current === "playlist" ? qsTr("This playlist is empty. Right-click any song to add it here.")
                        : ""
                    when: songsLoader.item !== null
                }
                Binding {
                    target: songsLoader.item
                    property: "listActive"
                    value: songsLoader.listActive
                    when: songsLoader.item !== null
                }
                Binding {
                    target: songsLoader.item
                    property: "osuExportNotice"
                    value: root.osuExportNotice
                    when: songsLoader.item !== null
                }
                Binding {
                    target: songsLoader.item
                    property: "osuExportNoticeError"
                    value: root.osuExportNoticeError
                    when: songsLoader.item !== null
                }

                Connections {
                    target: songsLoader.item
                    ignoreUnknownSignals: true
                    function onPlaylistCreated(id, name) { sidebar.selectPlaylist(id, name); }
                    function onPlaylistRenamed(name) {
                        sidebar.activeCollectionName = name;
                        root.applyPageScope();
                    }
                    function onPlaylistDeleted() { sidebar.select("songs"); }
                    function onSavedViewCreated(id, name) { sidebar.selectSavedView(id, name); }
                    function onSavedViewDeleted() {
                        sidebar.setSearchText("");
                        LibraryModel.filter = "";
                        LibraryModel.quickFilter = "";
                        sidebar.select("songs");
                    }
                    function onExportPlaylistRequested(id, _name) { root.openExportPlaylistDialog(id); }
                    function onExportOsuCollectionRequested(id, name) { root.openExportOsuCollectionDialog(id, name); }
                    function onGoToGroupRequested(kind, path) { root.openGroupDetail(kind, path); }
                    function onFileInfoRequested(path, title, artist, album, source, mapper, bpm) {
                        root.openFileInfo(path, title, artist, album, source, mapper, bpm);
                    }
                    function onCustomizeCategoriesRequested() {
                        sidebar.select("settings");
                    }
                    function onOsuExportNoticeChanged() {
                        const page = songsLoader.item as SongsPage;
                        if (page && page.osuExportNotice === "")
                            root.osuExportNotice = "";
                    }
                }

                Behavior on opacity {
                    NumberAnimation { duration: Motion.reduceMotion ? 0 : Motion.durationMedium; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
                }
            }

            // Albums, Artists, and Folders are loaded by URL on first visit (zero startup parse cost),
            // then kept alive so switching back preserves scroll position.
            Repeater {
                id: groupsRepeater
                model: [
                    { page: "albums", kind: "album" },
                    { page: "artists", kind: "artist" },
                    { page: "folders", kind: "folder" }
                ]

                delegate: Loader {
                    id: groupsLoader

                    required property var modelData
                    readonly property bool shown: root.showing(groupsLoader.modelData.page)
                    property bool built: false

                    anchors.fill: parent
                    onShownChanged: {
                        if (shown && !built) {
                            built = true;
                            groupsLoader.setSource("GroupsPage.qml", { kind: groupsLoader.modelData.kind });
                        }
                    }
                    opacity: groupsLoader.shown ? 1 : 0
                    visible: opacity > 0.01
                    transform: Translate { y: Motion.reduceMotion ? 0 : groupsRise.value * 10 }

                    Spring {
                        id: groupsRise
                        spec: Motion.smooth
                        target: groupsLoader.shown ? 0 : 1
                    }

                    Binding {
                        target: groupsLoader.item
                        property: "active"
                        value: groupsLoader.visible
                        when: groupsLoader.item !== null
                    }
                    Binding {
                        target: groupsLoader.item
                        property: "bottomInset"
                        value: playerBar.height + Theme.spacing.s32
                        when: groupsLoader.item !== null
                    }
                    Connections {
                        target: groupsLoader.item
                        ignoreUnknownSignals: true
                        function onGoToGroupRequested(kind, path) { root.openGroupDetail(kind, path); }
                        function onFileInfoRequested(path, title, artist, album, source, mapper, bpm) {
                            root.openFileInfo(path, title, artist, album, source, mapper, bpm);
                        }
                    }

                    Behavior on opacity {
                        NumberAnimation { duration: Motion.reduceMotion ? 0 : Motion.durationMedium; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
                    }
                }
            }

            Loader {
                id: radioLoader

                readonly property bool shown: !root.showGallery && (sidebar.current === "radio" || sidebar.current === "online")
                property bool built: false

                anchors.fill: parent
                active: radioLoader.built || radioLoader.shown
                onShownChanged: {
                    if (shown) built = true;
                    if (radioLoader.item) {
                        if (sidebar.current === "online") {
                            radioLoader.item.activeTab = 3;
                        } else if (sidebar.current === "radio" && radioLoader.item.activeTab === 3) {
                            radioLoader.item.activeTab = 0;
                        }
                    }
                }
                onLoaded: {
                    if (sidebar.current === "online") {
                        radioLoader.item.activeTab = 3;
                    }
                }
                Connections {
                    target: sidebar
                    function onCurrentChanged() {
                        if (!radioLoader.item)
                            return;
                        if (sidebar.current === "online") {
                            radioLoader.item.activeTab = 3;
                        } else if (sidebar.current === "radio" && radioLoader.item.activeTab === 3) {
                            radioLoader.item.activeTab = 0;
                        }
                    }
                }
                source: "RadioPage.qml"
                opacity: radioLoader.shown ? 1 : 0
                visible: opacity > 0.01
                transform: Translate { y: Motion.reduceMotion ? 0 : radioRise.value * 10 }

                Spring {
                    id: radioRise
                    spec: Motion.smooth
                    target: radioLoader.shown ? 0 : 1
                }

                Binding {
                    target: radioLoader.item
                    property: "bottomInset"
                    value: playerBar.height + Theme.spacing.s32
                    when: radioLoader.item !== null
                }

                Behavior on opacity {
                    NumberAnimation { duration: Motion.reduceMotion ? 0 : Motion.durationMedium; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
                }
            }

            Loader {
                id: settingsLoader

                readonly property bool shown: !root.showGallery && sidebar.current === "settings"
                property bool built: false

                anchors.fill: parent
                active: settingsLoader.built || settingsLoader.shown
                onShownChanged: if (shown) built = true
                source: "SettingsPage.qml"
                opacity: settingsLoader.shown ? 1 : 0
                visible: opacity > 0.01
                transform: Translate { y: Motion.reduceMotion ? 0 : settingsRise.value * 10 }

                Spring {
                    id: settingsRise
                    spec: Motion.smooth
                    target: settingsLoader.shown ? 0 : 1
                }

                Binding {
                    target: settingsLoader.item
                    property: "bottomInset"
                    value: playerBar.height + Theme.spacing.s32
                    when: settingsLoader.item !== null
                }
                Connections {
                    target: settingsLoader.item
                    ignoreUnknownSignals: true
                    function onOpenAbxRequested() { root.toggleAbx(); }
                    function onInspectDuplicatesRequested() {
                        root.showGallery = false;
                        sidebar.select("songs");
                        sidebar.setSearchText("is:dup");
                        LibraryModel.quickFilter = "";
                        LibraryModel.filter = "is:dup";
                        LibraryModel.sortBy = "title";
                        LibraryModel.sortDescending = false;
                    }
                }

                Behavior on opacity {
                    NumberAnimation { duration: Motion.reduceMotion ? 0 : Motion.durationMedium; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
                }
            }

            Loader {
                id: galleryLoader
                anchors.fill: parent
                active: root.showGallery || opacity > 0.01
                source: "Gallery.qml"
                opacity: root.showGallery ? 1 : 0
                visible: opacity > 0.01
                transform: Translate { y: Motion.reduceMotion ? 0 : galleryRise.value * 10 }

                Spring {
                    id: galleryRise
                    spec: Motion.smooth
                    target: root.showGallery ? 0 : 1
                }

                Binding {
                    target: galleryLoader.item
                    property: "bottomInset"
                    value: playerBar.height + Theme.spacing.s32
                    when: galleryLoader.item !== null
                }
                onStatusChanged: {
                    if (status === Loader.Error)
                        console.warn("Gallery failed to load");
                }

                Behavior on opacity {
                    NumberAnimation { duration: Motion.reduceMotion ? 0 : Motion.durationMedium; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
                }
            }
        }

        // Subtle dimming veil over the receding library as Now Playing rises.
        Rectangle {
            anchors.fill: parent
            color: "#000000"
            opacity: stageDepth.value * 0.24
            visible: opacity > 0.005
        }

        // Subtle, margin-hugging Kiai ambient edge lighting while browsing the collapsed main window.
        // Click-through, 0.00 ms idle cost outside Kiai Time, automatically yields when Now Playing opens.
        KiaiLightsItem {
            id: mainKiaiLights
            anchors.fill: parent
            ambientMode: true
            lightSurface: !Theme.dark
            active: !root.nowPlayingOpen && !Motion.reduceMotion
            kiai: PlaybackController.kiaiActive
            playing: PlaybackController.playing
            accentColor: PlaybackController.hasCoverAccent ? PlaybackController.coverAccent : Theme.color.accent
            timingPoints: PlaybackController.beatTimingPoints
            playbackRate: PlaybackController.speed
            beatOffsetMs: AppSettings.beatVisualOffsetMs
            beatIntensity: AppSettings.orbBeatIntensity
            energy: (PlaybackController.meterLeftRms + PlaybackController.meterRightRms) * 0.5

            Connections {
                target: PlaybackController
                function onTrackChanged(): void {
                    mainKiaiLights.reset();
                }
            }

            FrameAnimation {
                running: mainKiaiLights.animating
                onTriggered: {
                    mainKiaiLights.trackPositionMs = PlaybackController.extrapolatedPosition() * 1000.0;
                    mainKiaiLights.step(Math.min(50.0, Math.max(0.5, frameTime * 1000.0)));
                }
            }
        }

        PlayerBar {
            id: playerBar
            backdrop: pages
            queueOpen: root.queueOpen
            signalPathOpen: root.signalPathOpen
            speedOpen: root.speedOpen
            eqOpen: root.eqOpen
            coverHiddenForTransition: sharedCoverFlight.active
            nowPlayingOpen: root.nowPlayingOpen
            onQueueToggled: root.toggleQueue()
            onSignalPathToggled: root.toggleSignalPath()
            onSpeedToggled: root.toggleSpeed()
            onEqToggled: root.toggleEq()
            onNowPlayingRequested: root.nowPlayingOpen = !root.nowPlayingOpen
            onAddToPlaylistRequested: {
                if (PlaybackController.hasTrack)
                    root.addToPlaylistOpen = !root.addToPlaylistOpen;
            }
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: Theme.spacing.s16
            width: Math.min(parent.width - Theme.spacing.s48, 880)
            opacity: Math.max(0.0, 1.0 - stageDepth.value * 1.4)
            visible: opacity > 0.01
            enabled: !root.nowPlayingOpen
            transform: Translate { y: Motion.reduceMotion ? 0 : stageDepth.value * 20 }
        }
    }

    // Now Playing overlay: loaded by URL on first open (zero startup parse/shader cost),
    // primed via Qt.callLater so the very first open plays the full spring entrance cleanly.
    Loader {
        id: nowPlayingLoader

        readonly property bool shown: root.nowPlayingOpen
        property bool built: false
        property bool primed: false

        anchors.fill: parent
        z: 10
        active: nowPlayingLoader.built || nowPlayingLoader.shown
        onShownChanged: if (shown) built = true
        onLoaded: Qt.callLater(function() { nowPlayingLoader.primed = true; })
        source: "NowPlayingView.qml"

        Binding { target: nowPlayingLoader.item; property: "open"; value: root.nowPlayingOpen; when: nowPlayingLoader.item !== null && nowPlayingLoader.primed }
        Binding { target: nowPlayingLoader.item; property: "coverHiddenForTransition"; value: sharedCoverFlight.active; when: nowPlayingLoader.item !== null }
        Binding { target: nowPlayingLoader.item; property: "fullScreen"; value: root.immersiveFullScreen; when: nowPlayingLoader.item !== null }
        Binding { target: nowPlayingLoader.item; property: "cinemaMode"; value: root.cinemaMode; when: nowPlayingLoader.item !== null }
        Binding { target: nowPlayingLoader.item; property: "orbStageMode"; value: root.orbStageMode; when: nowPlayingLoader.item !== null }
        Binding { target: nowPlayingLoader.item; property: "queueOpen"; value: root.queueOpen; when: nowPlayingLoader.item !== null }
        Binding { target: nowPlayingLoader.item; property: "signalPathOpen"; value: root.signalPathOpen; when: nowPlayingLoader.item !== null }
        Binding { target: nowPlayingLoader.item; property: "speedOpen"; value: root.speedOpen; when: nowPlayingLoader.item !== null }
        Binding { target: nowPlayingLoader.item; property: "eqOpen"; value: root.eqOpen; when: nowPlayingLoader.item !== null }

        Connections {
            target: nowPlayingLoader.item
            ignoreUnknownSignals: true
            function onClosed() {
                root.cinemaMode = false;
                root.orbStageMode = false;
                root.nowPlayingOpen = false;
            }
            function onFullScreenToggled() { root.toggleFullScreen(); }
            function onAddToPlaylistRequested() {
                if (PlaybackController.hasTrack)
                    root.addToPlaylistOpen = !root.addToPlaylistOpen;
            }
            function onCinemaToggled() { root.toggleCinemaMode(); }
            function onOrbStageToggled() { root.toggleOrbStageMode(); }
            function onQueueToggled() { root.toggleQueue(); }
            function onSignalPathToggled() { root.toggleSignalPath(); }
            function onSpeedToggled() { root.toggleSpeed(); }
            function onEqToggled() { root.toggleEq(); }
            function onArtistClicked() {
                const cur = PlaybackController.currentPath;
                const normCur = cur.replace(/\\/g, "/").toLowerCase();
                const isOnline = normCur.startsWith("http://") || normCur.startsWith("https://")
                    || normCur.startsWith("online://")
                    || normCur.indexOf("/cache/streams/") >= 0
                    || String(PluginManager.activeOnlineTrack.id ?? "") !== "";
                if (isOnline && PlaybackController.artist !== "" && PluginManager.hasOnlineTrackPlugins) {
                    root.nowPlayingOpen = false;
                    root.showGallery = false;
                    sidebar.select("online");
                    PluginManager.closeOnlineAlbum();
                    PluginManager.closeOnlineArtist();
                    PluginManager.closeAccountPlaylist();
                    const activeArtistId = String(PluginManager.activeOnlineTrack.artistId ?? "");
                    const activePluginId = String(PluginManager.activeOnlineTrack.pluginId ?? "");
                    if (activeArtistId !== "" && activePluginId !== "") {
                        PluginManager.openOnlineArtist({
                            pluginId: activePluginId,
                            id: activeArtistId,
                            name: PlaybackController.artist
                        });
                    } else {
                        PluginManager.searchOnlineTracks(PlaybackController.artist);
                    }
                } else {
                    root.openGroupDetail("artist", cur);
                }
            }
        }
    }

    // Apple Music-style shared-element cover morph flying smoothly between PlayerBar and NowPlayingView.
    // Live-tracks the destination screen rect on every display frame so handoff has 0.00 px jump
    // even while stageDepth, NowPlayingView.slide, or lyricsSplit are still settling.
    Item {
        id: sharedCoverFlight
        anchors.fill: parent
        z: 15
        visible: active

        property bool active: false
        property bool openingMode: true
        property real progress: 0.0
        property real fromX: 0
        property real fromY: 0
        property real fromW: 44
        property real fromH: 44
        property real fromR: Theme.radius.r8
        property real toX: 0
        property real toY: 0
        property real toW: 280
        property real toH: 280
        property real toR: Theme.radius.r16

        function measureBarRect(): var {
            if (!playerBar.coverTarget)
                return null;
            const tl = playerBar.coverTarget.mapToItem(sharedCoverFlight, 0, 0);
            const br = playerBar.coverTarget.mapToItem(sharedCoverFlight,
                playerBar.coverTarget.width, playerBar.coverTarget.height);
            const w = Math.max(1, br.x - tl.x);
            const h = Math.max(1, br.y - tl.y);
            const ratio = playerBar.coverTarget.width > 0 ? (w / playerBar.coverTarget.width) : 1.0;
            return { x: tl.x, y: tl.y, width: w, height: h, radius: Theme.radius.r8 * ratio };
        }

        function syncLiveTarget(): bool {
            const dst = openingMode
                ? (nowPlayingLoader.item ? nowPlayingLoader.item.coverStageRect(sharedCoverFlight) : null)
                : measureBarRect();
            if (!dst || dst.width < 12)
                return false;
            toX = dst.x;
            toY = dst.y;
            toW = dst.width;
            toH = dst.height;
            toR = dst.radius;
            return true;
        }

        NumberAnimation {
            id: coverFlightAnim
            target: sharedCoverFlight
            property: "progress"
            from: 0.0
            to: 1.0
            duration: 380
            easing.type: Easing.BezierSpline
            easing.bezierCurve: [0.22, 1.0, 0.36, 1.0, 1.0, 1.0]
            onStopped: {
                if (sharedCoverFlight.active && sharedCoverFlight.progress >= 0.999) {
                    sharedCoverFlight.syncLiveTarget();
                    sharedCoverFlight.active = false;
                }
            }
        }

        FrameAnimation {
            running: sharedCoverFlight.active
            onTriggered: sharedCoverFlight.syncLiveTarget()
        }

        function launch(opening: bool): void {
            if (Motion.reduceMotion || AppSettings.reducedEffects || !PlaybackController.hasTrack
                || (opening && (root.cinemaMode || root.orbStageMode))) {
                coverFlightAnim.stop();
                active = false;
                return;
            }
            const startFlight = function() {
                if (opening !== root.nowPlayingOpen || (opening && (root.cinemaMode || root.orbStageMode))) {
                    coverFlightAnim.stop();
                    active = false;
                    return;
                }
                if (!nowPlayingLoader.item || !playerBar.coverTarget)
                    return;
                const wasActive = active;
                const prevX = curX;
                const prevY = curY;
                const prevW = curW;
                const prevH = curH;
                const prevR = curR;

                openingMode = opening;
                const barRect = measureBarRect();
                const npRect = nowPlayingLoader.item.coverStageRect(sharedCoverFlight);
                if (!barRect || !npRect || npRect.width < 60) {
                    if (wasActive) {
                        coverFlightAnim.stop();
                        active = false;
                    }
                    return;
                }

                if (wasActive) {
                    // Seamless mid-air reversal if toggled again before the previous flight finished.
                    fromX = prevX;
                    fromY = prevY;
                    fromW = prevW;
                    fromH = prevH;
                    fromR = prevR;
                } else {
                    const src = opening ? barRect : npRect;
                    fromX = src.x;
                    fromY = src.y;
                    fromW = src.width;
                    fromH = src.height;
                    fromR = src.radius;
                }

                const dst = opening ? npRect : barRect;
                toX = dst.x;
                toY = dst.y;
                toW = dst.width;
                toH = dst.height;
                toR = dst.radius;

                coverFlightAnim.stop();
                progress = 0.0;
                active = true;
                coverFlightAnim.start();
            };
            if (opening && !nowPlayingLoader.primed) {
                Qt.callLater(startFlight);
            } else {
                startFlight();
            }
        }

        readonly property real t: Math.max(0.0, Math.min(1.0, progress))
        readonly property real curX: fromX + (toX - fromX) * t
        readonly property real curY: fromY + (toY - fromY) * t
        readonly property real curW: fromW + (toW - fromW) * t
        readonly property real curH: fromH + (toH - fromH) * t
        readonly property real curR: fromR + (toR - fromR) * t

        // Pre-warmed fixed-size real cover: constant URL (no /r<px> suffix) and constant sourceSize
        // so the bitmap never cancels/reloads while width, height, and radius animate at 60–120 fps.
        Image {
            id: flightArtImage
            width: 512
            height: 512
            asynchronous: true
            cache: true
            smooth: true
            mipmap: true
            fillMode: Image.PreserveAspectCrop
            source: PlaybackController.artwork
            sourceSize: Qt.size(512, 512)
        }

        ShaderEffectSource {
            id: flightArtTexture
            sourceItem: flightArtImage
            hideSource: true
            live: sharedCoverFlight.active
            smooth: true
            mipmap: true
            textureSize: Qt.size(512, 512)
        }

        ShaderEffect {
            id: flightArtShader
            readonly property bool ready: flightArtImage.status === Image.Ready
            visible: ready
            x: sharedCoverFlight.curX
            y: sharedCoverFlight.curY
            width: sharedCoverFlight.curW
            height: sharedCoverFlight.curH
            property variant uSource: flightArtTexture
            property real uWidth: width
            property real uHeight: height
            property real uRadius: sharedCoverFlight.curR
            fragmentShader: "qrc:/opus/shaders/rounded_cover.frag.qsb"
        }

        // Only shown when the track genuinely has no cover artwork.
        Artwork {
            visible: !flightArtShader.ready
            x: sharedCoverFlight.curX
            y: sharedCoverFlight.curY
            width: sharedCoverFlight.curW
            height: sharedCoverFlight.curH
            radius: sharedCoverFlight.curR
            crossfade: false
            forceDarkPlaceholder: true
            source: ""
        }
    }

    // Floating glass panels: loaded by URL via setSource() with open:false then primed on next tick
    // so startup pays zero QML cost AND the very first open plays the full spring entrance.
    Loader {
        id: queueLoader
        property bool built: false
        property bool primed: false
        readonly property bool wantOpen: root.queueOpen
        z: 20
        anchors.right: parent.right
        anchors.rightMargin: Theme.spacing.s16
        anchors.top: parent.top
        anchors.topMargin: root.nowPlayingOpen ? 64 : Theme.spacing.s16
        anchors.bottom: parent.bottom
        anchors.bottomMargin: root.nowPlayingOpen ? Theme.spacing.s16 : (playerBar.height + Theme.spacing.s24)
        width: Math.min(360, main.width * 0.4)
        onWantOpenChanged: {
            if (wantOpen && !built) {
                built = true;
                queueLoader.setSource("QueuePanel.qml", {
                    backdrop: root.nowPlayingOpen ? nowPlayingLoader : pages,
                    open: false
                });
            }
        }
        onLoaded: Qt.callLater(function() { queueLoader.primed = true; })
        Binding { target: queueLoader.item; property: "backdrop"; value: root.nowPlayingOpen ? nowPlayingLoader : pages; when: queueLoader.item !== null }
        Binding { target: queueLoader.item; property: "open"; value: root.queueOpen; when: queueLoader.item !== null && queueLoader.primed }
        Connections {
            target: queueLoader.item
            ignoreUnknownSignals: true
            function onOpenChanged() {
                if (queueLoader.primed && queueLoader.item && root.queueOpen !== queueLoader.item.open)
                    root.queueOpen = queueLoader.item.open;
            }
        }
    }

    Loader {
        id: signalPathLoader
        property bool built: false
        property bool primed: false
        readonly property bool wantOpen: root.signalPathOpen
        z: 20
        anchors.right: parent.right
        anchors.rightMargin: Theme.spacing.s16
        anchors.top: parent.top
        anchors.topMargin: root.nowPlayingOpen ? 64 : Theme.spacing.s16
        width: Math.min(360, main.width * 0.4)
        height: item ? Math.min(item.implicitHeight, parent.height - (root.nowPlayingOpen ? 80 : playerBar.height + Theme.spacing.s48)) : 0
        onWantOpenChanged: {
            if (wantOpen && !built) {
                built = true;
                signalPathLoader.setSource("SignalPathPanel.qml", {
                    backdrop: root.nowPlayingOpen ? nowPlayingLoader : pages,
                    open: false
                });
            }
        }
        onLoaded: Qt.callLater(function() { signalPathLoader.primed = true; })
        Binding { target: signalPathLoader.item; property: "backdrop"; value: root.nowPlayingOpen ? nowPlayingLoader : pages; when: signalPathLoader.item !== null }
        Binding { target: signalPathLoader.item; property: "open"; value: root.signalPathOpen; when: signalPathLoader.item !== null && signalPathLoader.primed }
        Connections {
            target: signalPathLoader.item
            ignoreUnknownSignals: true
            function onOpenChanged() {
                if (signalPathLoader.primed && signalPathLoader.item && root.signalPathOpen !== signalPathLoader.item.open)
                    root.signalPathOpen = signalPathLoader.item.open;
            }
        }
    }

    Loader {
        id: speedLoader
        property bool built: false
        property bool primed: false
        readonly property bool wantOpen: root.speedOpen
        z: 20
        anchors.right: parent.right
        anchors.rightMargin: Theme.spacing.s16
        anchors.bottom: parent.bottom
        anchors.bottomMargin: root.nowPlayingOpen ? Theme.spacing.s24 : (playerBar.height + Theme.spacing.s24)
        width: Math.min(352, main.width * 0.4)
        height: item ? Math.min(item.implicitHeight, parent.height - (root.nowPlayingOpen ? 88 : playerBar.height + Theme.spacing.s48)) : 0
        onWantOpenChanged: {
            if (wantOpen && !built) {
                built = true;
                speedLoader.setSource("SpeedPanel.qml", {
                    backdrop: root.nowPlayingOpen ? nowPlayingLoader : pages,
                    open: false
                });
            }
        }
        onLoaded: Qt.callLater(function() { speedLoader.primed = true; })
        Binding { target: speedLoader.item; property: "backdrop"; value: root.nowPlayingOpen ? nowPlayingLoader : pages; when: speedLoader.item !== null }
        Binding { target: speedLoader.item; property: "open"; value: root.speedOpen; when: speedLoader.item !== null && speedLoader.primed }
        Connections {
            target: speedLoader.item
            ignoreUnknownSignals: true
            function onOpenChanged() {
                if (speedLoader.primed && speedLoader.item && root.speedOpen !== speedLoader.item.open)
                    root.speedOpen = speedLoader.item.open;
            }
        }
    }

    Loader {
        id: eqLoader
        property bool built: false
        property bool primed: false
        readonly property bool wantOpen: root.eqOpen
        z: 20
        anchors.right: parent.right
        anchors.rightMargin: Theme.spacing.s16
        anchors.bottom: parent.bottom
        anchors.bottomMargin: root.nowPlayingOpen ? Theme.spacing.s24 : (playerBar.height + Theme.spacing.s24)
        width: Math.min(448, main.width - Theme.spacing.s32)
        height: item ? Math.min(item.implicitHeight, parent.height - (root.nowPlayingOpen ? 88 : playerBar.height + Theme.spacing.s48)) : 0
        onWantOpenChanged: {
            if (wantOpen && !built) {
                built = true;
                eqLoader.setSource("EqualizerPanel.qml", {
                    backdrop: root.nowPlayingOpen ? nowPlayingLoader : pages,
                    open: false
                });
            }
        }
        onLoaded: Qt.callLater(function() { eqLoader.primed = true; })
        Binding { target: eqLoader.item; property: "backdrop"; value: root.nowPlayingOpen ? nowPlayingLoader : pages; when: eqLoader.item !== null }
        Binding { target: eqLoader.item; property: "open"; value: root.eqOpen; when: eqLoader.item !== null && eqLoader.primed }
        Connections {
            target: eqLoader.item
            ignoreUnknownSignals: true
            function onOpenChanged() {
                if (eqLoader.primed && eqLoader.item && root.eqOpen !== eqLoader.item.open)
                    root.eqOpen = eqLoader.item.open;
            }
        }
    }

    Loader {
        id: abxLoader
        property bool built: false
        property bool primed: false
        readonly property bool wantOpen: root.abxOpen
        z: 20
        anchors.right: parent.right
        anchors.rightMargin: Theme.spacing.s16
        anchors.top: parent.top
        anchors.topMargin: root.nowPlayingOpen ? 64 : Theme.spacing.s16
        anchors.bottom: parent.bottom
        anchors.bottomMargin: root.nowPlayingOpen ? Theme.spacing.s16 : (playerBar.height + Theme.spacing.s24)
        width: Math.min(420, main.width - Theme.spacing.s32)
        onWantOpenChanged: {
            if (wantOpen && !built) {
                built = true;
                abxLoader.setSource("AbxTestPanel.qml", {
                    backdrop: root.nowPlayingOpen ? nowPlayingLoader : pages,
                    open: false
                });
            }
        }
        onLoaded: Qt.callLater(function() { abxLoader.primed = true; })
        Binding { target: abxLoader.item; property: "backdrop"; value: root.nowPlayingOpen ? nowPlayingLoader : pages; when: abxLoader.item !== null }
        Binding { target: abxLoader.item; property: "open"; value: root.abxOpen; when: abxLoader.item !== null && abxLoader.primed }
        Connections {
            target: abxLoader.item
            ignoreUnknownSignals: true
            function onOpenChanged() {
                if (abxLoader.primed && abxLoader.item && root.abxOpen !== abxLoader.item.open)
                    root.abxOpen = abxLoader.item.open;
            }
        }
    }

    Loader {
        id: trackInfoLoader
        property bool built: false
        property bool primed: false
        readonly property bool wantOpen: root.trackInfoOpen
        z: 20
        anchors.right: parent.right
        anchors.rightMargin: Theme.spacing.s16
        anchors.top: parent.top
        anchors.topMargin: root.nowPlayingOpen ? 64 : Theme.spacing.s16
        anchors.bottom: parent.bottom
        anchors.bottomMargin: root.nowPlayingOpen ? Theme.spacing.s16 : (playerBar.height + Theme.spacing.s24)
        width: Math.min(392, main.width - Theme.spacing.s32)
        onWantOpenChanged: {
            if (wantOpen && !built) {
                built = true;
                trackInfoLoader.setSource("TrackInfoPanel.qml", {
                    backdrop: root.nowPlayingOpen ? nowPlayingLoader : pages,
                    open: false
                });
            }
        }
        onLoaded: Qt.callLater(function() { trackInfoLoader.primed = true; })
        Binding { target: trackInfoLoader.item; property: "backdrop"; value: root.nowPlayingOpen ? nowPlayingLoader : pages; when: trackInfoLoader.item !== null }
        Binding { target: trackInfoLoader.item; property: "open"; value: root.trackInfoOpen; when: trackInfoLoader.item !== null && trackInfoLoader.primed }
        Connections {
            target: trackInfoLoader.item
            ignoreUnknownSignals: true
            function onOpenChanged() {
                if (trackInfoLoader.primed && trackInfoLoader.item && root.trackInfoOpen !== trackInfoLoader.item.open)
                    root.trackInfoOpen = trackInfoLoader.item.open;
            }
        }
    }

    // Desktop floating lyrics window: created lazily only when opened (zero startup cost).
    Loader {
        active: AppSettings.desktopLyricsOpen
        source: "DesktopLyricsWindow.qml"
    }

    // Floating compact mini-player window (Ctrl+Shift+M): lazy-loaded on demand.
    Loader {
        active: AppSettings.miniPlayerOpen
        source: "MiniPlayerWindow.qml"
    }

    // Styled Opus system-tray popup menu: lazy-loaded on first right-click on the tray icon.
    Loader {
        id: trayMenuLoader
        property bool hasPendingOpen: false
        property int pendingX: 0
        property int pendingY: 0
        active: false
        source: "TrayMenuWindow.qml"
        onLoaded: {
            if (hasPendingOpen) {
                hasPendingOpen = false;
                const win = item as TrayMenuWindow;
                if (win)
                    win.openAt(pendingX, pendingY);
            }
        }

        Binding {
            target: trayMenuLoader.item
            property: "mainWindowVisible"
            value: root.visible && root.visibility !== Window.Minimized
            when: trayMenuLoader.item !== null
        }

        Connections {
            target: trayMenuLoader.item as TrayMenuWindow
            ignoreUnknownSignals: true
            function onShowMainWindowRequested() {
                root.showNormal();
                root.raise();
                root.requestActivate();
            }
            function onHideMainWindowRequested() {
                root.hide();
            }
            function onOpenSettingsRequested() {
                root.showNormal();
                root.raise();
                root.requestActivate();
                root.nowPlayingOpen = false;
                root.showGallery = false;
                sidebar.select("settings");
            }
            function onQuitAppRequested() {
                PluginManager.saveOnlineSession();
                root._opusForceQuit = true;
                root.closeDialogForceExit = true;
                AppSettings.quitApplication();
            }
        }
    }

    // Spotlight Command Palette (Ctrl+K): loaded by URL on first open (zero startup cost).
    Loader {
        id: paletteLoader
        property bool built: false
        property bool primed: false
        readonly property bool wantOpen: root.paletteOpen
        anchors.fill: parent
        z: 30
        onWantOpenChanged: {
            if (wantOpen && !built) {
                built = true;
                paletteLoader.setSource("CommandPalette.qml", {
                    backdrop: root.nowPlayingOpen ? nowPlayingLoader : pages,
                    open: false
                });
            }
        }
        onLoaded: Qt.callLater(function() { paletteLoader.primed = true; })
        Binding { target: paletteLoader.item; property: "backdrop"; value: root.nowPlayingOpen ? nowPlayingLoader : pages; when: paletteLoader.item !== null }
        Binding { target: paletteLoader.item; property: "open"; value: root.paletteOpen; when: paletteLoader.item !== null && paletteLoader.primed }
        Connections {
            target: paletteLoader.item
            ignoreUnknownSignals: true
            function onClosed() { root.paletteOpen = false; }
            function onNavigateRequested(pageName) {
                root.nowPlayingOpen = false;
                root.showGallery = false;
                sidebar.select(pageName);
            }
            function onOpenPlaylistRequested(id, name) {
                root.nowPlayingOpen = false;
                root.showGallery = false;
                sidebar.selectPlaylist(id, name);
            }
            function onOpenOsuCollectionRequested(name) {
                root.nowPlayingOpen = false;
                root.showGallery = false;
                sidebar.selectOsuCollection(name);
            }
            function onOpenSavedViewRequested(view) {
                root.nowPlayingOpen = false;
                root.showGallery = false;
                sidebar.selectSavedView(view.id, view.name);
                sidebar.setSearchText(view.filter);
                LibraryModel.filter = view.filter;
                LibraryModel.quickFilter = view.quickFilter;
                LibraryModel.sortBy = view.sortBy;
                LibraryModel.sortDescending = view.sortDescending;
            }
            function onToggleNowPlayingRequested() {
                if (PlaybackController.hasTrack || root.nowPlayingOpen)
                    root.nowPlayingOpen = !root.nowPlayingOpen;
            }
            function onToggleCinemaRequested() {
                if (PlaybackController.hasVideo || PlaybackController.hasStoryboard || root.cinemaMode)
                    root.toggleCinemaMode();
            }
            function onToggleQueueRequested() { root.toggleQueue(); }
            function onLocateTrackRequested() { root.locateCurrentTrack(); }
            function onToggleSignalPathRequested() { root.toggleSignalPath(); }
            function onToggleSpeedRequested() { root.toggleSpeed(); }
            function onToggleEqRequested() { root.toggleEq(); }
            function onToggleAbxRequested() { root.toggleAbx(); }
            function onToggleShortcutsRequested() { root.shortcutsOpen = !root.shortcutsOpen; }
            function onImportPlaylistRequested() { root.openImportPlaylistDialog(); }
        }
    }

    // Keyboard Shortcuts Cheat Sheet overlay (Ctrl+/): loaded by URL on first open.
    Loader {
        id: shortcutsLoader
        property bool built: false
        property bool primed: false
        readonly property bool wantOpen: root.shortcutsOpen
        anchors.fill: parent
        z: 35
        onWantOpenChanged: {
            if (wantOpen && !built) {
                built = true;
                shortcutsLoader.setSource("ShortcutsOverlay.qml", {
                    backdrop: root.nowPlayingOpen ? nowPlayingLoader : pages,
                    open: false
                });
            }
        }
        onLoaded: Qt.callLater(function() { shortcutsLoader.primed = true; })
        Binding { target: shortcutsLoader.item; property: "backdrop"; value: root.nowPlayingOpen ? nowPlayingLoader : pages; when: shortcutsLoader.item !== null }
        Binding { target: shortcutsLoader.item; property: "open"; value: root.shortcutsOpen; when: shortcutsLoader.item !== null && shortcutsLoader.primed }
        Connections {
            target: shortcutsLoader.item
            ignoreUnknownSignals: true
            function onClosed() { root.shortcutsOpen = false; }
        }
    }

    // Add-to-Playlist quick popover for the currently playing track (accessible from PlayerBar,
    // split Now Playing, Beat Orb stage, and Video / Storyboard Cinema stage).
    Loader {
        id: addToPlaylistLoader
        property bool built: false
        property bool primed: false
        readonly property bool wantOpen: root.addToPlaylistOpen && PlaybackController.hasTrack
        anchors.fill: parent
        z: 36
        onWantOpenChanged: {
            if (wantOpen && !built) {
                built = true;
                addToPlaylistLoader.setSource("AddToPlaylistPopover.qml", { open: false });
            }
        }
        onLoaded: Qt.callLater(function() { addToPlaylistLoader.primed = true; })
        Binding { target: addToPlaylistLoader.item; property: "open"; value: root.addToPlaylistOpen && PlaybackController.hasTrack; when: addToPlaylistLoader.item !== null && addToPlaylistLoader.primed }
        Binding {
            target: addToPlaylistLoader.item
            property: "trackPath"
            value: PluginManager.activeOnlineTrackKey !== "" ? PluginManager.activeOnlineTrackKey : PlaybackController.currentPath
            when: addToPlaylistLoader.item !== null
        }
        Binding { target: addToPlaylistLoader.item; property: "trackTitle"; value: PlaybackController.title; when: addToPlaylistLoader.item !== null }
        Binding { target: addToPlaylistLoader.item; property: "trackArtist"; value: PlaybackController.artist; when: addToPlaylistLoader.item !== null }
        Binding { target: addToPlaylistLoader.item; property: "darkSurface"; value: root.nowPlayingOpen; when: addToPlaylistLoader.item !== null }
        Binding {
            target: addToPlaylistLoader.item
            property: "accentColor"
            value: (root.nowPlayingOpen && PlaybackController.hasCoverAccent) ? PlaybackController.coverAccent : Theme.color.accent
            when: addToPlaylistLoader.item !== null
        }
        Connections {
            target: addToPlaylistLoader.item
            ignoreUnknownSignals: true
            function onClosed() { root.addToPlaylistOpen = false; }
        }
    }

    // The daily update check (UpdateChecker; off in Settings → About), well after startup.
    Timer {
        interval: 8000
        running: true
        onTriggered: UpdateChecker.checkIfDue()
    }

    // Floating playback error pill (only shown when a chosen track genuinely cannot be opened).
    Timer {
        id: errorToastTimer
        interval: 6000
        onTriggered: {
            PlaybackController.clearError();
            PluginManager.clearOnlineTracksError();
            PluginManager.clearCloudActionStatus();
            if (!PluginManager.onlineDownloading)
                PluginManager.clearOnlineDownloadStatus();
        }
    }

    readonly property string activeToastMessage: {
        if (PlaybackController.error !== "")
            return PlaybackController.error;
        if (PluginManager.onlineTracksError !== "")
            return PluginManager.onlineTracksError;
        if (PluginManager.cloudActionMessage !== "")
            return PluginManager.cloudActionMessage;
        if (!PluginManager.onlineDownloading && PluginManager.onlineDownloadStatus !== "")
            return PluginManager.onlineDownloadStatus;
        return "";
    }
    readonly property bool activeToastIsError: {
        if (PlaybackController.error !== "" || PluginManager.onlineTracksError !== "")
            return true;
        if (PluginManager.cloudActionMessage !== "")
            return !PluginManager.cloudActionOk;
        if (!PluginManager.onlineDownloading && PluginManager.onlineDownloadStatus !== "")
            return !PluginManager.onlineDownloadOk;
        return false;
    }

    Connections {
        target: PlaybackController
        function onStateChanged() {
            if (root.activeToastMessage !== "")
                errorToastTimer.restart();
            else
                errorToastTimer.stop();
        }
    }

    Connections {
        target: PluginManager
        function onOnlineTracksChanged() {
            if (PluginManager.onlineTracksError !== "")
                errorToastTimer.restart();
        }
        function onCloudActionChanged() {
            if (PluginManager.cloudActionMessage !== "")
                errorToastTimer.restart();
        }
        function onOnlineDownloadChanged() {
            if (!PluginManager.onlineDownloading && PluginManager.onlineDownloadStatus !== "")
                errorToastTimer.restart();
        }
    }

    Spring {
        id: errorToastSpring
        spec: Motion.snappy
        target: root.activeToastMessage !== "" ? 1.0 : 0.0
    }

    Rectangle {
        id: playbackErrorToast
        z: 55
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        anchors.topMargin: Theme.spacing.s16
        width: Math.min(parent.width - 2 * Theme.spacing.s32, errorToastRow.implicitWidth + 2 * Theme.spacing.s16)
        height: 40
        radius: height / 2
        color: Theme.color.surfaceRaised
        border.width: 1
        border.color: root.activeToastIsError ? Theme.color.danger : Theme.color.accent
        opacity: root.activeToastMessage !== "" ? 1.0 : 0.0
        visible: opacity > 0.01
        enabled: root.activeToastMessage !== ""
        transformOrigin: Item.Top
        scale: Motion.reduceMotion ? 1.0 : (0.95 + errorToastSpring.value * 0.05)
        transform: Translate { y: Motion.reduceMotion ? 0 : (1.0 - errorToastSpring.value) * -12 }

        Behavior on opacity {
            NumberAnimation {
                duration: Motion.reduceMotion ? 0 : (root.activeToastMessage !== "" ? Motion.durationShort : Motion.durationMicro)
                easing.type: Easing.BezierSpline
                easing.bezierCurve: root.activeToastMessage !== "" ? Motion.easeStandard : Motion.easeExit
            }
        }

        Row {
            id: errorToastRow
            anchors.centerIn: parent
            spacing: Theme.spacing.s8

            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                width: 8
                height: 8
                radius: 4
                color: root.activeToastIsError ? Theme.color.danger : Theme.color.accent
            }

            Label {
                anchors.verticalCenter: parent.verticalCenter
                width: Math.min(implicitWidth, root.width - 140)
                text: root.activeToastMessage
                textStyle: Theme.typography.callout
                color: Theme.color.labelPrimary
            }

            IconButton {
                anchors.verticalCenter: parent.verticalCenter
                width: 24
                height: 24
                iconSize: 14
                iconName: "close"
                iconColor: Theme.color.labelSecondary
                accessibleName: qsTr("Dismiss")
                onClicked: {
                    PlaybackController.clearError();
                    PluginManager.clearOnlineTracksError();
                    PluginManager.clearCloudActionStatus();
                    if (!PluginManager.onlineDownloading)
                        PluginManager.clearOnlineDownloadStatus();
                }
            }
        }
    }

    // Lazy native M3U8 / KGL / osu! collection.db file dialog (loaded by name on first use, zero startup cost).
    Loader {
        id: playlistDialogLoader
    }

    // Lazy playlist link / text / file import modal (zero startup cost).
    Loader {
        id: playlistImportModalLoader
        anchors.fill: parent
        z: 65
    }

    Connections {
        target: playlistImportModalLoader.item
        ignoreUnknownSignals: true
        function onChooseFileRequested() {
            root.openImportPlaylistFileDialog();
        }
    }

    Connections {
        target: playlistDialogLoader.item
        ignoreUnknownSignals: true
        function onPlaylistImportCompleted(result) {
            const modal = playlistImportModalLoader.item as PlaylistImportModal;
            if (modal)
                modal.applyResult(result);
        }
        function onOsuExportCompleted(result) {
            if (result && result.ok) {
                const count = result.exportedBeatmaps || 0;
                const backup = result.backupPath || "";
                root.osuExportNoticeError = false;
                root.osuExportNotice = backup !== ""
                    ? qsTr("Exported %1 osu! beatmaps to collection.db (backup saved).").arg(count)
                    : qsTr("Exported %1 osu! beatmaps to new collection.db.").arg(count);
            } else {
                root.osuExportNoticeError = true;
                root.osuExportNotice = (result && result.error) ? result.error : qsTr("Failed to export osu! collection.");
            }
        }
    }

    // Window-level drag-and-drop for local audio files, folders, and .m3u / .m3u8 playlists (read-only).
    // Disabled while Now Playing is open so its dedicated .lrc drop zone stays undisturbed.
    DropArea {
        id: windowDrop
        anchors.fill: parent
        z: 40
        enabled: !root.nowPlayingOpen
        keys: ["text/uri-list"]

        onEntered: drag => {
            if (drag.hasUrls && drag.urls.length > 0)
                drag.accept(Qt.CopyAction);
            else
                drag.accepted = false;
        }
        onDropped: drop => {
            if (!drop.hasUrls || drop.urls.length === 0)
                return;
            const mediaUrls = [];
            for (let i = 0; i < drop.urls.length; ++i) {
                const u = drop.urls[i];
                const lower = u.toString().toLowerCase();
                if (lower.endsWith(".m3u") || lower.endsWith(".m3u8")) {
                    UserLibrary.importPlaylistM3u8(u);
                } else if (lower.endsWith(".xspf") || lower.endsWith(".pls")) {
                    UserLibrary.importThirdPartyLibrary(u);
                } else if (lower.endsWith(".kgl")) {
                    PluginManager.importPlaylistFile(u);
                } else {
                    mediaUrls.push(u);
                }
            }
            if (mediaUrls.length > 0)
                PlaybackController.playDroppedUrls(mediaUrls, LibraryModel, false);
            drop.accept(Qt.CopyAction);
        }

        Loader {
            id: windowDropOverlay
            anchors.fill: parent
            active: windowDrop.containsDrag || opacity > 0.01
            opacity: windowDrop.containsDrag ? 1.0 : 0.0
            visible: opacity > 0.01

            Spring {
                id: dropCardPop
                spec: Motion.snappy
                target: windowDrop.containsDrag ? 1 : 0
            }

            Behavior on opacity {
                NumberAnimation {
                    duration: Motion.reduceMotion ? 0 : (windowDrop.containsDrag ? Motion.durationShort : Motion.durationMicro)
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: windowDrop.containsDrag ? Motion.easeStandard : Motion.easeExit
                }
            }

            sourceComponent: Rectangle {
                anchors.fill: parent
                color: Qt.rgba(0, 0, 0, Theme.dark ? 0.48 : 0.24)

                Rectangle {
                    anchors.centerIn: parent
                    width: Math.min(460, parent.width - 2 * Theme.spacing.s32)
                    height: dropHintCol.implicitHeight + 2 * Theme.spacing.s24
                    radius: Theme.radius.r20
                    color: Theme.color.surfaceRaised
                    border.width: 2
                    border.color: Theme.color.accent
                    scale: Motion.reduceMotion ? 1.0 : (0.94 + 0.06 * dropCardPop.value)

                    Column {
                        id: dropHintCol
                        anchors.centerIn: parent
                        width: parent.width - 2 * Theme.spacing.s24
                        spacing: Theme.spacing.s8

                        Icon {
                            anchors.horizontalCenter: parent.horizontalCenter
                            name: "songs"
                            size: 32
                            color: Theme.color.accent
                        }
                        Label {
                            width: parent.width
                            horizontalAlignment: Text.AlignHCenter
                            text: qsTr("Drop to Play or Import")
                            textStyle: Theme.typography.title2
                        }
                        Label {
                            width: parent.width
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.WordWrap
                            text: qsTr("Audio files and folders start playing immediately; .m3u / .m3u8 files import as a playlist.")
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }
                }
            }
        }
    }

    Shortcut {
        sequence: String(AppSettings.shortcuts.commandPalette ?? "Ctrl+K")
        autoRepeat: false
        enabled: !root.shortcutsOpen
        onActivated: root.paletteOpen = !root.paletteOpen
    }
    Shortcut {
        sequence: String(AppSettings.shortcuts.nextTrack ?? "Ctrl+Right")
        autoRepeat: false
        enabled: !root.shortcutsOpen && !root.textInputFocused && PlaybackController.hasTrack
        onActivated: PlaybackController.next()
    }
    Shortcut {
        sequence: String(AppSettings.shortcuts.previousTrack ?? "Ctrl+Left")
        autoRepeat: false
        enabled: !root.shortcutsOpen && !root.textInputFocused && PlaybackController.hasTrack
        onActivated: PlaybackController.previous()
    }
    Shortcut {
        sequence: String(AppSettings.shortcuts.seekForward ?? "Shift+Right")
        enabled: !root.shortcutsOpen && !root.textInputFocused && PlaybackController.hasTrack && PlaybackController.duration > 0
        onActivated: PlaybackController.seek(Math.min(PlaybackController.duration, PlaybackController.position + 5.0))
    }
    Shortcut {
        sequence: String(AppSettings.shortcuts.seekBackward ?? "Shift+Left")
        enabled: !root.shortcutsOpen && !root.textInputFocused && PlaybackController.hasTrack && PlaybackController.duration > 0
        onActivated: PlaybackController.seek(Math.max(0.0, PlaybackController.position - 5.0))
    }
    Shortcut {
        sequence: String(AppSettings.shortcuts.volumeUp ?? "Ctrl+Up")
        enabled: !root.shortcutsOpen && !root.textInputFocused
        onActivated: PlaybackController.volume = Math.min(1.0, PlaybackController.volume + 0.05)
    }
    Shortcut {
        sequence: String(AppSettings.shortcuts.volumeDown ?? "Ctrl+Down")
        enabled: !root.shortcutsOpen && !root.textInputFocused
        onActivated: PlaybackController.volume = Math.max(0.0, PlaybackController.volume - 0.05)
    }
    Shortcut {
        sequence: String(AppSettings.shortcuts.toggleMute ?? "Ctrl+M")
        autoRepeat: false
        enabled: !root.shortcutsOpen
        onActivated: {
            if (PlaybackController.volume > 0) {
                root.lastMuteVolume = PlaybackController.volume;
                PlaybackController.volume = 0;
            } else {
                PlaybackController.volume = root.lastMuteVolume > 0 ? root.lastMuteVolume : 0.8;
            }
        }
    }
    Shortcut {
        sequence: String(AppSettings.shortcuts.speedUp ?? "Ctrl+]")
        enabled: !root.shortcutsOpen
        onActivated: PlaybackController.speed = Math.min(4.0, Math.round((PlaybackController.speed + 0.05) * 100) / 100)
    }
    Shortcut {
        sequence: String(AppSettings.shortcuts.speedDown ?? "Ctrl+[")
        enabled: !root.shortcutsOpen
        onActivated: PlaybackController.speed = Math.max(0.25, Math.round((PlaybackController.speed - 0.05) * 100) / 100)
    }
    Shortcut {
        sequence: String(AppSettings.shortcuts.speedReset ?? "Ctrl+0")
        autoRepeat: false
        enabled: !root.shortcutsOpen
        onActivated: PlaybackController.speed = 1.0
    }

    Shortcut {
        sequence: String(AppSettings.shortcuts.desktopLyrics ?? "Ctrl+Shift+L")
        autoRepeat: false
        enabled: !root.shortcutsOpen
        onActivated: {
            if (AppSettings.desktopLyricsOpen && AppSettings.desktopLyricsLocked) {
                AppSettings.desktopLyricsLocked = false;
            } else {
                AppSettings.desktopLyricsOpen = !AppSettings.desktopLyricsOpen;
            }
        }
    }
    Shortcut {
        sequence: String(AppSettings.shortcuts.miniPlayer ?? "Ctrl+Shift+M")
        autoRepeat: false
        enabled: !root.shortcutsOpen
        onActivated: AppSettings.miniPlayerOpen = !AppSettings.miniPlayerOpen
    }
    Shortcut {
        sequence: "Ctrl+Shift+G"
        autoRepeat: false
        enabled: !root.shortcutsOpen
        onActivated: root.showGallery = !root.showGallery
    }
    Shortcut {
        sequence: String(AppSettings.shortcuts.openSettings ?? "Ctrl+,")
        autoRepeat: false
        enabled: !root.shortcutsOpen
        onActivated: sidebar.select("settings")
    }
    // DESIGN_SYSTEM §11: Space plays and pauses (text fields & Lyrics Studio keep their own Space).
    Shortcut {
        sequence: String(AppSettings.shortcuts.playPause ?? "Space")
        autoRepeat: false
        enabled: !root.shortcutsOpen && !root.textInputFocused
            && !(nowPlayingLoader.item && nowPlayingLoader.item.lyricsStudioOpen)
            && PlaybackController.hasTrack
        onActivated: PlaybackController.togglePlay()
    }
    Shortcut {
        sequence: String(AppSettings.shortcuts.focusSearch ?? "Ctrl+F")
        autoRepeat: false
        enabled: !root.shortcutsOpen
        onActivated: sidebar.focusSearch()
    }
    Shortcut {
        sequence: String(AppSettings.shortcuts.queue ?? "Ctrl+Q")
        autoRepeat: false
        enabled: !root.shortcutsOpen
        onActivated: root.toggleQueue()
    }
    Shortcut {
        sequence: String(AppSettings.shortcuts.locateTrack ?? "Ctrl+G")
        autoRepeat: false
        enabled: !root.shortcutsOpen && PlaybackController.hasTrack
        onActivated: root.locateCurrentTrack()
    }
    Shortcut {
        sequence: String(AppSettings.shortcuts.nowPlaying ?? "Ctrl+L")
        autoRepeat: false
        enabled: !root.shortcutsOpen && (PlaybackController.hasTrack || root.nowPlayingOpen)
        onActivated: root.nowPlayingOpen = !root.nowPlayingOpen
    }
    Shortcut {
        sequence: "Ctrl+B"
        autoRepeat: false
        enabled: !root.shortcutsOpen && PlaybackController.hasTrack
        onActivated: UserLibrary.addTrackBookmark(PlaybackController.currentPath, PlaybackController.position)
    }
    Shortcut {
        sequence: "Ctrl+J"
        autoRepeat: false
        enabled: !root.shortcutsOpen && PlaybackController.hasTrack && PlaybackController.duration > 0
        onActivated: PlaybackController.jumpToChorusPreview()
    }
    Shortcut {
        sequence: String(AppSettings.shortcuts.toggleFullScreen ?? "F11")
        autoRepeat: false
        enabled: !root.shortcutsOpen
        onActivated: root.toggleFullScreen()
    }
    Shortcut {
        sequence: String(AppSettings.shortcuts.shortcuts ?? "Ctrl+/")
        autoRepeat: false
        enabled: !root.shortcutsOpen
        onActivated: root.shortcutsOpen = !root.shortcutsOpen
    }
    Shortcut {
        sequence: "C"
        autoRepeat: false
        enabled: root.nowPlayingOpen && !root.paletteOpen && !root.shortcutsOpen
            && !root.textInputFocused && !root.addToPlaylistOpen && !root.trackInfoOpen
            && !(nowPlayingLoader.item && (nowPlayingLoader.item.onlineLyricsOpen || nowPlayingLoader.item.lyricsStudioOpen))
            && (PlaybackController.hasVideo || PlaybackController.hasStoryboard || root.cinemaMode)
        onActivated: root.toggleCinemaMode()
    }
    Shortcut {
        sequence: "O"
        autoRepeat: false
        enabled: root.nowPlayingOpen && !root.paletteOpen && !root.shortcutsOpen
            && !root.textInputFocused && !root.addToPlaylistOpen && !root.trackInfoOpen
            && !(nowPlayingLoader.item && (nowPlayingLoader.item.onlineLyricsOpen || nowPlayingLoader.item.lyricsStudioOpen))
            && (PlaybackController.hasTrack || root.orbStageMode)
        onActivated: root.toggleOrbStageMode()
    }
    Shortcut {
        sequence: "Escape"
        autoRepeat: false
        enabled: root.closeDialogOpen || root.addToPlaylistOpen || root.abxOpen || root.immersiveFullScreen
            || root.cinemaMode || root.orbStageMode || root.shortcutsOpen || root.paletteOpen
            || root.trackInfoOpen || root.eqOpen || root.speedOpen || root.signalPathOpen
            || root.queueOpen || root.nowPlayingOpen
            || (radioLoader.shown && radioLoader.item !== null)
        onActivated: {
            if (root.closeDialogOpen) {
                root.closeDialogOpen = false;
            } else if (root.addToPlaylistOpen) {
                root.addToPlaylistOpen = false;
            } else if (root.shortcutsOpen) {
                if (shortcutsLoader.item && shortcutsLoader.item.capturingAction !== "")
                    shortcutsLoader.item.capturingAction = "";
                else
                    root.shortcutsOpen = false;
            } else if (root.paletteOpen) {
                root.paletteOpen = false;
            } else if (root.abxOpen) {
                root.abxOpen = false;
            } else if (root.trackInfoOpen) {
                if (trackInfoLoader.item && trackInfoLoader.item.editing)
                    trackInfoLoader.item.editing = false;
                else
                    root.trackInfoOpen = false;
            } else if (root.eqOpen) {
                root.eqOpen = false;
            } else if (root.speedOpen) {
                root.speedOpen = false;
            } else if (root.signalPathOpen) {
                root.signalPathOpen = false;
            } else if (root.queueOpen) {
                if (queueLoader.item && queueLoader.item.savingPlaylist)
                    queueLoader.item.savingPlaylist = false;
                else
                    root.queueOpen = false;
            } else if (root.nowPlayingOpen && nowPlayingLoader.item && nowPlayingLoader.item.closeOpenPopover()) {
                return;
            } else if (root.immersiveFullScreen) {
                root.exitFullScreen();
            } else if (root.cinemaMode) {
                root.cinemaMode = false;
            } else if (root.orbStageMode) {
                root.orbStageMode = false;
            } else if (root.nowPlayingOpen) {
                root.nowPlayingOpen = false;
            } else if (radioLoader.shown && radioLoader.item && typeof radioLoader.item.handleEscape === "function") {
                radioLoader.item.handleEscape();
            }
        }
    }

    // Close main window confirmation modal (minimize to system tray vs quit completely + Don't ask again)
    Item {
        id: closeConfirmOverlay
        anchors.fill: parent
        z: 120
        visible: root.closeDialogOpen

        Rectangle {
            anchors.fill: parent
            color: Qt.rgba(0, 0, 0, 0.56)

            MouseArea {
                anchors.fill: parent
                onClicked: root.closeDialogOpen = false
            }
        }

        Rectangle {
            id: closeConfirmCard
            anchors.centerIn: parent
            width: Math.min(parent.width - 48, 420)
            height: closeConfirmCol.implicitHeight + 2 * Theme.spacing.s24
            radius: Theme.radius.r16
            color: Theme.color.surfaceRaised
            border.width: 1
            border.color: Theme.color.glassEdge

            MouseArea {
                anchors.fill: parent
            }

            Column {
                id: closeConfirmCol
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: Theme.spacing.s24
                spacing: Theme.spacing.s16

                Column {
                    width: parent.width
                    spacing: Theme.spacing.s4

                    Label {
                        width: parent.width
                        text: qsTr("Close Opus")
                        textStyle: Theme.typography.title2
                    }
                    Label {
                        width: parent.width
                        wrapMode: Text.WordWrap
                        text: qsTr("Choose what should happen when closing the main window:")
                        textStyle: Theme.typography.callout
                        color: Theme.color.labelSecondary
                    }
                }

                Column {
                    width: parent.width
                    spacing: Theme.spacing.s8

                    // Option 1: Minimize to system tray
                    Rectangle {
                        width: parent.width
                        height: optTrayCol.implicitHeight + 2 * Theme.spacing.s12
                        radius: Theme.radius.r12
                        color: root.closeChoiceTray
                            ? Qt.rgba(Theme.color.accent.r, Theme.color.accent.g, Theme.color.accent.b, 0.14)
                            : optTrayArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceSunken
                        border.width: 1
                        border.color: root.closeChoiceTray ? Theme.color.accent : Theme.color.separator

                        Rectangle {
                            id: optTrayDot
                            anchors.left: parent.left
                            anchors.leftMargin: Theme.spacing.s12
                            anchors.verticalCenter: parent.verticalCenter
                            width: 18
                            height: 18
                            radius: 9
                            color: "transparent"
                            border.width: root.closeChoiceTray ? 5 : 1.5
                            border.color: root.closeChoiceTray ? Theme.color.accent : Theme.color.labelTertiary
                        }

                        Column {
                            id: optTrayCol
                            anchors.left: optTrayDot.right
                            anchors.leftMargin: Theme.spacing.s12
                            anchors.right: parent.right
                            anchors.rightMargin: Theme.spacing.s12
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 2

                            Label {
                                width: parent.width
                                text: qsTr("Minimize to system tray")
                                textStyle: Theme.typography.body
                            }
                            Label {
                                width: parent.width
                                wrapMode: Text.WordWrap
                                text: qsTr("Keep music playing in the background; click the tray icon to restore.")
                                textStyle: Theme.typography.caption
                                color: Theme.color.labelSecondary
                            }
                        }

                        MouseArea {
                            id: optTrayArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: root.closeChoiceTray = true
                        }
                    }

                    // Option 2: Quit completely
                    Rectangle {
                        width: parent.width
                        height: optQuitCol.implicitHeight + 2 * Theme.spacing.s12
                        radius: Theme.radius.r12
                        color: !root.closeChoiceTray
                            ? Qt.rgba(Theme.color.accent.r, Theme.color.accent.g, Theme.color.accent.b, 0.14)
                            : optQuitArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceSunken
                        border.width: 1
                        border.color: !root.closeChoiceTray ? Theme.color.accent : Theme.color.separator

                        Rectangle {
                            id: optQuitDot
                            anchors.left: parent.left
                            anchors.leftMargin: Theme.spacing.s12
                            anchors.verticalCenter: parent.verticalCenter
                            width: 18
                            height: 18
                            radius: 9
                            color: "transparent"
                            border.width: !root.closeChoiceTray ? 5 : 1.5
                            border.color: !root.closeChoiceTray ? Theme.color.accent : Theme.color.labelTertiary
                        }

                        Column {
                            id: optQuitCol
                            anchors.left: optQuitDot.right
                            anchors.leftMargin: Theme.spacing.s12
                            anchors.right: parent.right
                            anchors.rightMargin: Theme.spacing.s12
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 2

                            Label {
                                width: parent.width
                                text: qsTr("Quit Opus completely")
                                textStyle: Theme.typography.body
                            }
                            Label {
                                width: parent.width
                                wrapMode: Text.WordWrap
                                text: qsTr("Stop playback and exit the application.")
                                textStyle: Theme.typography.caption
                                color: Theme.color.labelSecondary
                            }
                        }

                        MouseArea {
                            id: optQuitArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: root.closeChoiceTray = false
                        }
                    }
                }

                // Don't ask again checkbox row
                Item {
                    width: parent.width
                    height: Math.max(24, dontAskCol.implicitHeight)

                    Rectangle {
                        id: dontAskBox
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        width: 18
                        height: 18
                        radius: 5
                        color: root.closeDontAskAgain ? Theme.color.accent : Theme.color.surfaceSunken
                        border.width: 1
                        border.color: root.closeDontAskAgain ? Theme.color.accent : Theme.color.separator

                        // An icon, not a "✓" character: no UI face has that glyph, and the
                        // system font fallback it triggers costs ~0.4 s before the first frame.
                        Icon {
                            anchors.centerIn: parent
                            visible: root.closeDontAskAgain
                            name: "check"
                            size: 14
                            color: Theme.color.onAccentFill
                        }
                    }

                    Column {
                        id: dontAskCol
                        anchors.left: dontAskBox.right
                        anchors.leftMargin: Theme.spacing.s8
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 1

                        Label {
                            width: parent.width
                            text: qsTr("Don't ask again")
                            textStyle: Theme.typography.callout
                        }
                        Label {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            text: qsTr("You can change this anytime in Settings.")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelTertiary
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.closeDontAskAgain = !root.closeDontAskAgain
                    }
                }

                Item {
                    width: parent.width
                    height: 36

                    Row {
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s8

                        Button {
                            height: 34
                            variant: "secondary"
                            text: qsTr("Cancel")
                            onClicked: root.closeDialogOpen = false
                        }

                        Button {
                            height: 34
                            variant: "primary"
                            text: qsTr("Confirm")
                            onClicked: {
                                if (root.closeDontAskAgain) {
                                    AppSettings.closeToTray = root.closeChoiceTray;
                                    AppSettings.askOnClose = false;
                                }
                                root.closeDialogOpen = false;
                                if (root.closeChoiceTray) {
                                    root.hide();
                                } else {
                                    PluginManager.saveOnlineSession();
                                    root._opusForceQuit = true;
                                    root.closeDialogForceExit = true;
                                    AppSettings.quitApplication();
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
