// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import Opus.Design

/// Internet Radio & Podcast RSS page: tune into any HTTP/HTTPS audio stream or RSS 2.0
/// podcast feed through Opus's full 64-bit Hi-Fi DSP chain and manage saved entries in user.db.
Item {
    id: page

    property real bottomInset: 0
    /// 0 = Internet Radio, 1 = Podcasts (RSS), 2 = Network Libraries (Subsonic / Jellyfin / WebDAV),
    /// 3 = Online Music Search (powered by enabled searchTracks plugins)
    property int activeTab: 0
    property real tabOpacity: 1.0
    property real tabSlideY: 0.0
    property bool cloudPlaylistsAutoTried: false
    property bool hotKeywordsAutoTried: false
    property var cloudCollectTrack: null
    property string onlineSearchPlatformFilter: ""
    property string onlineSearchType: "track"
    property int onlineArtistSubTab: 0 // 0 = All Songs, 1 = Albums, 2 = About Artist
    property string artistSongSearchText: ""
    property bool onlineSuggestionsOpen: false
    property string cloudPlaylistPlatformFilter: ""
    property string cloudTrackFilterText: ""
    readonly property bool showingOpenOnlineAlbum: page.activeTab === 3 && PluginManager.onlineAlbumOpen
    readonly property bool showingOpenOnlineArtist: page.activeTab === 3 && !PluginManager.onlineAlbumOpen && PluginManager.onlineArtistOpen
    readonly property bool showingOpenCloudPlaylist: page.activeTab === 3
        && !PluginManager.onlineAlbumOpen && !PluginManager.onlineArtistOpen
        && PluginManager.activeCloudPlaylistName !== ""
    property var filteredCloudTrackEntries: []
    property var pagedCloudTrackEntries: []
    property int cloudPlaylistPage: 1
    readonly property int cloudPlaylistTotalPages: AppSettings.playlistPageSize <= 0
        ? 1
        : Math.max(1, Math.ceil(page.filteredCloudTrackEntries.length / AppSettings.playlistPageSize))
    readonly property int cloudPageStartIndex: AppSettings.playlistPageSize <= 0
        ? 0
        : (page.cloudPlaylistPage - 1) * AppSettings.playlistPageSize
    property var pendingCloudRemoveTrack: null
    property real pendingRemoveScrollY: -1
    property string lastCloudPlaylistId: ""
    property int cloudLocatedFlashIndex: -1

    /// Compact play count: Chinese and Japanese count in steps of 10^4 (万) and 10^8 (亿 / 億),
    /// English in thousands (K, M, B).
    function formatPlayCount(n: real): string {
        if (!(n > 0))
            return "";
        if (LanguageManager.effectiveLanguage !== "en") {
            if (n >= 1e8)
                //: Play count in units of 10^8: "%1亿" in Chinese, "%1億" in Japanese. Not shown in English.
                return qsTr("%1 × 10^8").arg((n / 1e8).toFixed(1));
            if (n >= 1e4)
                //: Play count in units of 10^4: "%1万" in Chinese and Japanese. Not shown in English.
                return qsTr("%1 × 10^4").arg((n / 1e4).toFixed(1));
            return String(Math.round(n));
        }
        if (n >= 1e9)
            return (n / 1e9).toFixed(1) + "B";
        if (n >= 1e6)
            return (n / 1e6).toFixed(1) + "M";
        if (n >= 1e3)
            return (n / 1e3).toFixed(1) + "K";
        return String(Math.round(n));
    }

    function runOnlineSearch(keyword: string, type: string, loadMore: bool): void {
        const kw = keyword.trim();
        const t = type !== "" ? type : page.onlineSearchType;
        page.onlineSearchType = t;
        page.onlineSuggestionsOpen = false;
        suggestDebounce.stop();
        PluginManager.clearOnlineSearchSuggestions();
        if (kw === "") {
            PluginManager.clearOnlineTracks();
            return;
        }
        PluginManager.searchOnline(kw, t, page.onlineSearchPlatformFilter, loadMore);
    }

    Timer {
        id: suggestDebounce
        interval: 220
        repeat: false
        onTriggered: {
            if (onlineTrackInput.activeFocus && onlineTrackInput.text.trim().length >= 1) {
                PluginManager.requestOnlineSearchSuggestions(
                    onlineTrackInput.text, page.onlineSearchPlatformFilter);
            }
        }
    }

    function isCloudTrackCurrentlyPlaying(t): bool {
        if (!t || !PlaybackController.hasTrack)
            return false;
        const rowPluginId = String(t.pluginId ?? "");
        const rowTrackId = String(t.id ?? "");
        const activeTrack = PluginManager.activeOnlineTrack;
        if (rowPluginId !== "" && rowTrackId !== ""
            && String(activeTrack.pluginId ?? "") === rowPluginId
            && String(activeTrack.id ?? "") === rowTrackId)
            return true;
        const rowUrl = String(t.streamUrl ?? "");
        if (rowUrl !== "" && PlaybackController.currentPath === rowUrl)
            return true;
        const rowLocalPath = String(t.localPath ?? "");
        if (rowLocalPath !== "" && PlaybackController.currentPath === rowLocalPath)
            return true;
        return false;
    }

    readonly property int cloudPlayingRawIndex: {
        void PlaybackController.hasTrack;
        void PlaybackController.currentPath;
        void PluginManager.activeOnlineTrack;
        if (!page.showingOpenCloudPlaylist || !PlaybackController.hasTrack)
            return -1;
        const all = PluginManager.accountPlaylistTracks;
        for (let i = 0; i < all.length; ++i) {
            if (page.isCloudTrackCurrentlyPlaying(all[i]))
                return i;
        }
        return -1;
    }

    readonly property int cloudPlayingFilteredIndex: {
        void PlaybackController.hasTrack;
        void PlaybackController.currentPath;
        void PluginManager.activeOnlineTrack;
        if (!page.showingOpenCloudPlaylist || !PlaybackController.hasTrack)
            return -1;
        const entries = page.filteredCloudTrackEntries;
        for (let i = 0; i < entries.length; ++i) {
            if (page.isCloudTrackCurrentlyPlaying(entries[i].track))
                return i;
        }
        return -1;
    }

    Timer {
        id: cloudLocatedFlashReset
        interval: 1600
        repeat: false
        onTriggered: page.cloudLocatedFlashIndex = -1
    }

    function handleEscape(): bool {
        if (page.pendingCloudRemoveTrack !== null) {
            page.pendingCloudRemoveTrack = null;
            return true;
        }
        if (page.cloudCollectTrack !== null) {
            page.cloudCollectTrack = null;
            return true;
        }
        if (page.onlineSuggestionsOpen) {
            page.onlineSuggestionsOpen = false;
            return true;
        }
        if (PluginManager.onlineAlbumOpen) {
            PluginManager.closeOnlineAlbum();
            return true;
        }
        if (PluginManager.onlineArtistOpen) {
            PluginManager.closeOnlineArtist();
            return true;
        }
        if (page.showingOpenCloudPlaylist) {
            PluginManager.closeAccountPlaylist();
            return true;
        }
        return false;
    }

    function locateCurrentTrack(): bool {
        if (!page.showingOpenCloudPlaylist || !PlaybackController.hasTrack)
            return false;
        let targetIdx = page.cloudPlayingFilteredIndex;
        if (targetIdx < 0 && page.cloudPlayingRawIndex >= 0 && page.cloudTrackFilterText.trim() !== "") {
            page.cloudTrackFilterText = "";
            cloudFilterDebounce.stop();
            page.rebuildFilteredCloudTracks();
            targetIdx = page.cloudPlayingRawIndex;
        }
        if (targetIdx < 0 || targetIdx >= page.filteredCloudTrackEntries.length)
            return false;
        const pageSize = AppSettings.playlistPageSize;
        const targetPage = pageSize > 0 ? Math.floor(targetIdx / pageSize) + 1 : 1;
        if (page.cloudPlaylistPage !== targetPage) {
            page.cloudPlaylistPage = targetPage;
            page.rebuildPagedCloudTracks();
        }
        const localIdx = Math.max(0, targetIdx - page.cloudPageStartIndex);
        cloudPlaylistScroller.snapToCurrent();
        cloudPlaylistView.positionViewAtIndex(localIdx, ListView.Center);
        cloudPlaylistScroller.snapToCurrent();
        page.cloudLocatedFlashIndex = targetIdx;
        cloudLocatedFlashReset.restart();
        return true;
    }

    function rebuildPagedCloudTracks(): void {
        const filtered = page.filteredCloudTrackEntries;
        const pageSize = AppSettings.playlistPageSize;
        if (pageSize <= 0) {
            if (page.cloudPlaylistPage !== 1)
                page.cloudPlaylistPage = 1;
            page.pagedCloudTrackEntries = filtered;
            return;
        }
        const totalPages = Math.max(1, Math.ceil(filtered.length / pageSize));
        const clamped = Math.max(1, Math.min(totalPages, page.cloudPlaylistPage));
        if (page.cloudPlaylistPage !== clamped)
            page.cloudPlaylistPage = clamped;
        const start = (clamped - 1) * pageSize;
        page.pagedCloudTrackEntries = filtered.slice(start, start + pageSize);
    }

    function jumpToCloudPlaylistPage(targetPage: int): void {
        const clamped = Math.max(1, Math.min(page.cloudPlaylistTotalPages, targetPage));
        if (clamped === page.cloudPlaylistPage)
            return;
        page.cloudPlaylistPage = clamped;
        page.rebuildPagedCloudTracks();
        cloudPlaylistView.contentY = cloudPlaylistView.originY;
        cloudPlaylistScroller.snapToCurrent();
    }

    function rebuildFilteredCloudTracks(): void {
        const all = PluginManager.accountPlaylistTracks;
        const q = page.cloudTrackFilterText.trim().toLowerCase();
        const out = [];
        if (q === "") {
            for (let i = 0; i < all.length; ++i) {
                out.push({ origIndex: i, track: all[i] });
            }
        } else {
            for (let i = 0; i < all.length; ++i) {
                const t = all[i];
                const ti = String(t.title ?? "").toLowerCase();
                const ar = String(t.artist ?? "").toLowerCase();
                const al = String(t.album ?? "").toLowerCase();
                if (ti.indexOf(q) >= 0 || ar.indexOf(q) >= 0 || al.indexOf(q) >= 0) {
                    out.push({ origIndex: i, track: t });
                }
            }
        }
        page.filteredCloudTrackEntries = out;
        page.rebuildPagedCloudTracks();
    }

    Timer {
        id: cloudFilterDebounce
        interval: 120
        repeat: false
        onTriggered: {
            page.cloudPlaylistPage = 1;
            page.rebuildFilteredCloudTracks();
        }
    }

    onCloudTrackFilterTextChanged: cloudFilterDebounce.restart()

    Timer {
        id: artistSongSearchDebounce
        interval: 280
        repeat: false
        onTriggered: PluginManager.searchOnlineArtistSongs(page.artistSongSearchText)
    }

    Connections {
        target: AppSettings
        function onPlaylistPageSizeChanged(): void {
            page.cloudPlaylistPage = 1;
            page.rebuildPagedCloudTracks();
            cloudPlaylistView.contentY = cloudPlaylistView.originY;
            cloudPlaylistScroller.snapToCurrent();
        }
    }

    Connections {
        target: PluginManager
        function onAccountPlaylistTracksChanged(): void {
            const curPlId = PluginManager.activeCloudPlaylistId;
            if (curPlId !== page.lastCloudPlaylistId) {
                page.lastCloudPlaylistId = curPlId;
                page.cloudPlaylistPage = 1;
                page.pendingRemoveScrollY = -1;
            }
            page.rebuildFilteredCloudTracks();
            if (page.pendingRemoveScrollY >= 0) {
                const restoreY = page.pendingRemoveScrollY;
                page.pendingRemoveScrollY = -1;
                Qt.callLater(function() {
                    const minY = cloudPlaylistView.originY;
                    const maxY = Math.max(minY, minY + cloudPlaylistView.contentHeight - cloudPlaylistView.height);
                    cloudPlaylistView.contentY = Math.max(minY, Math.min(restoreY, maxY));
                    cloudPlaylistScroller.snapToCurrent();
                });
            }
        }
        function onOnlineArtistChanged(): void {
            if (!PluginManager.onlineArtistOpen && page.artistSongSearchText !== "")
                page.artistSongSearchText = "";
        }
    }

    function filteredCloudPlaylists(): var {
        const all = PluginManager.accountPlaylists;
        if (page.cloudPlaylistPlatformFilter === "")
            return all;
        const out = [];
        for (let i = 0; i < all.length; ++i) {
            if (String(all[i].pluginId ?? "") === page.cloudPlaylistPlatformFilter)
                out.push(all[i]);
        }
        return out;
    }

    function openCloudCollectDialog(track) {
        if (!track)
            return;
        page.cloudCollectTrack = track;
        if (PluginManager.accountPlaylists.length === 0 && !PluginManager.accountPlaylistsLoading
            && PluginManager.hasAccountPlaylistPlugins) {
            page.cloudPlaylistsAutoTried = true;
            PluginManager.loadAccountPlaylists();
        }
    }

    ParallelAnimation {
        id: tabSwitchAnim
        NumberAnimation {
            target: page
            property: "tabOpacity"
            from: 0.0
            to: 1.0
            duration: 200
            easing.type: Easing.BezierSpline
            easing.bezierCurve: Motion.easeStandard
        }
        NumberAnimation {
            target: page
            property: "tabSlideY"
            from: 6.0
            to: 0.0
            duration: 220
            easing.type: Easing.BezierSpline
            easing.bezierCurve: Motion.easeStandard
        }
    }

    function ensureCloudPlaylistsLoaded() {
        if (page.activeTab === 3 && !page.cloudPlaylistsAutoTried
            && PluginManager.hasAccountPlaylistPlugins
            && PluginManager.accountPlaylists.length === 0
            && !PluginManager.accountPlaylistsLoading) {
            page.cloudPlaylistsAutoTried = true;
            PluginManager.loadAccountPlaylists();
        }
        if (page.activeTab === 3 && !page.hotKeywordsAutoTried
            && PluginManager.hasOnlineTrackPlugins
            && PluginManager.onlineHotKeywords.length === 0) {
            page.hotKeywordsAutoTried = true;
            PluginManager.loadOnlineHotKeywords(page.onlineSearchPlatformFilter);
        }
    }

    onActiveTabChanged: {
        if (page.visible && !Motion.reduceMotion)
            tabSwitchAnim.restart();
        page.ensureCloudPlaylistsLoaded();
    }

    Component.onCompleted: {
        page.ensureCloudPlaylistsLoaded();
        page.rebuildFilteredCloudTracks();
    }

    Connections {
        target: PluginManager
        function onPluginsChanged() {
            page.cloudPlaylistsAutoTried = false;
            page.ensureCloudPlaylistsLoaded();
        }
    }
    /// 0 = subsonic, 1 = jellyfin, 2 = webdav
    property int netKindIndex: 0
    readonly property string netKindCode: netKindIndex === 1 ? "jellyfin" : netKindIndex === 2 ? "webdav" : "subsonic"
    property string activeNetSourceId: ""

    function browseInputNetworkServer(queryText: string) {
        const url = netUrlInput.text.trim();
        if (url === "")
            return;
        NetworkLibraryClient.browseServer(
            netNameInput.text.trim(),
            page.netKindCode,
            url,
            netUserInput.text.trim(),
            netSecretInput.text,
            queryText,
            AppSettings.networkProxyUrl);
    }

    function saveInputNetworkServer() {
        const url = netUrlInput.text.trim();
        if (url === "")
            return;
        const id = UserLibrary.addNetworkSource(
            netNameInput.text.trim(),
            page.netKindCode,
            url,
            netUserInput.text.trim(),
            netSecretInput.text);
        if (id !== "") {
            page.activeNetSourceId = id;
        }
    }

    function openSavedNetworkServer(src: var) {
        page.activeNetSourceId = src.id;
        page.netKindIndex = src.kind === "jellyfin" ? 1 : src.kind === "webdav" ? 2 : 0;
        netNameInput.text = src.name || "";
        netUrlInput.text = src.url || "";
        netUserInput.text = src.username || "";
        netSecretInput.text = src.secret || "";
        netSearchInput.text = "";
        NetworkLibraryClient.browseServer(
            src.name, src.kind, src.url, src.username, src.secret, "", AppSettings.networkProxyUrl);
    }

    function formatNetDuration(sec: real): string {
        if (!sec || sec <= 0)
            return "";
        const s = Math.floor(sec);
        const m = Math.floor(s / 60);
        const r = s % 60;
        return m + ":" + (r < 10 ? "0" : "") + r;
    }

    function playInputStream() {
        const url = urlInput.text.trim();
        if (url === "")
            return;
        PlaybackController.playRadioStream(url, nameInput.text.trim(), genreInput.text.trim(), AppSettings.networkProxyUrl);
    }

    function saveInputStation() {
        const url = urlInput.text.trim();
        if (url === "")
            return;
        const id = UserLibrary.addRadioStation(nameInput.text.trim(), url, genreInput.text.trim());
        if (id !== "") {
            nameInput.text = "";
            urlInput.text = "";
            genreInput.text = "";
        }
    }

    function loadInputPodcastFeed() {
        const url = podcastUrlInput.text.trim();
        if (url === "")
            return;
        PodcastClient.fetchFeed(url, AppSettings.networkProxyUrl);
    }

    function subscribeCurrentPodcast() {
        const url = podcastUrlInput.text.trim() !== "" ? podcastUrlInput.text.trim() : PodcastClient.feedUrl;
        if (url === "")
            return;
        const title = PodcastClient.feedUrl === url && PodcastClient.feedTitle !== ""
            ? PodcastClient.feedTitle : podcastNameInput.text.trim();
        const author = PodcastClient.feedUrl === url ? PodcastClient.feedAuthor : "";
        const id = UserLibrary.addPodcastFeed(title, url, author);
        if (id !== "") {
            podcastNameInput.text = "";
        }
    }

    Flickable {
        id: flick
        anchors.fill: parent
        visible: !page.showingOpenOnlineAlbum && !page.showingOpenOnlineArtist && !page.showingOpenCloudPlaylist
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
            width: Math.min(flick.width - 2 * Theme.spacing.s32, 1040)
            spacing: Theme.spacing.s24

            // Header + Radio / Podcasts mode switch
            Column {
                width: parent.width
                spacing: Theme.spacing.s12

                Row {
                    width: parent.width
                    spacing: Theme.spacing.s16

                    Label {
                        anchors.verticalCenter: parent.verticalCenter
                        text: page.activeTab === 0 ? qsTr("Internet Radio")
                            : page.activeTab === 1 ? qsTr("Podcasts")
                            : page.activeTab === 2 ? qsTr("Network Libraries")
                            : qsTr("Online Music")
                        textStyle: Theme.typography.largeTitle
                    }

                    SegmentedControl {
                        anchors.verticalCenter: parent.verticalCenter
                        options: [qsTr("Radio"), qsTr("Podcasts"), qsTr("Network"), qsTr("Online")]
                        segmentWidth: 92
                        currentIndex: page.activeTab
                        onActivated: index => page.activeTab = index
                    }
                }

                Label {
                    width: parent.width
                    wrapMode: Text.WordWrap
                    elide: Text.ElideNone
                    text: page.activeTab === 0
                        ? qsTr("Stream HTTP/HTTPS audio stations (MP3, AAC, Ogg, Opus, FLAC) through Opus's 64-bit DSP pipeline with live ICY track titles.")
                        : page.activeTab === 1
                        ? qsTr("Subscribe to RSS 2.0 / iTunes podcast feeds and stream episodes through Opus's 64-bit DSP and variable speed engine. Zero background polling.")
                        : page.activeTab === 2
                        ? qsTr("Connect to Subsonic / Navidrome, Jellyfin / Emby, or WebDAV / AList servers on demand and stream lossless or lossy tracks through Opus's 64-bit DSP.")
                        : qsTr("Search and stream online tracks from user-installed searchTracks plugins directly through Opus's 64-bit Hi-Fi DSP, Beat Orb, and synced lyrics engine.")
                    textStyle: Theme.typography.callout
                    color: Theme.color.labelSecondary
                }
            }

            // ===================== TAB 0: INTERNET RADIO =====================
            Column {
                visible: page.activeTab === 0
                width: parent.width
                spacing: Theme.spacing.s24
                opacity: page.tabOpacity
                transform: Translate { y: page.tabSlideY }

                // Tune in / Add station card
                Rectangle {
                    width: parent.width
                    height: addCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: addCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.rightMargin: Theme.spacing.s16
                        spacing: Theme.spacing.s12

                        Label {
                            text: qsTr("Tune In or Add Station")
                            textStyle: Theme.typography.headline
                        }

                        Row {
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Rectangle {
                                width: Math.round((parent.width - Theme.spacing.s8) * 0.62)
                                height: 36
                                radius: Theme.radius.r8
                                color: Theme.color.surfaceRaised
                                border.width: 1
                                border.color: nameInput.activeFocus ? Theme.color.accent : Theme.color.separator

                                TextInput {
                                    id: nameInput
                                    anchors.fill: parent
                                    anchors.leftMargin: Theme.spacing.s12
                                    anchors.rightMargin: Theme.spacing.s12
                                    verticalAlignment: TextInput.AlignVCenter
                                    color: Theme.color.labelPrimary
                                    selectionColor: Theme.color.fillSelected
                                    selectedTextColor: Theme.color.labelPrimary
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.typography.callout.size
                                    clip: true

                                    Label {
                                        anchors.fill: parent
                                        verticalAlignment: Text.AlignVCenter
                                        visible: nameInput.text.length === 0
                                        text: qsTr("Station name (e.g. Lo-Fi Beats)")
                                        textStyle: Theme.typography.callout
                                        color: Theme.color.labelTertiary
                                    }
                                }
                            }

                            Rectangle {
                                width: parent.width - Math.round((parent.width - Theme.spacing.s8) * 0.62) - Theme.spacing.s8
                                height: 36
                                radius: Theme.radius.r8
                                color: Theme.color.surfaceRaised
                                border.width: 1
                                border.color: genreInput.activeFocus ? Theme.color.accent : Theme.color.separator

                                TextInput {
                                    id: genreInput
                                    anchors.fill: parent
                                    anchors.leftMargin: Theme.spacing.s12
                                    anchors.rightMargin: Theme.spacing.s12
                                    verticalAlignment: TextInput.AlignVCenter
                                    color: Theme.color.labelPrimary
                                    selectionColor: Theme.color.fillSelected
                                    selectedTextColor: Theme.color.labelPrimary
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.typography.callout.size
                                    clip: true

                                    Label {
                                        anchors.fill: parent
                                        verticalAlignment: Text.AlignVCenter
                                        visible: genreInput.text.length === 0
                                        text: qsTr("Genre (optional)")
                                        textStyle: Theme.typography.callout
                                        color: Theme.color.labelTertiary
                                    }
                                }
                            }
                        }

                        Rectangle {
                            width: parent.width
                            height: 36
                            radius: Theme.radius.r8
                            color: Theme.color.surfaceRaised
                            border.width: 1
                            border.color: urlInput.activeFocus ? Theme.color.accent : Theme.color.separator

                            TextInput {
                                id: urlInput
                                anchors.fill: parent
                                anchors.leftMargin: Theme.spacing.s12
                                anchors.rightMargin: Theme.spacing.s12
                                verticalAlignment: TextInput.AlignVCenter
                                color: Theme.color.labelPrimary
                                selectionColor: Theme.color.fillSelected
                                selectedTextColor: Theme.color.labelPrimary
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.typography.callout.size
                                clip: true
                                onAccepted: page.playInputStream()

                                Label {
                                    anchors.fill: parent
                                    verticalAlignment: Text.AlignVCenter
                                    visible: urlInput.text.length === 0
                                    text: qsTr("Stream URL (https://example.com/live.mp3)")
                                    textStyle: Theme.typography.callout
                                    color: Theme.color.labelTertiary
                                }
                            }
                        }

                        Row {
                            spacing: Theme.spacing.s8

                            Button {
                                variant: "primary"
                                iconName: "play"
                                enabled: urlInput.text.trim().length > 7
                                text: qsTr("Play Stream")
                                onClicked: page.playInputStream()
                            }

                            Button {
                                variant: "secondary"
                                iconName: "plus"
                                enabled: urlInput.text.trim().length > 7
                                text: qsTr("Save Station")
                                onClicked: page.saveInputStation()
                            }
                        }
                    }
                }

                // Saved stations list
                Column {
                    width: parent.width
                    spacing: Theme.spacing.s12

                    Label {
                        text: qsTr("Saved Stations")
                        textStyle: Theme.typography.headline
                    }

                    Rectangle {
                        visible: UserLibrary.radioStations.length === 0
                        width: parent.width
                        height: emptyCol.implicitHeight + 2 * Theme.spacing.s24
                        radius: Theme.radius.r12
                        color: Theme.color.surfaceSunken

                        Column {
                            id: emptyCol
                            anchors.centerIn: parent
                            width: parent.width - 2 * Theme.spacing.s24
                            spacing: Theme.spacing.s8

                            Icon {
                                anchors.horizontalCenter: parent.horizontalCenter
                                name: "globe"
                                size: 28
                                color: Theme.color.labelTertiary
                            }
                            Label {
                                width: parent.width
                                horizontalAlignment: Text.AlignHCenter
                                text: qsTr("No saved radio stations yet.")
                                textStyle: Theme.typography.body
                                color: Theme.color.labelSecondary
                            }
                            Label {
                                width: parent.width
                                horizontalAlignment: Text.AlignHCenter
                                wrapMode: Text.WordWrap
                                elide: Text.ElideNone
                                text: qsTr("Paste any direct HTTP or HTTPS Icecast/Shoutcast stream URL above to listen or save it here.")
                                textStyle: Theme.typography.callout
                                color: Theme.color.labelTertiary
                            }
                        }
                    }

                    Repeater {
                        model: UserLibrary.radioStations

                        delegate: Rectangle {
                            id: stationCard
                            required property var modelData
                            readonly property bool active: PlaybackController.currentPath === modelData.url

                            width: parent.width
                            height: 68
                            radius: Theme.radius.r12
                            color: active ? Theme.color.fillSelected : Theme.color.surfaceSunken

                            Row {
                                anchors.left: parent.left
                                anchors.leftMargin: Theme.spacing.s16
                                anchors.right: stationActions.left
                                anchors.rightMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s12

                                Rectangle {
                                    width: 38
                                    height: 38
                                    radius: Theme.radius.r8
                                    anchors.verticalCenter: parent.verticalCenter
                                    color: stationCard.active ? Theme.color.accent : Theme.color.surfaceRaised

                                    Icon {
                                        anchors.centerIn: parent
                                        name: stationCard.active ? "signal" : "globe"
                                        size: 18
                                        color: stationCard.active ? "#ffffff" : Theme.color.accent
                                    }
                                }

                                Column {
                                    width: parent.width - 50
                                    anchors.verticalCenter: parent.verticalCenter
                                    spacing: Theme.spacing.s2

                                    Label {
                                        width: parent.width
                                        text: stationCard.modelData.name
                                        textStyle: Theme.typography.body
                                        color: stationCard.active ? Theme.color.accent : Theme.color.labelPrimary
                                        elide: Text.ElideRight
                                    }
                                    Label {
                                        width: parent.width
                                        text: (stationCard.modelData.genre ? (stationCard.modelData.genre + " · ") : "")
                                            + stationCard.modelData.url
                                        textStyle: Theme.typography.caption
                                        color: Theme.color.labelSecondary
                                        elide: Text.ElideRight
                                    }
                                }
                            }

                            Row {
                                id: stationActions
                                anchors.right: parent.right
                                anchors.rightMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s8

                                Button {
                                    anchors.verticalCenter: parent.verticalCenter
                                    variant: stationCard.active ? "primary" : "secondary"
                                    iconName: "play"
                                    text: stationCard.active ? qsTr("Playing") : qsTr("Play")
                                    onClicked: PlaybackController.playRadioStream(
                                        stationCard.modelData.url,
                                        stationCard.modelData.name,
                                        stationCard.modelData.genre,
                                        AppSettings.networkProxyUrl)
                                }

                                IconButton {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 32
                                    height: 32
                                    iconSize: 14
                                    iconName: "close"
                                    iconColor: Theme.color.labelSecondary
                                    accessibleName: qsTr("Remove station")
                                    onClicked: UserLibrary.removeRadioStation(stationCard.modelData.id)
                                }
                            }
                        }
                    }
                }
            }

            // ===================== TAB 1: PODCASTS (RSS) =====================
            Column {
                visible: page.activeTab === 1
                width: parent.width
                spacing: Theme.spacing.s24
                opacity: page.tabOpacity
                transform: Translate { y: page.tabSlideY }

                // Load / Subscribe podcast RSS card
                Rectangle {
                    width: parent.width
                    height: podAddCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: podAddCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.rightMargin: Theme.spacing.s16
                        spacing: Theme.spacing.s12

                        Label {
                            text: qsTr("Open or Subscribe Podcast RSS Feed")
                            textStyle: Theme.typography.headline
                        }

                        Rectangle {
                            width: parent.width
                            height: 36
                            radius: Theme.radius.r8
                            color: Theme.color.surfaceRaised
                            border.width: 1
                            border.color: podcastNameInput.activeFocus ? Theme.color.accent : Theme.color.separator

                            TextInput {
                                id: podcastNameInput
                                anchors.fill: parent
                                anchors.leftMargin: Theme.spacing.s12
                                anchors.rightMargin: Theme.spacing.s12
                                verticalAlignment: TextInput.AlignVCenter
                                color: Theme.color.labelPrimary
                                selectionColor: Theme.color.fillSelected
                                selectedTextColor: Theme.color.labelPrimary
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.typography.callout.size
                                clip: true

                                Label {
                                    anchors.fill: parent
                                    verticalAlignment: Text.AlignVCenter
                                    visible: podcastNameInput.text.length === 0
                                    text: qsTr("Podcast title (optional — auto-filled from RSS)")
                                    textStyle: Theme.typography.callout
                                    color: Theme.color.labelTertiary
                                }
                            }
                        }

                        Rectangle {
                            width: parent.width
                            height: 36
                            radius: Theme.radius.r8
                            color: Theme.color.surfaceRaised
                            border.width: 1
                            border.color: podcastUrlInput.activeFocus ? Theme.color.accent : Theme.color.separator

                            TextInput {
                                id: podcastUrlInput
                                anchors.fill: parent
                                anchors.leftMargin: Theme.spacing.s12
                                anchors.rightMargin: Theme.spacing.s12
                                verticalAlignment: TextInput.AlignVCenter
                                color: Theme.color.labelPrimary
                                selectionColor: Theme.color.fillSelected
                                selectedTextColor: Theme.color.labelPrimary
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.typography.callout.size
                                clip: true
                                onAccepted: page.loadInputPodcastFeed()

                                Label {
                                    anchors.fill: parent
                                    verticalAlignment: Text.AlignVCenter
                                    visible: podcastUrlInput.text.length === 0
                                    text: qsTr("RSS feed URL (https://example.com/podcast.xml)")
                                    textStyle: Theme.typography.callout
                                    color: Theme.color.labelTertiary
                                }
                            }
                        }

                        Row {
                            spacing: Theme.spacing.s8

                            Button {
                                variant: "primary"
                                iconName: "globe"
                                enabled: podcastUrlInput.text.trim().length > 7 && !PodcastClient.loading
                                text: PodcastClient.loading ? qsTr("Loading…") : qsTr("Load Episodes")
                                onClicked: page.loadInputPodcastFeed()
                            }

                            Button {
                                variant: "secondary"
                                iconName: "plus"
                                enabled: podcastUrlInput.text.trim().length > 7 || PodcastClient.feedUrl !== ""
                                text: qsTr("Subscribe")
                                onClicked: page.subscribeCurrentPodcast()
                            }
                        }

                        Label {
                            visible: PodcastClient.error !== ""
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: PodcastClient.error
                            textStyle: Theme.typography.caption
                            color: Theme.color.accent
                        }
                    }
                }

                // Subscribed feeds list
                Column {
                    width: parent.width
                    spacing: Theme.spacing.s12

                    Label {
                        text: qsTr("Subscribed Podcasts")
                        textStyle: Theme.typography.headline
                    }

                    Rectangle {
                        visible: UserLibrary.podcastFeeds.length === 0
                        width: parent.width
                        height: emptyPodCol.implicitHeight + 2 * Theme.spacing.s24
                        radius: Theme.radius.r12
                        color: Theme.color.surfaceSunken

                        Column {
                            id: emptyPodCol
                            anchors.centerIn: parent
                            width: parent.width - 2 * Theme.spacing.s24
                            spacing: Theme.spacing.s8

                            Icon {
                                anchors.horizontalCenter: parent.horizontalCenter
                                name: "globe"
                                size: 28
                                color: Theme.color.labelTertiary
                            }
                            Label {
                                width: parent.width
                                horizontalAlignment: Text.AlignHCenter
                                text: qsTr("No subscribed podcasts yet.")
                                textStyle: Theme.typography.body
                                color: Theme.color.labelSecondary
                            }
                            Label {
                                width: parent.width
                                horizontalAlignment: Text.AlignHCenter
                                wrapMode: Text.WordWrap
                                elide: Text.ElideNone
                                text: qsTr("Paste any RSS 2.0 or iTunes podcast feed URL above to browse and stream episodes.")
                                textStyle: Theme.typography.callout
                                color: Theme.color.labelTertiary
                            }
                        }
                    }

                    Repeater {
                        model: UserLibrary.podcastFeeds

                        delegate: Rectangle {
                            id: feedCard
                            required property var modelData
                            readonly property bool selected: PodcastClient.feedUrl === modelData.url

                            width: parent.width
                            height: 68
                            radius: Theme.radius.r12
                            color: selected ? Theme.color.fillSelected : Theme.color.surfaceSunken

                            Row {
                                anchors.left: parent.left
                                anchors.leftMargin: Theme.spacing.s16
                                anchors.right: feedActions.left
                                anchors.rightMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s12

                                Rectangle {
                                    width: 38
                                    height: 38
                                    radius: Theme.radius.r8
                                    anchors.verticalCenter: parent.verticalCenter
                                    color: feedCard.selected ? Theme.color.accent : Theme.color.surfaceRaised

                                    Icon {
                                        anchors.centerIn: parent
                                        name: "signal"
                                        size: 18
                                        color: feedCard.selected ? "#ffffff" : Theme.color.accent
                                    }
                                }

                                Column {
                                    width: parent.width - 50
                                    anchors.verticalCenter: parent.verticalCenter
                                    spacing: Theme.spacing.s2

                                    Label {
                                        width: parent.width
                                        text: feedCard.modelData.title
                                        textStyle: Theme.typography.body
                                        color: feedCard.selected ? Theme.color.accent : Theme.color.labelPrimary
                                        elide: Text.ElideRight
                                    }
                                    Label {
                                        width: parent.width
                                        text: (feedCard.modelData.author ? (feedCard.modelData.author + " · ") : "")
                                            + feedCard.modelData.url
                                        textStyle: Theme.typography.caption
                                        color: Theme.color.labelSecondary
                                        elide: Text.ElideRight
                                    }
                                }
                            }

                            Row {
                                id: feedActions
                                anchors.right: parent.right
                                anchors.rightMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s8

                                Button {
                                    anchors.verticalCenter: parent.verticalCenter
                                    variant: feedCard.selected ? "primary" : "secondary"
                                    text: qsTr("Episodes")
                                    enabled: !PodcastClient.loading
                                    onClicked: {
                                        podcastUrlInput.text = feedCard.modelData.url;
                                        PodcastClient.fetchFeed(feedCard.modelData.url, AppSettings.networkProxyUrl);
                                    }
                                }

                                IconButton {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 32
                                    height: 32
                                    iconSize: 14
                                    iconName: "close"
                                    iconColor: Theme.color.labelSecondary
                                    accessibleName: qsTr("Unsubscribe podcast")
                                    onClicked: UserLibrary.removePodcastFeed(feedCard.modelData.id)
                                }
                            }
                        }
                    }
                }

                // Loaded episodes list
                Column {
                    visible: PodcastClient.episodes.length > 0
                    width: parent.width
                    spacing: Theme.spacing.s12

                    Row {
                        width: parent.width
                        spacing: Theme.spacing.s8

                        Column {
                            width: parent.width - clearBtn.implicitWidth - Theme.spacing.s8
                            spacing: Theme.spacing.s2

                            Label {
                                width: parent.width
                                text: PodcastClient.feedTitle !== "" ? PodcastClient.feedTitle : qsTr("Episodes")
                                textStyle: Theme.typography.headline
                                elide: Text.ElideRight
                            }
                            Label {
                                visible: PodcastClient.feedAuthor !== ""
                                width: parent.width
                                text: PodcastClient.feedAuthor
                                textStyle: Theme.typography.caption
                                color: Theme.color.labelSecondary
                                elide: Text.ElideRight
                            }
                        }

                        Button {
                            id: clearBtn
                            anchors.verticalCenter: parent.verticalCenter
                            variant: "secondary"
                            text: qsTr("Clear")
                            onClicked: PodcastClient.clear()
                        }
                    }

                    Repeater {
                        model: PodcastClient.episodes

                        delegate: Rectangle {
                            id: epCard
                            required property var modelData
                            readonly property bool active: PlaybackController.currentPath === modelData.audioUrl

                            width: parent.width
                            height: epCol.implicitHeight + 2 * Theme.spacing.s12
                            radius: Theme.radius.r12
                            color: active ? Theme.color.fillSelected : Theme.color.surfaceSunken

                            Column {
                                id: epCol
                                anchors.left: parent.left
                                anchors.leftMargin: Theme.spacing.s16
                                anchors.right: epPlayBtn.left
                                anchors.rightMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s2

                                Label {
                                    width: parent.width
                                    text: epCard.modelData.title
                                    textStyle: Theme.typography.body
                                    color: epCard.active ? Theme.color.accent : Theme.color.labelPrimary
                                    elide: Text.ElideRight
                                }
                                Label {
                                    visible: (epCard.modelData.pubDate || "") !== "" || (epCard.modelData.durationText || "") !== ""
                                    width: parent.width
                                    text: {
                                        const parts = [];
                                        if (epCard.modelData.pubDate)
                                            parts.push(epCard.modelData.pubDate);
                                        if (epCard.modelData.durationText)
                                            parts.push(epCard.modelData.durationText);
                                        return parts.join(" · ");
                                    }
                                    textStyle: Theme.typography.caption
                                    color: Theme.color.labelSecondary
                                    elide: Text.ElideRight
                                }
                                Label {
                                    visible: (epCard.modelData.summary || "") !== ""
                                    width: parent.width
                                    text: epCard.modelData.summary
                                    textStyle: Theme.typography.caption
                                    color: Theme.color.labelTertiary
                                    elide: Text.ElideRight
                                }
                            }

                            Button {
                                id: epPlayBtn
                                anchors.right: parent.right
                                anchors.rightMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                variant: epCard.active ? "primary" : "secondary"
                                iconName: "play"
                                text: epCard.active ? qsTr("Playing") : qsTr("Play")
                                onClicked: PlaybackController.playRadioStream(
                                    epCard.modelData.audioUrl,
                                    epCard.modelData.title,
                                    PodcastClient.feedTitle,
                                    AppSettings.networkProxyUrl)
                            }
                        }
                    }
                }
            }

            // ===================== TAB 2: NETWORK LIBRARIES =====================
            Column {
                visible: page.activeTab === 2
                width: parent.width
                spacing: Theme.spacing.s24
                opacity: page.tabOpacity
                transform: Translate { y: page.tabSlideY }

                // Connect / Save server card
                Rectangle {
                    width: parent.width
                    height: netAddCol.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: netAddCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: Theme.spacing.s16
                        spacing: Theme.spacing.s12

                        Label {
                            text: qsTr("Connect to a remote music server")
                            textStyle: Theme.typography.headline
                        }

                        SegmentedControl {
                            options: [qsTr("Subsonic / Navidrome"), qsTr("Jellyfin / Emby"), qsTr("WebDAV / AList")]
                            segmentWidth: 168
                            currentIndex: page.netKindIndex
                            onActivated: index => page.netKindIndex = index
                        }

                        Row {
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Rectangle {
                                width: Math.floor((parent.width - Theme.spacing.s8) * 0.35)
                                height: 34
                                radius: Theme.radius.r8
                                color: Theme.color.surfaceContent
                                border.width: 1
                                border.color: netNameInput.activeFocus ? Theme.color.accent : Theme.color.separator

                                TextInput {
                                    id: netNameInput
                                    anchors.fill: parent
                                    anchors.leftMargin: Theme.spacing.s12
                                    anchors.rightMargin: Theme.spacing.s12
                                    verticalAlignment: TextInput.AlignVCenter
                                    color: Theme.color.labelPrimary
                                    selectionColor: Theme.color.fillSelected
                                    selectedTextColor: Theme.color.labelPrimary
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.typography.callout.size
                                    clip: true

                                    Label {
                                        anchors.fill: parent
                                        verticalAlignment: Text.AlignVCenter
                                        visible: netNameInput.text === ""
                                        text: qsTr("Server name (optional)")
                                        textStyle: Theme.typography.callout
                                        color: Theme.color.labelTertiary
                                    }
                                }
                            }

                            Rectangle {
                                width: parent.width - Math.floor((parent.width - Theme.spacing.s8) * 0.35) - Theme.spacing.s8
                                height: 34
                                radius: Theme.radius.r8
                                color: Theme.color.surfaceContent
                                border.width: 1
                                border.color: netUrlInput.activeFocus ? Theme.color.accent : Theme.color.separator

                                TextInput {
                                    id: netUrlInput
                                    anchors.fill: parent
                                    anchors.leftMargin: Theme.spacing.s12
                                    anchors.rightMargin: Theme.spacing.s12
                                    verticalAlignment: TextInput.AlignVCenter
                                    color: Theme.color.labelPrimary
                                    selectionColor: Theme.color.fillSelected
                                    selectedTextColor: Theme.color.labelPrimary
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.typography.callout.size
                                    clip: true
                                    onAccepted: page.browseInputNetworkServer("")

                                    Label {
                                        anchors.fill: parent
                                        verticalAlignment: Text.AlignVCenter
                                        visible: netUrlInput.text === ""
                                        text: page.netKindIndex === 0 ? "https://navidrome.example.com"
                                            : page.netKindIndex === 1 ? "http://192.168.1.10:8096"
                                            : "http://192.168.1.10:5244/dav/Music"
                                        textStyle: Theme.typography.callout
                                        color: Theme.color.labelTertiary
                                    }
                                }
                            }
                        }

                        Row {
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Rectangle {
                                visible: page.netKindIndex !== 1
                                width: Math.floor((parent.width - Theme.spacing.s8) * 0.45)
                                height: 34
                                radius: Theme.radius.r8
                                color: Theme.color.surfaceContent
                                border.width: 1
                                border.color: netUserInput.activeFocus ? Theme.color.accent : Theme.color.separator

                                TextInput {
                                    id: netUserInput
                                    anchors.fill: parent
                                    anchors.leftMargin: Theme.spacing.s12
                                    anchors.rightMargin: Theme.spacing.s12
                                    verticalAlignment: TextInput.AlignVCenter
                                    color: Theme.color.labelPrimary
                                    selectionColor: Theme.color.fillSelected
                                    selectedTextColor: Theme.color.labelPrimary
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.typography.callout.size
                                    clip: true

                                    Label {
                                        anchors.fill: parent
                                        verticalAlignment: Text.AlignVCenter
                                        visible: netUserInput.text === ""
                                        text: qsTr("Username")
                                        textStyle: Theme.typography.callout
                                        color: Theme.color.labelTertiary
                                    }
                                }
                            }

                            Rectangle {
                                width: page.netKindIndex === 1
                                    ? parent.width
                                    : parent.width - Math.floor((parent.width - Theme.spacing.s8) * 0.45) - Theme.spacing.s8
                                height: 34
                                radius: Theme.radius.r8
                                color: Theme.color.surfaceContent
                                border.width: 1
                                border.color: netSecretInput.activeFocus ? Theme.color.accent : Theme.color.separator

                                TextInput {
                                    id: netSecretInput
                                    anchors.fill: parent
                                    anchors.leftMargin: Theme.spacing.s12
                                    anchors.rightMargin: Theme.spacing.s12
                                    verticalAlignment: TextInput.AlignVCenter
                                    echoMode: TextInput.Password
                                    color: Theme.color.labelPrimary
                                    selectionColor: Theme.color.fillSelected
                                    selectedTextColor: Theme.color.labelPrimary
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.typography.callout.size
                                    clip: true
                                    onAccepted: page.browseInputNetworkServer("")

                                    Label {
                                        anchors.fill: parent
                                        verticalAlignment: Text.AlignVCenter
                                        visible: netSecretInput.text === ""
                                        text: page.netKindIndex === 1 ? qsTr("API Key / Access Token") : qsTr("Password (optional)")
                                        textStyle: Theme.typography.callout
                                        color: Theme.color.labelTertiary
                                    }
                                }
                            }
                        }

                        Row {
                            spacing: Theme.spacing.s8

                            Button {
                                variant: "primary"
                                text: NetworkLibraryClient.busy ? qsTr("Connecting…") : qsTr("Browse")
                                enabled: !NetworkLibraryClient.busy && netUrlInput.text.trim() !== ""
                                onClicked: page.browseInputNetworkServer("")
                            }
                            Button {
                                variant: "secondary"
                                text: qsTr("Save Server")
                                enabled: netUrlInput.text.trim() !== ""
                                onClicked: page.saveInputNetworkServer()
                            }
                        }

                        Label {
                            visible: NetworkLibraryClient.error !== ""
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: NetworkLibraryClient.error
                            textStyle: Theme.typography.caption
                            color: Theme.color.danger
                        }
                    }
                }

                // Saved servers list
                Column {
                    visible: UserLibrary.networkSources.length > 0
                    width: parent.width
                    spacing: Theme.spacing.s8

                    Label {
                        text: qsTr("Saved servers")
                        textStyle: Theme.typography.title2
                    }

                    Repeater {
                        model: UserLibrary.networkSources

                        delegate: Rectangle {
                            id: netCard
                            required property var modelData
                            readonly property bool selected: page.activeNetSourceId === netCard.modelData.id

                            width: parent.width
                            height: 58
                            radius: Theme.radius.r12
                            color: netCard.selected ? Theme.color.fillSelected : Theme.color.surfaceSunken

                            Column {
                                anchors.left: parent.left
                                anchors.leftMargin: Theme.spacing.s16
                                anchors.right: netCardActions.left
                                anchors.rightMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s2

                                Label {
                                    width: parent.width
                                    text: netCard.modelData.name
                                    textStyle: Theme.typography.body
                                    color: netCard.selected ? Theme.color.accent : Theme.color.labelPrimary
                                    elide: Text.ElideRight
                                }
                                Label {
                                    width: parent.width
                                    text: String(netCard.modelData.kind || "subsonic").toUpperCase() + " · " + netCard.modelData.url
                                    textStyle: Theme.typography.caption
                                    color: Theme.color.labelSecondary
                                    elide: Text.ElideRight
                                }
                            }

                            Row {
                                id: netCardActions
                                anchors.right: parent.right
                                anchors.rightMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s8

                                Button {
                                    variant: "secondary"
                                    text: qsTr("Open")
                                    onClicked: page.openSavedNetworkServer(netCard.modelData)
                                }
                                IconButton {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 32
                                    height: 32
                                    iconSize: 14
                                    iconName: "close"
                                    iconColor: Theme.color.labelSecondary
                                    accessibleName: qsTr("Remove server")
                                    onClicked: UserLibrary.removeNetworkSource(netCard.modelData.id)
                                }
                            }
                        }
                    }
                }

                // Remote browser results
                Column {
                    visible: NetworkLibraryClient.activeServerName !== ""
                    width: parent.width
                    spacing: Theme.spacing.s12

                    Row {
                        width: parent.width
                        spacing: Theme.spacing.s12

                        Button {
                            visible: NetworkLibraryClient.canGoUp
                            anchors.verticalCenter: parent.verticalCenter
                            variant: "secondary"
                            iconName: "chevronLeft"
                            text: qsTr("Up")
                            onClicked: NetworkLibraryClient.goUp(AppSettings.networkProxyUrl)
                        }

                        Label {
                            anchors.verticalCenter: parent.verticalCenter
                            text: NetworkLibraryClient.activeServerName
                            textStyle: Theme.typography.title2
                        }

                        Label {
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("%1 items").arg(NetworkLibraryClient.items.length)
                            textStyle: Theme.typography.callout
                            color: Theme.color.labelSecondary
                        }
                    }

                    // Search box for Subsonic / Jellyfin servers
                    Row {
                        visible: NetworkLibraryClient.activeKind !== "webdav"
                        width: parent.width
                        spacing: Theme.spacing.s8

                        Rectangle {
                            width: parent.width - netSearchBtn.implicitWidth - Theme.spacing.s8
                            height: 34
                            radius: Theme.radius.r8
                            color: Theme.color.surfaceSunken
                            border.width: 1
                            border.color: netSearchInput.activeFocus ? Theme.color.accent : Theme.color.separator

                            TextInput {
                                id: netSearchInput
                                anchors.fill: parent
                                anchors.leftMargin: Theme.spacing.s12
                                anchors.rightMargin: Theme.spacing.s12
                                verticalAlignment: TextInput.AlignVCenter
                                color: Theme.color.labelPrimary
                                selectionColor: Theme.color.fillSelected
                                selectedTextColor: Theme.color.labelPrimary
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.typography.callout.size
                                clip: true
                                onAccepted: page.browseInputNetworkServer(netSearchInput.text.trim())

                                Label {
                                    anchors.fill: parent
                                    verticalAlignment: Text.AlignVCenter
                                    visible: netSearchInput.text === ""
                                    text: qsTr("Search remote songs on this server…")
                                    textStyle: Theme.typography.callout
                                    color: Theme.color.labelTertiary
                                }
                            }
                        }

                        Button {
                            id: netSearchBtn
                            variant: "secondary"
                            text: qsTr("Search")
                            enabled: !NetworkLibraryClient.busy
                            onClicked: page.browseInputNetworkServer(netSearchInput.text.trim())
                        }
                    }

                    Repeater {
                        model: NetworkLibraryClient.items

                        delegate: Rectangle {
                            id: netItem
                            required property var modelData
                            readonly property bool playing: !netItem.modelData.isDir
                                && PlaybackController.currentPath === netItem.modelData.streamUrl

                            width: parent.width
                            height: 54
                            radius: Theme.radius.r12
                            color: netItem.playing ? Theme.color.fillSelected : Theme.color.surfaceSunken

                            Icon {
                                id: netItemIcon
                                anchors.left: parent.left
                                anchors.leftMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                name: netItem.modelData.isDir ? "folder" : "songs"
                                size: 18
                                color: netItem.playing ? Theme.color.accent : Theme.color.labelSecondary
                            }

                            Column {
                                anchors.left: netItemIcon.right
                                anchors.leftMargin: Theme.spacing.s12
                                anchors.right: netItemBtn.left
                                anchors.rightMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s2

                                Label {
                                    width: parent.width
                                    text: netItem.modelData.title
                                    textStyle: Theme.typography.body
                                    color: netItem.playing ? Theme.color.accent : Theme.color.labelPrimary
                                    elide: Text.ElideRight
                                }
                                Label {
                                    visible: !netItem.modelData.isDir && ((netItem.modelData.artist || "") !== "" || (netItem.modelData.album || "") !== "" || (netItem.modelData.duration || 0) > 0)
                                    width: parent.width
                                    text: {
                                        const parts = [];
                                        if (netItem.modelData.artist)
                                            parts.push(netItem.modelData.artist);
                                        if (netItem.modelData.album)
                                            parts.push(netItem.modelData.album);
                                        const dur = page.formatNetDuration(netItem.modelData.duration || 0);
                                        if (dur !== "")
                                            parts.push(dur);
                                        return parts.join(" · ");
                                    }
                                    textStyle: Theme.typography.caption
                                    color: Theme.color.labelSecondary
                                    elide: Text.ElideRight
                                }
                            }

                            Button {
                                id: netItemBtn
                                anchors.right: parent.right
                                anchors.rightMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                variant: netItem.playing ? "primary" : "secondary"
                                iconName: netItem.modelData.isDir ? "chevronRight" : "play"
                                text: netItem.modelData.isDir ? qsTr("Open")
                                    : netItem.playing ? qsTr("Playing") : qsTr("Play")
                                onClicked: {
                                    if (netItem.modelData.isDir) {
                                        NetworkLibraryClient.openWebDavFolder(netItem.modelData.path, AppSettings.networkProxyUrl);
                                    } else {
                                        PlaybackController.playRadioStream(
                                            netItem.modelData.streamUrl,
                                            netItem.modelData.title,
                                            netItem.modelData.artist || NetworkLibraryClient.activeServerName,
                                            AppSettings.networkProxyUrl);
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // ===================== TAB 3: ONLINE MUSIC SEARCH (PLUGINS) =====================
            Column {
                visible: page.activeTab === 3
                width: parent.width
                spacing: Theme.spacing.s16
                opacity: page.tabOpacity
                transform: Translate { y: page.tabSlideY }

                Rectangle {
                    width: parent.width
                    height: onlineSearchCard.implicitHeight + 2 * Theme.spacing.s16
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: onlineSearchCard
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.rightMargin: Theme.spacing.s16
                        spacing: Theme.spacing.s12

                        Row {
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Rectangle {
                                width: parent.width - onlineSearchBtn.width - Theme.spacing.s8
                                height: 36
                                radius: Theme.radius.r8
                                color: Theme.color.surfaceRaised
                                border.width: 1
                                border.color: onlineTrackInput.activeFocus ? Theme.color.accent : Theme.color.separator

                                TextInput {
                                    id: onlineTrackInput
                                    anchors.fill: parent
                                    anchors.leftMargin: Theme.spacing.s12
                                    anchors.rightMargin: 32
                                    verticalAlignment: TextInput.AlignVCenter
                                    color: Theme.color.labelPrimary
                                    selectionColor: Theme.color.fillSelected
                                    selectedTextColor: Theme.color.labelPrimary
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.typography.callout.size
                                    selectByMouse: true
                                    clip: true
                                    onAccepted: page.runOnlineSearch(onlineTrackInput.text, page.onlineSearchType, false)
                                    onTextEdited: {
                                        if (onlineTrackInput.text.trim().length > 0) {
                                            page.onlineSuggestionsOpen = true;
                                            suggestDebounce.restart();
                                        } else {
                                            page.onlineSuggestionsOpen = false;
                                            suggestDebounce.stop();
                                            PluginManager.clearOnlineSearchSuggestions();
                                        }
                                    }
                                    onActiveFocusChanged: {
                                        if (!activeFocus)
                                            suggestCloseDelay.restart();
                                    }

                                    Label {
                                        anchors.fill: parent
                                        verticalAlignment: Text.AlignVCenter
                                        visible: onlineTrackInput.text.length === 0
                                        text: qsTr("Search songs, artists, albums, or playlists online…")
                                        textStyle: Theme.typography.callout
                                        color: Theme.color.labelTertiary
                                    }
                                }

                                IconButton {
                                    visible: onlineTrackInput.text.length > 0
                                    anchors.right: parent.right
                                    anchors.rightMargin: Theme.spacing.s4
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 24
                                    height: 24
                                    iconSize: 13
                                    iconName: "close"
                                    iconColor: Theme.color.labelSecondary
                                    accessibleName: qsTr("Clear search")
                                    onClicked: {
                                        onlineTrackInput.text = "";
                                        page.onlineSuggestionsOpen = false;
                                        PluginManager.clearOnlineSearchSuggestions();
                                        PluginManager.clearOnlineTracks();
                                    }
                                }

                                Timer {
                                    id: suggestCloseDelay
                                    interval: 160
                                    repeat: false
                                    onTriggered: page.onlineSuggestionsOpen = false
                                }
                            }

                            Button {
                                id: onlineSearchBtn
                                width: 92
                                height: 36
                                variant: "primary"
                                enabled: onlineTrackInput.text.trim() !== ""
                                text: PluginManager.onlineTracksSearching ? qsTr("Searching…") : qsTr("Search")
                                onClicked: page.runOnlineSearch(onlineTrackInput.text, page.onlineSearchType, false)
                            }
                        }

                        // Live autocomplete suggestions panel (Songs / Artists / Albums)
                        Rectangle {
                            visible: page.onlineSuggestionsOpen && PluginManager.onlineSearchSuggestions.length > 0
                            width: parent.width
                            height: suggestCol.implicitHeight + Theme.spacing.s8
                            radius: Theme.radius.r8
                            color: Theme.color.surfaceRaised
                            border.width: 1
                            border.color: Theme.color.separator

                            Column {
                                id: suggestCol
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                anchors.margins: Theme.spacing.s4
                                spacing: Theme.spacing.s2

                                Repeater {
                                    model: PluginManager.onlineSearchSuggestions
                                    delegate: Rectangle {
                                        id: sugRow
                                        required property var modelData
                                        readonly property string sugType: String(sugRow.modelData.type ?? "track")
                                        readonly property string sugText: String(sugRow.modelData.text ?? "")
                                        width: parent.width
                                        height: 32
                                        radius: Theme.radius.r8
                                        color: sugArea.containsMouse ? Theme.color.fillHover : "transparent"

                                        Row {
                                            anchors.left: parent.left
                                            anchors.leftMargin: Theme.spacing.s8
                                            anchors.right: parent.right
                                            anchors.rightMargin: Theme.spacing.s8
                                            anchors.verticalCenter: parent.verticalCenter
                                            spacing: Theme.spacing.s8

                                            Icon {
                                                anchors.verticalCenter: parent.verticalCenter
                                                name: sugRow.sugType === "artist" ? "artist"
                                                    : (sugRow.sugType === "album" ? "album" : "search")
                                                size: 14
                                                color: sugRow.sugType === "artist" ? Theme.color.accent : Theme.color.labelSecondary
                                            }
                                            Label {
                                                anchors.verticalCenter: parent.verticalCenter
                                                width: parent.width - 78
                                                text: sugRow.sugText
                                                textStyle: Theme.typography.caption
                                                color: Theme.color.labelPrimary
                                                elide: Text.ElideRight
                                            }
                                            Label {
                                                anchors.verticalCenter: parent.verticalCenter
                                                text: sugRow.sugType === "artist" ? qsTr("Artist")
                                                    : (sugRow.sugType === "album" ? qsTr("Album") : "")
                                                textStyle: Theme.typography.micro
                                                color: Theme.color.labelTertiary
                                            }
                                        }

                                        MouseArea {
                                            id: sugArea
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: {
                                                page.onlineSuggestionsOpen = false;
                                                PluginManager.clearOnlineSearchSuggestions();
                                                if (sugRow.sugType === "artist" && String(sugRow.modelData.id ?? "") !== "") {
                                                    page.onlineArtistSubTab = 0;
                                                    PluginManager.openOnlineArtist({
                                                        id: String(sugRow.modelData.id ?? ""),
                                                        name: sugRow.sugText,
                                                        pluginId: String(sugRow.modelData.pluginId ?? ""),
                                                        source: String(sugRow.modelData.source ?? "")
                                                    });
                                                } else if (sugRow.sugType === "album" && String(sugRow.modelData.id ?? "") !== "") {
                                                    PluginManager.openOnlineAlbum({
                                                        id: String(sugRow.modelData.id ?? ""),
                                                        name: sugRow.sugText,
                                                        pluginId: String(sugRow.modelData.pluginId ?? ""),
                                                        source: String(sugRow.modelData.source ?? "")
                                                    });
                                                } else {
                                                    onlineTrackInput.text = sugRow.sugText;
                                                    page.runOnlineSearch(sugRow.sugText, page.onlineSearchType, false);
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        // Multi-entity commercial search tabs: Songs / Artists / Albums / Playlists
                        Flow {
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Repeater {
                                model: [
                                    { id: "track", icon: "songs", label: qsTr("Songs") },
                                    { id: "artist", icon: "artist", label: qsTr("Artists") },
                                    { id: "album", icon: "album", label: qsTr("Albums") },
                                    { id: "playlist", icon: "playlist", label: qsTr("Playlists") }
                                ]
                                delegate: Rectangle {
                                    id: entityChip
                                    required property var modelData
                                    readonly property bool active: page.onlineSearchType === String(entityChip.modelData.id)
                                    height: 28
                                    width: entityRow.implicitWidth + 2 * Theme.spacing.s12
                                    radius: height / 2
                                    color: active ? Theme.color.fillSelected
                                        : entityArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceRaised
                                    border.width: 1
                                    border.color: active ? Theme.color.accent : Theme.color.separator

                                    Row {
                                        id: entityRow
                                        anchors.centerIn: parent
                                        spacing: Theme.spacing.s4

                                        Icon {
                                            anchors.verticalCenter: parent.verticalCenter
                                            name: String(entityChip.modelData.icon)
                                            size: 13
                                            color: entityChip.active ? Theme.color.accent : Theme.color.labelSecondary
                                        }
                                        Label {
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: String(entityChip.modelData.label)
                                            textStyle: entityChip.active ? Theme.typography.captionStrong : Theme.typography.caption
                                            color: entityChip.active ? Theme.color.accent : Theme.color.labelSecondary
                                        }
                                    }
                                    MouseArea {
                                        id: entityArea
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: {
                                            const nextType = String(entityChip.modelData.id);
                                            page.onlineSearchType = nextType;
                                            if (onlineTrackInput.text.trim() !== "")
                                                page.runOnlineSearch(onlineTrackInput.text, nextType, false);
                                        }
                                    }
                                }
                            }
                        }

                        // Multi-platform source filter chips (All / NetEase / QQ / Kugou / Audius / Deezer ...)
                        Flow {
                            visible: PluginManager.onlineTrackSources.length > 1
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Rectangle {
                                height: 26
                                width: allSrcLbl.implicitWidth + 2 * Theme.spacing.s12
                                radius: height / 2
                                color: page.onlineSearchPlatformFilter === ""
                                    ? Theme.color.fillSelected
                                    : allSrcArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceRaised
                                border.width: 1
                                border.color: page.onlineSearchPlatformFilter === ""
                                    ? Theme.color.accent : Theme.color.separator

                                Label {
                                    id: allSrcLbl
                                    anchors.centerIn: parent
                                    text: qsTr("All Platforms")
                                    textStyle: Theme.typography.caption
                                    color: page.onlineSearchPlatformFilter === ""
                                        ? Theme.color.accent : Theme.color.labelSecondary
                                }
                                MouseArea {
                                    id: allSrcArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        page.onlineSearchPlatformFilter = "";
                                        if (onlineTrackInput.text.trim() !== "")
                                            page.runOnlineSearch(onlineTrackInput.text, page.onlineSearchType, false);
                                    }
                                }
                            }

                            Repeater {
                                model: PluginManager.onlineTrackSources
                                delegate: Rectangle {
                                    id: srcChip
                                    required property var modelData
                                    readonly property string pid: String(srcChip.modelData.id ?? "")
                                    readonly property bool active: page.onlineSearchPlatformFilter === pid
                                    height: 26
                                    width: srcChipLbl.implicitWidth + 2 * Theme.spacing.s12
                                    radius: height / 2
                                    color: active ? Theme.color.fillSelected
                                        : srcChipArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceRaised
                                    border.width: 1
                                    border.color: active ? Theme.color.accent : Theme.color.separator

                                    Label {
                                        id: srcChipLbl
                                        anchors.centerIn: parent
                                        text: String(srcChip.modelData.name ?? "")
                                        textStyle: Theme.typography.caption
                                        color: srcChip.active ? Theme.color.accent : Theme.color.labelSecondary
                                    }
                                    MouseArea {
                                        id: srcChipArea
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: {
                                            page.onlineSearchPlatformFilter = srcChip.pid;
                                            if (onlineTrackInput.text.trim() !== "")
                                                page.runOnlineSearch(onlineTrackInput.text, page.onlineSearchType, false);
                                        }
                                    }
                                }
                            }
                        }

                        // Recent search history pills (shown when no search results are displayed)
                        Column {
                            visible: PluginManager.onlineSearchHistory.length > 0
                                && PluginManager.onlineTrackResults.length === 0
                                && PluginManager.onlineArtistResults.length === 0
                                && PluginManager.onlineAlbumResults.length === 0
                                && PluginManager.onlinePlaylistResults.length === 0
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Item {
                                width: parent.width
                                height: 22

                                Label {
                                    anchors.left: parent.left
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: qsTr("Recent Searches")
                                    textStyle: Theme.typography.captionStrong
                                    color: Theme.color.labelSecondary
                                }

                                Button {
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    height: 22
                                    variant: "plain"
                                    text: qsTr("Clear History")
                                    onClicked: PluginManager.clearOnlineSearchHistory()
                                }
                            }

                            Flow {
                                width: parent.width
                                spacing: Theme.spacing.s8

                                Repeater {
                                    model: PluginManager.onlineSearchHistory
                                    delegate: Rectangle {
                                        id: histPill
                                        required property string modelData
                                        height: 26
                                        width: histRow.implicitWidth + 2 * Theme.spacing.s8
                                        radius: height / 2
                                        color: histArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceRaised
                                        border.width: 1
                                        border.color: Theme.color.separator

                                        Row {
                                            id: histRow
                                            anchors.centerIn: parent
                                            spacing: Theme.spacing.s4

                                            Label {
                                                anchors.verticalCenter: parent.verticalCenter
                                                text: histPill.modelData
                                                textStyle: Theme.typography.caption
                                                color: Theme.color.labelPrimary
                                            }
                                            IconButton {
                                                anchors.verticalCenter: parent.verticalCenter
                                                width: 16
                                                height: 16
                                                iconSize: 10
                                                iconName: "close"
                                                iconColor: Theme.color.labelTertiary
                                                accessibleName: qsTr("Remove search history item")
                                                onClicked: PluginManager.removeOnlineSearchHistory(histPill.modelData)
                                            }
                                        }

                                        MouseArea {
                                            id: histArea
                                            anchors.fill: parent
                                            anchors.rightMargin: 22
                                            hoverEnabled: true
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: {
                                                onlineTrackInput.text = histPill.modelData;
                                                page.runOnlineSearch(histPill.modelData, page.onlineSearchType, false);
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        // Trending / Hot search keywords (loaded from enabled online plugins)
                        Column {
                            visible: PluginManager.onlineHotKeywords.length > 0
                                && PluginManager.onlineTrackResults.length === 0
                                && PluginManager.onlineArtistResults.length === 0
                                && PluginManager.onlineAlbumResults.length === 0
                                && PluginManager.onlinePlaylistResults.length === 0
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Label {
                                text: qsTr("Trending Searches")
                                textStyle: Theme.typography.captionStrong
                                color: Theme.color.labelSecondary
                            }

                            Flow {
                                width: parent.width
                                spacing: Theme.spacing.s8

                                Repeater {
                                    model: PluginManager.onlineHotKeywords
                                    delegate: Rectangle {
                                        id: hotPill
                                        required property string modelData
                                        required property int index
                                        height: 26
                                        width: hotLbl.implicitWidth + 2 * Theme.spacing.s12
                                        radius: height / 2
                                        color: hotArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceRaised
                                        border.width: 1
                                        border.color: hotPill.index < 3
                                            ? Qt.rgba(Theme.color.accent.r, Theme.color.accent.g, Theme.color.accent.b, 0.35)
                                            : Theme.color.separator

                                        Label {
                                            id: hotLbl
                                            anchors.centerIn: parent
                                            text: hotPill.modelData
                                            textStyle: Theme.typography.caption
                                            color: hotPill.index < 3 ? Theme.color.accent : Theme.color.labelSecondary
                                        }
                                        MouseArea {
                                            id: hotArea
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: {
                                                onlineTrackInput.text = hotPill.modelData;
                                                page.runOnlineSearch(hotPill.modelData, page.onlineSearchType, false);
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        Label {
                            visible: !PluginManager.hasOnlineTrackPlugins
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: qsTr("No online music search plugins are enabled yet. Install and enable a plugin exporting searchTracks() in Settings → Plugins.")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelSecondary
                        }

                        Label {
                            visible: PluginManager.onlineTracksSearching || PluginManager.onlineTrackResolving || PluginManager.onlineTracksError !== ""
                            width: parent.width
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            text: PluginManager.onlineTrackResolving
                                ? qsTr("Resolving audio stream…")
                                : PluginManager.onlineTracksSearching
                                ? qsTr("Searching enabled online music plugins…")
                                : PluginManager.onlineTracksError
                            textStyle: Theme.typography.caption
                            color: PluginManager.onlineTracksError !== "" && !PluginManager.onlineTracksSearching && !PluginManager.onlineTrackResolving
                                ? "#F5C469" : Theme.color.labelSecondary
                        }

                        // Live online download progress / saved notice banner
                        Rectangle {
                            id: onlineDlBanner
                            readonly property bool shown: PluginManager.onlineDownloading || PluginManager.onlineDownloadStatus !== ""
                            width: parent.width
                            height: shown ? 40 : 0
                            opacity: shown ? 1.0 : 0.0
                            visible: height > 1
                            clip: true
                            radius: Theme.radius.r8
                            color: PluginManager.onlineDownloadOk
                                ? Qt.rgba(Theme.color.accent.r, Theme.color.accent.g, Theme.color.accent.b, 0.14)
                                : Theme.color.surfaceRaised
                            border.width: 1
                            border.color: PluginManager.onlineDownloadOk
                                ? Qt.rgba(Theme.color.accent.r, Theme.color.accent.g, Theme.color.accent.b, 0.42)
                                : Theme.color.separator

                            Behavior on height {
                                NumberAnimation {
                                    duration: Motion.reduceMotion ? 0 : Motion.durationShort
                                    easing.type: Easing.BezierSpline
                                    easing.bezierCurve: Motion.easeStandard
                                }
                            }
                            Behavior on opacity {
                                NumberAnimation {
                                    duration: Motion.reduceMotion ? 0 : Motion.durationShort
                                    easing.type: Easing.BezierSpline
                                    easing.bezierCurve: Motion.easeStandard
                                }
                            }

                            Rectangle {
                                visible: PluginManager.onlineDownloading
                                anchors.left: parent.left
                                anchors.bottom: parent.bottom
                                width: parent.width * Math.max(0.0, Math.min(1.0, PluginManager.onlineDownloadProgress))
                                height: 2
                                color: Theme.color.accent
                            }

                            Label {
                                anchors.left: parent.left
                                anchors.leftMargin: Theme.spacing.s12
                                anchors.right: dlBannerActions.left
                                anchors.rightMargin: Theme.spacing.s8
                                anchors.verticalCenter: parent.verticalCenter
                                text: PluginManager.onlineDownloadTitle !== ""
                                    ? (PluginManager.onlineDownloadTitle + " · " + PluginManager.onlineDownloadStatus)
                                    : PluginManager.onlineDownloadStatus
                                textStyle: Theme.typography.captionStrong
                                color: PluginManager.onlineDownloadOk ? Theme.color.accent : Theme.color.labelPrimary
                                elide: Text.ElideRight
                            }

                            Row {
                                id: dlBannerActions
                                anchors.right: parent.right
                                anchors.rightMargin: Theme.spacing.s8
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s4

                                Button {
                                    visible: PluginManager.onlineDownloadOk
                                    height: 26
                                    variant: "secondary"
                                    text: qsTr("Open Folder")
                                    onClicked: PluginManager.openDownloadsDirectory()
                                }

                                IconButton {
                                    visible: !PluginManager.onlineDownloading
                                    width: 24
                                    height: 24
                                    iconSize: 13
                                    iconName: "close"
                                    iconColor: Theme.color.labelTertiary
                                    accessibleName: qsTr("Dismiss")
                                    onClicked: PluginManager.clearOnlineDownloadStatus()
                                }
                            }
                        }
                    }
                }

                // Live feedback banner for cloud like / add-to-playlist actions
                Rectangle {
                    visible: PluginManager.cloudActionMessage !== ""
                    width: parent.width
                    height: 40
                    radius: Theme.radius.r10
                    color: PluginManager.cloudActionOk
                        ? Qt.rgba(Theme.color.accent.r, Theme.color.accent.g, Theme.color.accent.b, 0.14)
                        : Qt.rgba(Theme.color.danger.r, Theme.color.danger.g, Theme.color.danger.b, 0.14)
                    border.width: 1
                    border.color: PluginManager.cloudActionOk
                        ? Qt.rgba(Theme.color.accent.r, Theme.color.accent.g, Theme.color.accent.b, 0.36)
                        : Qt.rgba(Theme.color.danger.r, Theme.color.danger.g, Theme.color.danger.b, 0.36)

                    Label {
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s12
                        anchors.right: cloudBannerDismiss.left
                        anchors.rightMargin: Theme.spacing.s8
                        anchors.verticalCenter: parent.verticalCenter
                        text: PluginManager.cloudActionMessage
                        textStyle: Theme.typography.captionStrong
                        color: PluginManager.cloudActionOk ? Theme.color.accent : Theme.color.danger
                        elide: Text.ElideRight
                    }

                    IconButton {
                        id: cloudBannerDismiss
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s8
                        anchors.verticalCenter: parent.verticalCenter
                        visible: !PluginManager.cloudActionRunning
                        width: 24
                        height: 24
                        iconSize: 13
                        iconName: "close"
                        iconColor: Theme.color.labelTertiary
                        accessibleName: qsTr("Dismiss")
                        onClicked: PluginManager.clearCloudActionStatus()
                    }
                }

                Column {
                    visible: PluginManager.onlineTrackResults.length > 0
                    width: parent.width
                    spacing: Theme.spacing.s8

                    Row {
                        width: parent.width
                        spacing: Theme.spacing.s8

                        Label {
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("Search Results (%1)").arg(PluginManager.onlineTrackResults.length)
                            textStyle: Theme.typography.headline
                        }

                        Item { width: Math.max(8, parent.width - 260); height: 1 }

                        Button {
                            anchors.verticalCenter: parent.verticalCenter
                            height: 28
                            variant: "secondary"
                            text: qsTr("Clear")
                            onClicked: PluginManager.clearOnlineTracks()
                        }
                    }

                    Repeater {
                        model: PluginManager.onlineTrackResults

                        delegate: Rectangle {
                            id: onlineRow
                            required property var modelData
                            required property int index
                            readonly property string rowUrl: String(onlineRow.modelData.streamUrl ?? "")
                            readonly property string rowLocalPath: String(onlineRow.modelData.localPath ?? "")
                            readonly property string rowPluginId: String(onlineRow.modelData.pluginId ?? "")
                            readonly property string rowTrackId: String(onlineRow.modelData.id ?? "")
                            readonly property bool playing: PlaybackController.hasTrack && (
                                (rowPluginId !== "" && rowTrackId !== ""
                                    && String(PluginManager.activeOnlineTrack.pluginId ?? "") === rowPluginId
                                    && String(PluginManager.activeOnlineTrack.id ?? "") === rowTrackId)
                                || (rowUrl !== "" && PlaybackController.currentPath === rowUrl)
                                || (rowLocalPath !== "" && PlaybackController.currentPath === rowLocalPath))
                            readonly property bool downloaded: PluginManager.downloadedCatalogVersion >= 0
                                && PluginManager.isOnlineTrackDownloaded(
                                    String(onlineRow.modelData.title ?? ""), String(onlineRow.modelData.artist ?? ""))
                            readonly property bool hasLocalFile: rowLocalPath !== "" || downloaded
                            readonly property bool canCloudLike: rowPluginId !== "" && rowTrackId !== ""
                                && PluginManager.pluginSupportsCloudLike(rowPluginId)
                            readonly property bool canCloudCollect: rowPluginId !== "" && rowTrackId !== ""
                                && PluginManager.pluginSupportsCloudPlaylistEdit(rowPluginId)
                            readonly property bool cloudLiked: canCloudLike
                                && PluginManager.cloudLikesVersion >= 0
                                && PluginManager.isCloudTrackLiked(rowPluginId, rowTrackId)
                            width: parent.width
                            height: 62
                            radius: Theme.radius.r12
                            color: onlineRow.playing
                                ? Qt.rgba(Theme.color.accent.r, Theme.color.accent.g, Theme.color.accent.b, 0.14)
                                : onlineRowArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceSunken
                            border.width: onlineRow.playing ? 1 : 0
                            border.color: Qt.rgba(Theme.color.accent.r, Theme.color.accent.g, Theme.color.accent.b, 0.45)

                            MouseArea {
                                id: onlineRowArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onDoubleClicked: PluginManager.playOnlineTrackList(
                                    PluginManager.onlineTrackResults, onlineRow.index,
                                    PlaybackController, LyricsModel, AppSettings.networkProxyUrl)
                            }

                            // Cover thumbnail (GPU-rounded via Artwork for remote HTTPS covers)
                            Artwork {
                                id: onlineCoverBox
                                anchors.left: parent.left
                                anchors.leftMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                width: 42
                                height: 42
                                radius: Theme.radius.r8
                                source: String(onlineRow.modelData.coverUrl ?? "")
                            }

                            Column {
                                anchors.left: onlineCoverBox.right
                                anchors.leftMargin: Theme.spacing.s12
                                anchors.right: onlineRowActions.left
                                anchors.rightMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: 2

                                Label {
                                    width: parent.width
                                    text: String(onlineRow.modelData.title ?? "")
                                    textStyle: Theme.typography.body
                                    color: onlineRow.playing ? Theme.color.accent : Theme.color.labelPrimary
                                    elide: Text.ElideRight
                                }

                                Label {
                                    width: parent.width
                                    text: {
                                        const parts = [];
                                        const ar = String(onlineRow.modelData.artist ?? "");
                                        if (ar !== "")
                                            parts.push(ar);
                                        const al = String(onlineRow.modelData.album ?? "");
                                        if (al !== "")
                                            parts.push(al);
                                        const src = String(onlineRow.modelData.source ?? "");
                                        if (src !== "")
                                            parts.push(src);
                                        if (onlineRow.hasLocalFile)
                                            parts.push(qsTr("Local"));
                                        const badge = String(onlineRow.modelData.badge ?? "");
                                        if (badge !== "")
                                            parts.push(badge);
                                        const dur = page.formatNetDuration(Number(onlineRow.modelData.duration ?? 0));
                                        if (dur !== "")
                                            parts.push(dur);
                                        return parts.join(" · ");
                                    }
                                    textStyle: Theme.typography.caption
                                    color: Theme.color.labelSecondary
                                    elide: Text.ElideRight
                                }
                            }

                            Row {
                                id: onlineRowActions
                                anchors.right: parent.right
                                anchors.rightMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s8

                                IconButton {
                                    visible: String(onlineRow.modelData.artist ?? "").trim() !== ""
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 34
                                    height: 34
                                    iconSize: 15
                                    iconName: "artist"
                                    iconColor: Theme.color.labelSecondary
                                    accessibleName: qsTr("Open Artist Page")
                                    onClicked: {
                                        page.onlineArtistSubTab = 0;
                                        const aid = String(onlineRow.modelData.artistId ?? "");
                                        const aname = String(onlineRow.modelData.artist ?? "").split("/")[0].trim();
                                        if (aid !== "") {
                                            PluginManager.openOnlineArtist({
                                                id: aid,
                                                name: aname,
                                                pluginId: onlineRow.rowPluginId,
                                                source: String(onlineRow.modelData.source ?? "")
                                            });
                                        } else {
                                            PluginManager.openOnlineArtistByName(aname, onlineRow.rowPluginId);
                                        }
                                    }
                                }

                                IconButton {
                                    visible: onlineRow.canCloudLike
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 34
                                    height: 34
                                    iconSize: 16
                                    iconName: onlineRow.cloudLiked ? "heartFilled" : "heart"
                                    iconColor: onlineRow.cloudLiked ? Theme.color.danger : Theme.color.labelSecondary
                                    accessibleName: onlineRow.cloudLiked ? qsTr("Unlike on Cloud") : qsTr("Like on Cloud")
                                    onClicked: PluginManager.toggleCloudTrackLike(onlineRow.modelData)
                                }

                                IconButton {
                                    visible: onlineRow.canCloudCollect
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 34
                                    height: 34
                                    iconSize: 16
                                    iconName: "plus"
                                    iconColor: Theme.color.labelSecondary
                                    accessibleName: qsTr("Add to Cloud Playlist")
                                    onClicked: page.openCloudCollectDialog(onlineRow.modelData)
                                }

                                IconButton {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 34
                                    height: 34
                                    iconSize: 16
                                    iconName: "download"
                                    iconColor: onlineRow.hasLocalFile ? Theme.color.accent : Theme.color.labelSecondary
                                    enabled: onlineRow.hasLocalFile || !PluginManager.onlineDownloading
                                    accessibleName: onlineRow.hasLocalFile ? qsTr("Already in Local Library") : qsTr("Download")
                                    onClicked: {
                                        if (onlineRow.downloaded) {
                                            PluginManager.openDownloadsDirectory();
                                        } else if (!onlineRow.hasLocalFile) {
                                            PluginManager.downloadOnlineTrack(
                                                onlineRow.modelData, AppSettings.networkProxyUrl);
                                        }
                                    }
                                }

                                IconButton {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 34
                                    height: 34
                                    iconSize: 15
                                    iconName: "queue"
                                    iconColor: Theme.color.labelSecondary
                                    accessibleName: qsTr("Play Next")
                                    onClicked: PluginManager.playNextOnlineTrack(onlineRow.modelData)
                                }

                                Button {
                                    id: onlinePlayBtn
                                    anchors.verticalCenter: parent.verticalCenter
                                    variant: onlineRow.playing ? "primary" : "secondary"
                                    iconName: "play"
                                    text: (onlineRow.playing && PluginManager.onlineTrackResolving)
                                        ? qsTr("Resolving…")
                                        : (onlineRow.playing ? qsTr("Playing") : qsTr("Play"))
                                    onClicked: PluginManager.playOnlineTrackList(
                                        PluginManager.onlineTrackResults, onlineRow.index,
                                        PlaybackController, LyricsModel, AppSettings.networkProxyUrl)
                                }
                            }
                        }
                    }
                    Button {
                        visible: PluginManager.onlineSearchCanLoadMore && PluginManager.onlineSearchType === "track"
                        anchors.horizontalCenter: parent.horizontalCenter
                        height: 32
                        variant: "secondary"
                        enabled: !PluginManager.onlineTracksSearching
                        text: PluginManager.onlineTracksSearching ? qsTr("Loading…") : qsTr("Load More")
                        onClicked: page.runOnlineSearch(PluginManager.onlineSearchKeyword, "track", true)
                    }
                }

                // ===================== ARTIST SEARCH RESULTS =====================
                Column {
                    visible: PluginManager.onlineArtistResults.length > 0
                    width: parent.width
                    spacing: Theme.spacing.s8

                    Row {
                        width: parent.width
                        spacing: Theme.spacing.s8

                        Label {
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("Artists (%1)").arg(PluginManager.onlineArtistResults.length)
                            textStyle: Theme.typography.headline
                        }
                        Item { width: Math.max(8, parent.width - 220); height: 1 }
                        Button {
                            anchors.verticalCenter: parent.verticalCenter
                            height: 28
                            variant: "secondary"
                            text: qsTr("Clear")
                            onClicked: PluginManager.clearOnlineTracks()
                        }
                    }

                    Repeater {
                        model: PluginManager.onlineArtistResults
                        delegate: Rectangle {
                            id: artistCardRow
                            required property var modelData
                            width: parent.width
                            height: 68
                            radius: Theme.radius.r12
                            color: artistCardArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceSunken

                            MouseArea {
                                id: artistCardArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    page.onlineArtistSubTab = 0;
                                    PluginManager.openOnlineArtist(artistCardRow.modelData);
                                }
                            }

                            Artwork {
                                id: artistCardAvatar
                                anchors.left: parent.left
                                anchors.leftMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                width: 48
                                height: 48
                                radius: 24
                                placeholderIcon: "artist"
                                source: String(artistCardRow.modelData.avatarUrl ?? "")
                            }

                            Column {
                                anchors.left: artistCardAvatar.right
                                anchors.leftMargin: Theme.spacing.s12
                                anchors.right: artistCardRight.left
                                anchors.rightMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: 2

                                Label {
                                    width: parent.width
                                    text: {
                                        const nm = String(artistCardRow.modelData.name ?? "");
                                        const al = String(artistCardRow.modelData.alias ?? "");
                                        return al !== "" ? (nm + " (" + al + ")") : nm;
                                    }
                                    textStyle: Theme.typography.body
                                    elide: Text.ElideRight
                                }

                                Label {
                                    width: parent.width
                                    text: {
                                        const parts = [];
                                        const sc = Number(artistCardRow.modelData.songCount ?? 0);
                                        const ac = Number(artistCardRow.modelData.albumCount ?? 0);
                                        if (sc > 0) parts.push(qsTr("%1 songs").arg(sc));
                                        if (ac > 0) parts.push(qsTr("%1 albums").arg(ac));
                                        const src = String(artistCardRow.modelData.source ?? "");
                                        if (src !== "") parts.push(src);
                                        return parts.join(" · ");
                                    }
                                    textStyle: Theme.typography.caption
                                    color: Theme.color.labelSecondary
                                    elide: Text.ElideRight
                                }
                            }

                            Row {
                                id: artistCardRight
                                anchors.right: parent.right
                                anchors.rightMargin: Theme.spacing.s16
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.spacing.s8

                                Label {
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: qsTr("Artist Page")
                                    textStyle: Theme.typography.caption
                                    color: artistCardArea.containsMouse ? Theme.color.accent : Theme.color.labelSecondary
                                }
                                Icon {
                                    anchors.verticalCenter: parent.verticalCenter
                                    name: "chevronRight"
                                    size: 16
                                    color: Theme.color.labelTertiary
                                }
                            }
                        }
                    }

                    Button {
                        visible: PluginManager.onlineSearchCanLoadMore && PluginManager.onlineSearchType === "artist"
                        anchors.horizontalCenter: parent.horizontalCenter
                        height: 32
                        variant: "secondary"
                        enabled: !PluginManager.onlineTracksSearching
                        text: PluginManager.onlineTracksSearching ? qsTr("Loading…") : qsTr("Load More")
                        onClicked: page.runOnlineSearch(PluginManager.onlineSearchKeyword, "artist", true)
                    }
                }

                // ===================== ALBUM SEARCH RESULTS =====================
                Column {
                    visible: PluginManager.onlineAlbumResults.length > 0
                    width: parent.width
                    spacing: Theme.spacing.s8

                    Row {
                        width: parent.width
                        spacing: Theme.spacing.s8

                        Label {
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("Albums (%1)").arg(PluginManager.onlineAlbumResults.length)
                            textStyle: Theme.typography.headline
                        }
                        Item { width: Math.max(8, parent.width - 220); height: 1 }
                        Button {
                            anchors.verticalCenter: parent.verticalCenter
                            height: 28
                            variant: "secondary"
                            text: qsTr("Clear")
                            onClicked: PluginManager.clearOnlineTracks()
                        }
                    }

                    Repeater {
                        model: PluginManager.onlineAlbumResults
                        delegate: Rectangle {
                            id: albumCardRow
                            required property var modelData
                            width: parent.width
                            height: 68
                            radius: Theme.radius.r12
                            color: albumCardArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceSunken

                            MouseArea {
                                id: albumCardArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: PluginManager.openOnlineAlbum(albumCardRow.modelData)
                            }

                            Artwork {
                                id: albumCardCov
                                anchors.left: parent.left
                                anchors.leftMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                width: 48
                                height: 48
                                radius: Theme.radius.r8
                                placeholderIcon: "album"
                                source: String(albumCardRow.modelData.coverUrl ?? "")
                            }

                            Column {
                                anchors.left: albumCardCov.right
                                anchors.leftMargin: Theme.spacing.s12
                                anchors.right: albumCardChev.left
                                anchors.rightMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: 2

                                Label {
                                    width: parent.width
                                    text: String(albumCardRow.modelData.name ?? "")
                                    textStyle: Theme.typography.body
                                    elide: Text.ElideRight
                                }

                                Label {
                                    width: parent.width
                                    text: {
                                        const parts = [];
                                        const ar = String(albumCardRow.modelData.artist ?? "");
                                        if (ar !== "") parts.push(ar);
                                        const yr = String(albumCardRow.modelData.publishYear ?? "");
                                        if (yr !== "") parts.push(yr);
                                        const tc = Number(albumCardRow.modelData.trackCount ?? 0);
                                        if (tc > 0) parts.push(qsTr("%1 tracks").arg(tc));
                                        const src = String(albumCardRow.modelData.source ?? "");
                                        if (src !== "") parts.push(src);
                                        return parts.join(" · ");
                                    }
                                    textStyle: Theme.typography.caption
                                    color: Theme.color.labelSecondary
                                    elide: Text.ElideRight
                                }
                            }

                            Icon {
                                id: albumCardChev
                                anchors.right: parent.right
                                anchors.rightMargin: Theme.spacing.s16
                                anchors.verticalCenter: parent.verticalCenter
                                name: "chevronRight"
                                size: 16
                                color: Theme.color.labelTertiary
                            }
                        }
                    }

                    Button {
                        visible: PluginManager.onlineSearchCanLoadMore && PluginManager.onlineSearchType === "album"
                        anchors.horizontalCenter: parent.horizontalCenter
                        height: 32
                        variant: "secondary"
                        enabled: !PluginManager.onlineTracksSearching
                        text: PluginManager.onlineTracksSearching ? qsTr("Loading…") : qsTr("Load More")
                        onClicked: page.runOnlineSearch(PluginManager.onlineSearchKeyword, "album", true)
                    }
                }

                // ===================== PUBLIC PLAYLIST SEARCH RESULTS =====================
                Column {
                    visible: PluginManager.onlinePlaylistResults.length > 0
                    width: parent.width
                    spacing: Theme.spacing.s8

                    Row {
                        width: parent.width
                        spacing: Theme.spacing.s8

                        Label {
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("Playlists (%1)").arg(PluginManager.onlinePlaylistResults.length)
                            textStyle: Theme.typography.headline
                        }
                        Item { width: Math.max(8, parent.width - 220); height: 1 }
                        Button {
                            anchors.verticalCenter: parent.verticalCenter
                            height: 28
                            variant: "secondary"
                            text: qsTr("Clear")
                            onClicked: PluginManager.clearOnlineTracks()
                        }
                    }

                    Repeater {
                        model: PluginManager.onlinePlaylistResults
                        delegate: Rectangle {
                            id: pubPlRow
                            required property var modelData
                            width: parent.width
                            height: 68
                            radius: Theme.radius.r12
                            color: pubPlArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceSunken

                            MouseArea {
                                id: pubPlArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: PluginManager.openAccountPlaylist(pubPlRow.modelData)
                            }

                            Artwork {
                                id: pubPlCov
                                anchors.left: parent.left
                                anchors.leftMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                width: 48
                                height: 48
                                radius: Theme.radius.r8
                                placeholderIcon: "playlist"
                                source: String(pubPlRow.modelData.coverUrl ?? "")
                            }

                            Column {
                                anchors.left: pubPlCov.right
                                anchors.leftMargin: Theme.spacing.s12
                                anchors.right: pubPlChev.left
                                anchors.rightMargin: Theme.spacing.s12
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: 2

                                Label {
                                    width: parent.width
                                    text: String(pubPlRow.modelData.name ?? "")
                                    textStyle: Theme.typography.body
                                    elide: Text.ElideRight
                                }

                                Label {
                                    width: parent.width
                                    text: {
                                        const parts = [];
                                        const cr = String(pubPlRow.modelData.creator ?? "");
                                        if (cr !== "") parts.push(cr);
                                        const tc = Number(pubPlRow.modelData.trackCount ?? 0);
                                        if (tc > 0) parts.push(qsTr("%1 tracks").arg(tc));
                                        const pc = page.formatPlayCount(Number(pubPlRow.modelData.playCount ?? 0));
                                        if (pc !== "") parts.push(qsTr("%1 plays").arg(pc));
                                        const src = String(pubPlRow.modelData.source ?? "");
                                        if (src !== "") parts.push(src);
                                        return parts.join(" · ");
                                    }
                                    textStyle: Theme.typography.caption
                                    color: Theme.color.labelSecondary
                                    elide: Text.ElideRight
                                }
                            }

                            Icon {
                                id: pubPlChev
                                anchors.right: parent.right
                                anchors.rightMargin: Theme.spacing.s16
                                anchors.verticalCenter: parent.verticalCenter
                                name: "chevronRight"
                                size: 16
                                color: Theme.color.labelTertiary
                            }
                        }
                    }

                    Button {
                        visible: PluginManager.onlineSearchCanLoadMore && PluginManager.onlineSearchType === "playlist"
                        anchors.horizontalCenter: parent.horizontalCenter
                        height: 32
                        variant: "secondary"
                        enabled: !PluginManager.onlineTracksSearching
                        text: PluginManager.onlineTracksSearching ? qsTr("Loading…") : qsTr("Load More")
                        onClicked: page.runOnlineSearch(PluginManager.onlineSearchKeyword, "playlist", true)
                    }
                }

                // ===================== MY CLOUD PLAYLISTS (ACCOUNT) =====================
                Column {
                    visible: PluginManager.hasAccountPlaylistPlugins
                    width: parent.width
                    spacing: Theme.spacing.s12

                    Item {
                        width: parent.width
                        height: 32

                        Row {
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: Theme.spacing.s8

                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: PluginManager.activeCloudPlaylistName !== ""
                                    ? PluginManager.activeCloudPlaylistName
                                    : qsTr("My Cloud Playlists")
                                textStyle: Theme.typography.headline
                            }

                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                visible: PluginManager.activeCloudPlaylistName === "" && PluginManager.accountPlaylists.length > 0
                                text: qsTr("%1 playlists").arg(PluginManager.accountPlaylists.length)
                                textStyle: Theme.typography.caption
                                color: Theme.color.labelTertiary
                            }
                        }

                        Row {
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: Theme.spacing.s8

                            Button {
                                visible: PluginManager.activeCloudPlaylistName !== ""
                                height: 30
                                variant: "secondary"
                                iconName: "chevronLeft"
                                text: qsTr("All Playlists")
                                onClicked: {
                                    page.cloudTrackFilterText = "";
                                    PluginManager.closeAccountPlaylist();
                                }
                            }

                            Button {
                                height: 30
                                variant: "secondary"
                                enabled: !PluginManager.accountPlaylistsLoading && !PluginManager.accountPlaylistTracksLoading
                                text: (PluginManager.accountPlaylistsLoading || PluginManager.accountPlaylistTracksLoading)
                                    ? qsTr("Loading…") : qsTr("Refresh")
                                onClicked: {
                                    page.cloudPlaylistsAutoTried = true;
                                    if (PluginManager.activeCloudPlaylistName !== "")
                                        PluginManager.refreshActiveCloudPlaylist();
                                    else
                                        PluginManager.loadAccountPlaylists();
                                }
                            }
                        }
                    }

                    Label {
                        visible: PluginManager.accountPlaylistsError !== "" && !PluginManager.accountPlaylistsLoading && !PluginManager.accountPlaylistTracksLoading
                        width: parent.width
                        wrapMode: Text.WordWrap
                        elide: Text.ElideNone
                        text: PluginManager.accountPlaylistsError
                        textStyle: Theme.typography.caption
                        color: "#F5C469"
                    }

                    // Per-platform partial auth/expiry warnings (visible even when another platform succeeded)
                    Repeater {
                        model: PluginManager.activeCloudPlaylistName === "" ? PluginManager.accountPlaylistErrors : []
                        delegate: Rectangle {
                            required property var modelData
                            width: parent.width
                            height: errBannerLbl.implicitHeight + Theme.spacing.s12
                            radius: Theme.radius.r8
                            color: Qt.rgba(0.96, 0.77, 0.41, 0.12)
                            border.width: 1
                            border.color: Qt.rgba(0.96, 0.77, 0.41, 0.35)

                            Label {
                                id: errBannerLbl
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                anchors.margins: Theme.spacing.s12
                                wrapMode: Text.WordWrap
                                elide: Text.ElideNone
                                text: String(parent.modelData.pluginName ?? "") + ": " + String(parent.modelData.error ?? "")
                                textStyle: Theme.typography.caption
                                color: "#F5C469"
                            }
                        }
                    }

                    // Multi-platform filter chips for Cloud Playlists (All / NetEase / QQ / Kugou ...)
                    Flow {
                        readonly property var cloudSources: {
                            const seen = {};
                            const list = [];
                            const pls = PluginManager.accountPlaylists;
                            for (let i = 0; i < pls.length; ++i) {
                                const pid = String(pls[i].pluginId ?? "");
                                const src = String(pls[i].source ?? pid);
                                if (pid !== "" && !seen[pid]) {
                                    seen[pid] = true;
                                    list.push({ id: pid, name: src });
                                }
                            }
                            return list;
                        }
                        visible: PluginManager.activeCloudPlaylistName === "" && cloudSources.length > 1
                        width: parent.width
                        spacing: Theme.spacing.s8

                        Rectangle {
                            height: 26
                            width: allPlSrcLbl.implicitWidth + 2 * Theme.spacing.s12
                            radius: height / 2
                            color: page.cloudPlaylistPlatformFilter === ""
                                ? Theme.color.fillSelected
                                : allPlSrcArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceRaised
                            border.width: 1
                            border.color: page.cloudPlaylistPlatformFilter === ""
                                ? Theme.color.accent : Theme.color.separator

                            Label {
                                id: allPlSrcLbl
                                anchors.centerIn: parent
                                text: qsTr("All Accounts")
                                textStyle: Theme.typography.caption
                                color: page.cloudPlaylistPlatformFilter === ""
                                    ? Theme.color.accent : Theme.color.labelSecondary
                            }
                            MouseArea {
                                id: allPlSrcArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: page.cloudPlaylistPlatformFilter = ""
                            }
                        }

                        Repeater {
                            model: parent.cloudSources
                            delegate: Rectangle {
                                id: plSrcChip
                                required property var modelData
                                readonly property string pid: String(plSrcChip.modelData.id ?? "")
                                readonly property bool active: page.cloudPlaylistPlatformFilter === pid
                                height: 26
                                width: plSrcLbl.implicitWidth + 2 * Theme.spacing.s12
                                radius: height / 2
                                color: active ? Theme.color.fillSelected
                                    : plSrcArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceRaised
                                border.width: 1
                                border.color: active ? Theme.color.accent : Theme.color.separator

                                Label {
                                    id: plSrcLbl
                                    anchors.centerIn: parent
                                    text: String(plSrcChip.modelData.name ?? "")
                                    textStyle: Theme.typography.caption
                                    color: plSrcChip.active ? Theme.color.accent : Theme.color.labelSecondary
                                }
                                MouseArea {
                                    id: plSrcArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: page.cloudPlaylistPlatformFilter = plSrcChip.pid
                                }
                            }
                        }
                    }

                    // Playlist card shelf (shown when no individual cloud playlist is open)
                    Flow {
                        id: cloudPlFlow
                        visible: PluginManager.activeCloudPlaylistName === "" && PluginManager.accountPlaylists.length > 0
                        width: parent.width
                        spacing: Theme.spacing.s12

                        Repeater {
                            model: page.filteredCloudPlaylists()

                            delegate: Rectangle {
                                id: cloudPlCard
                                required property var modelData
                                readonly property int cols: cloudPlFlow.width >= 820 ? 3 : 2
                                width: Math.max(180, Math.floor((cloudPlFlow.width - (cols - 1) * Theme.spacing.s12) / cols))
                                height: 74
                                radius: Theme.radius.r12
                                color: cloudPlArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceSunken
                                border.width: 1
                                border.color: cloudPlArea.containsMouse ? Theme.color.separator : "transparent"

                                Behavior on color {
                                    ColorAnimation { duration: Motion.reduceMotion ? 0 : 120 }
                                }

                                MouseArea {
                                    id: cloudPlArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        page.cloudTrackFilterText = "";
                                        PluginManager.openAccountPlaylist(cloudPlCard.modelData);
                                    }
                                }

                                Artwork {
                                    id: cloudPlCover
                                    anchors.left: parent.left
                                    anchors.leftMargin: Theme.spacing.s12
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 50
                                    height: 50
                                    radius: Theme.radius.r8
                                    source: String(cloudPlCard.modelData.coverUrl ?? "")
                                }

                                Column {
                                    anchors.left: cloudPlCover.right
                                    anchors.leftMargin: Theme.spacing.s12
                                    anchors.right: parent.right
                                    anchors.rightMargin: Theme.spacing.s12
                                    anchors.verticalCenter: parent.verticalCenter
                                    spacing: 3

                                    Label {
                                        width: parent.width
                                        text: String(cloudPlCard.modelData.name ?? "")
                                        textStyle: Theme.typography.headline
                                        elide: Text.ElideRight
                                    }

                                    Label {
                                        width: parent.width
                                        text: {
                                            const parts = [];
                                            const cnt = Number(cloudPlCard.modelData.trackCount ?? 0);
                                            if (cnt > 0)
                                                parts.push(qsTr("%1 tracks").arg(cnt));
                                            const src = String(cloudPlCard.modelData.source ?? "");
                                            if (src !== "")
                                                parts.push(src);
                                            const cr = String(cloudPlCard.modelData.creator ?? "");
                                            if (cr !== "")
                                                parts.push(cr);
                                            return parts.join(" · ");
                                        }
                                        textStyle: Theme.typography.caption
                                        color: Theme.color.labelSecondary
                                        elide: Text.ElideRight
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // Virtualized full-height ListView for open cloud playlists (handles 1,000–5,000+ songs at
    // 144/240 FPS by instantiating only the ~15 rows visible in the viewport).
    ListView {
        id: cloudPlaylistView
        anchors.fill: parent
        visible: page.showingOpenCloudPlaylist
        clip: true
        interactive: false
        boundsBehavior: Flickable.StopAtBounds
        cacheBuffer: 420
        spacing: Theme.spacing.s8
        model: page.showingOpenCloudPlaylist ? page.pagedCloudTrackEntries : []

        WheelScroller {
            id: cloudPlaylistScroller
            flickable: cloudPlaylistView
        }

        header: Item {
            id: cloudHeaderWrap
            width: cloudPlaylistView.width
            height: cloudHeaderCol.implicitHeight + Theme.spacing.s24 + Theme.spacing.s12

            Column {
                id: cloudHeaderCol
                x: Theme.spacing.s32
                y: Theme.spacing.s24
                width: Math.min(cloudPlaylistView.width - 2 * Theme.spacing.s32, 1040)
                spacing: Theme.spacing.s12

                Item {
                    width: parent.width
                    height: 36

                    Row {
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s12

                        Button {
                            anchors.verticalCenter: parent.verticalCenter
                            height: 32
                            variant: "secondary"
                            iconName: "chevronLeft"
                            text: qsTr("All Playlists")
                            onClicked: {
                                page.cloudTrackFilterText = "";
                                PluginManager.closeAccountPlaylist();
                            }
                        }

                        Label {
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("Online Music")
                            textStyle: Theme.typography.title2
                        }
                    }

                    Button {
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        height: 32
                        variant: "secondary"
                        enabled: !PluginManager.accountPlaylistTracksLoading
                        text: PluginManager.accountPlaylistTracksLoading ? qsTr("Loading…") : qsTr("Refresh")
                        onClicked: PluginManager.refreshActiveCloudPlaylist()
                    }
                }

                Rectangle {
                    width: parent.width
                    height: 68
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Artwork {
                        id: activePlCov
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s12
                        anchors.verticalCenter: parent.verticalCenter
                        width: 46
                        height: 46
                        radius: Theme.radius.r8
                        source: PluginManager.activeCloudPlaylistCover
                    }

                    Column {
                        anchors.left: activePlCov.right
                        anchors.leftMargin: Theme.spacing.s12
                        anchors.right: cloudHeaderActions.left
                        anchors.rightMargin: Theme.spacing.s12
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 2

                        Label {
                            width: parent.width
                            text: PluginManager.activeCloudPlaylistName
                            textStyle: Theme.typography.headline
                            elide: Text.ElideRight
                        }

                        Label {
                            width: parent.width
                            text: PluginManager.accountPlaylistTracksLoading
                                ? qsTr("Loading playlist tracks…")
                                : (page.cloudTrackFilterText.trim() !== ""
                                    ? qsTr("%1 · %2 / %3 tracks")
                                        .arg(PluginManager.activeCloudPlaylistSource)
                                        .arg(page.filteredCloudTrackEntries.length)
                                        .arg(PluginManager.accountPlaylistTracks.length)
                                    : qsTr("%1 · %2 tracks")
                                        .arg(PluginManager.activeCloudPlaylistSource)
                                        .arg(PluginManager.accountPlaylistTracks.length))
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelSecondary
                            elide: Text.ElideRight
                        }
                    }

                    Row {
                        id: cloudHeaderActions
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s12
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s8

                        Button {
                            visible: page.cloudPlayingRawIndex >= 0
                            height: 32
                            variant: "secondary"
                            iconName: "locate"
                            text: qsTr("Locate")
                            Accessible.name: qsTr("Jump to currently playing song")
                            onClicked: page.locateCurrentTrack()
                        }

                        Button {
                            id: playAllCloudBtn
                            height: 32
                            variant: "primary"
                            iconName: "play"
                            enabled: PluginManager.accountPlaylistTracks.length > 0 && !PluginManager.accountPlaylistTracksLoading
                            text: qsTr("Play All")
                            onClicked: PluginManager.playOnlineTrackList(
                                PluginManager.accountPlaylistTracks, 0,
                                PlaybackController, LyricsModel, AppSettings.networkProxyUrl)
                        }
                    }
                }

                Rectangle {
                    visible: PluginManager.accountPlaylistTracks.length > 8
                    width: parent.width
                    height: 36
                    radius: Theme.radius.r8
                    color: Theme.color.surfaceRaised
                    border.width: 1
                    border.color: cloudFilterInput.activeFocus ? Theme.color.accent : Theme.color.separator

                    TextInput {
                        id: cloudFilterInput
                        anchors.fill: parent
                        anchors.leftMargin: Theme.spacing.s12
                        anchors.rightMargin: 32
                        verticalAlignment: TextInput.AlignVCenter
                        color: Theme.color.labelPrimary
                        selectionColor: Theme.color.fillSelected
                        selectedTextColor: Theme.color.labelPrimary
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.typography.callout.size
                        selectByMouse: true
                        clip: true
                        text: page.cloudTrackFilterText
                        onTextChanged: page.cloudTrackFilterText = text

                        Label {
                            anchors.fill: parent
                            verticalAlignment: Text.AlignVCenter
                            visible: cloudFilterInput.text.length === 0
                            text: qsTr("Filter tracks in this playlist…")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelTertiary
                        }
                    }

                    IconButton {
                        visible: page.cloudTrackFilterText !== ""
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s4
                        anchors.verticalCenter: parent.verticalCenter
                        width: 24
                        height: 24
                        iconSize: 13
                        iconName: "close"
                        iconColor: Theme.color.labelSecondary
                        accessibleName: qsTr("Clear filter")
                        onClicked: page.cloudTrackFilterText = ""
                    }
                }

                // Cloud playlist pagination controls (per-page size, Prev/Next, jump-to-page input)
                Rectangle {
                    visible: page.filteredCloudTrackEntries.length > 10
                    width: parent.width
                    height: cloudPagerFlow.implicitHeight + 2 * Theme.spacing.s8
                    radius: Theme.radius.r10
                    color: Theme.color.surfaceSunken

                    Flow {
                        id: cloudPagerFlow
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: Theme.spacing.s12
                        anchors.rightMargin: Theme.spacing.s12
                        spacing: Theme.spacing.s8

                        Label {
                            height: 26
                            verticalAlignment: Text.AlignVCenter
                            text: qsTr("Per page:")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelSecondary
                        }

                        Repeater {
                            model: [
                                { size: 10, label: "10" },
                                { size: 20, label: "20" },
                                { size: 50, label: "50" },
                                { size: 100, label: "100" },
                                { size: 200, label: "200" },
                                { size: 500, label: "500" },
                                { size: 0, label: qsTr("All") }
                            ]
                            delegate: Rectangle {
                                id: pageSizeChip
                                required property var modelData
                                readonly property bool active: AppSettings.playlistPageSize === Number(pageSizeChip.modelData.size)
                                height: 26
                                width: Math.max(34, psLbl.implicitWidth + 14)
                                radius: 13
                                color: active ? Theme.color.fillSelected
                                    : psArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceRaised
                                border.width: 1
                                border.color: active ? Theme.color.accent : Theme.color.separator

                                Label {
                                    id: psLbl
                                    anchors.centerIn: parent
                                    text: String(pageSizeChip.modelData.label)
                                    textStyle: pageSizeChip.active ? Theme.typography.captionStrong : Theme.typography.caption
                                    tabularNumbers: true
                                    color: pageSizeChip.active ? Theme.color.accent : Theme.color.labelSecondary
                                }
                                MouseArea {
                                    id: psArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: AppSettings.playlistPageSize = Number(pageSizeChip.modelData.size)
                                }
                            }
                        }

                        Row {
                            visible: page.cloudPlaylistTotalPages > 1
                            spacing: 6

                            Button {
                                height: 26
                                variant: "secondary"
                                enabled: page.cloudPlaylistPage > 1
                                text: qsTr("Prev")
                                onClicked: page.jumpToCloudPlaylistPage(page.cloudPlaylistPage - 1)
                            }

                            Label {
                                height: 26
                                verticalAlignment: Text.AlignVCenter
                                text: qsTr("Page %1 / %2").arg(page.cloudPlaylistPage).arg(page.cloudPlaylistTotalPages)
                                textStyle: Theme.typography.captionStrong
                                tabularNumbers: true
                                color: Theme.color.labelPrimary
                            }

                            Button {
                                height: 26
                                variant: "secondary"
                                enabled: page.cloudPlaylistPage < page.cloudPlaylistTotalPages
                                text: qsTr("Next")
                                onClicked: page.jumpToCloudPlaylistPage(page.cloudPlaylistPage + 1)
                            }

                            Rectangle {
                                width: 54
                                height: 26
                                radius: Theme.radius.r6
                                color: Theme.color.surfaceRaised
                                border.width: 1
                                border.color: cloudPageJumpInput.activeFocus ? Theme.color.accent : Theme.color.separator

                                TextInput {
                                    id: cloudPageJumpInput
                                    anchors.fill: parent
                                    anchors.leftMargin: 6
                                    anchors.rightMargin: 6
                                    verticalAlignment: TextInput.AlignVCenter
                                    horizontalAlignment: TextInput.AlignHCenter
                                    color: Theme.color.labelPrimary
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.typography.caption.size
                                    inputMethodHints: Qt.ImhDigitsOnly
                                    selectByMouse: true
                                    clip: true
                                    onAccepted: {
                                        const n = parseInt(text.trim(), 10);
                                        if (!isNaN(n))
                                            page.jumpToCloudPlaylistPage(n);
                                        text = "";
                                        focus = false;
                                    }

                                    Label {
                                        anchors.centerIn: parent
                                        visible: cloudPageJumpInput.text.length === 0
                                        text: qsTr("Page")
                                        textStyle: Theme.typography.micro
                                        color: Theme.color.labelTertiary
                                    }
                                }
                            }

                            Button {
                                height: 26
                                variant: "secondary"
                                text: qsTr("Go")
                                onClicked: {
                                    const n = parseInt(cloudPageJumpInput.text.trim(), 10);
                                    if (!isNaN(n))
                                        page.jumpToCloudPlaylistPage(n);
                                    cloudPageJumpInput.text = "";
                                }
                            }
                        }
                    }
                }
            }
        }

        footer: Item {
            width: cloudPlaylistView.width
            height: (page.cloudPlaylistTotalPages > 1 ? 52 : 0) + page.bottomInset + Theme.spacing.s48

            Row {
                visible: page.cloudPlaylistTotalPages > 1
                anchors.horizontalCenter: parent.horizontalCenter
                y: Theme.spacing.s12
                spacing: Theme.spacing.s12

                Button {
                    height: 32
                    variant: "secondary"
                    enabled: page.cloudPlaylistPage > 1
                    text: qsTr("Previous Page")
                    onClicked: page.jumpToCloudPlaylistPage(page.cloudPlaylistPage - 1)
                }

                Label {
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Page %1 / %2 (%3 tracks)")
                        .arg(page.cloudPlaylistPage)
                        .arg(page.cloudPlaylistTotalPages)
                        .arg(page.filteredCloudTrackEntries.length)
                    textStyle: Theme.typography.caption
                    tabularNumbers: true
                    color: Theme.color.labelSecondary
                }

                Button {
                    height: 32
                    variant: "secondary"
                    enabled: page.cloudPlaylistPage < page.cloudPlaylistTotalPages
                    text: qsTr("Next Page")
                    onClicked: page.jumpToCloudPlaylistPage(page.cloudPlaylistPage + 1)
                }
            }
        }

        delegate: Item {
            id: plTrackWrap
            required property var modelData
            required property int index
            readonly property var trackObj: plTrackWrap.modelData.track
            readonly property int origIndex: Number(plTrackWrap.modelData.origIndex ?? plTrackWrap.index)
            width: cloudPlaylistView.width
            height: 58

            Rectangle {
                id: plTrackRow
                x: Theme.spacing.s32
                width: Math.min(cloudPlaylistView.width - 2 * Theme.spacing.s32, 1040)
                height: 58
                radius: Theme.radius.r12
                readonly property string rowUrl: String(plTrackWrap.trackObj.streamUrl ?? "")
                readonly property string rowLocalPath: String(plTrackWrap.trackObj.localPath ?? "")
                readonly property string rowPluginId: String(plTrackWrap.trackObj.pluginId ?? "")
                readonly property string rowTrackId: String(plTrackWrap.trackObj.id ?? "")
                readonly property bool playing: PlaybackController.hasTrack && (
                    (rowPluginId !== "" && rowTrackId !== ""
                        && String(PluginManager.activeOnlineTrack.pluginId ?? "") === rowPluginId
                        && String(PluginManager.activeOnlineTrack.id ?? "") === rowTrackId)
                    || (rowUrl !== "" && PlaybackController.currentPath === rowUrl)
                    || (rowLocalPath !== "" && PlaybackController.currentPath === rowLocalPath))
                readonly property bool downloaded: PluginManager.downloadedCatalogVersion >= 0
                    && PluginManager.isOnlineTrackDownloaded(
                        String(plTrackWrap.trackObj.title ?? ""), String(plTrackWrap.trackObj.artist ?? ""))
                readonly property bool hasLocalFile: rowLocalPath !== "" || downloaded
                readonly property bool canCloudLike: rowPluginId !== "" && rowTrackId !== ""
                    && PluginManager.pluginSupportsCloudLike(rowPluginId)
                readonly property bool canCloudCollect: rowPluginId !== "" && rowTrackId !== ""
                    && PluginManager.pluginSupportsCloudPlaylistEdit(rowPluginId)
                readonly property bool cloudLiked: canCloudLike
                    && PluginManager.cloudLikesVersion >= 0
                    && PluginManager.isCloudTrackLiked(rowPluginId, rowTrackId)
                readonly property bool locatedFlash: (page.cloudPageStartIndex + plTrackWrap.index) === page.cloudLocatedFlashIndex
                color: plTrackRow.locatedFlash
                    ? Qt.rgba(Theme.color.accent.r, Theme.color.accent.g, Theme.color.accent.b, 0.24)
                    : plTrackRow.playing
                    ? Qt.rgba(Theme.color.accent.r, Theme.color.accent.g, Theme.color.accent.b, 0.14)
                    : plTrackArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceSunken
                border.width: plTrackRow.locatedFlash ? 1.5 : (plTrackRow.playing ? 1 : 0)
                border.color: plTrackRow.locatedFlash
                    ? Theme.color.accent
                    : Qt.rgba(Theme.color.accent.r, Theme.color.accent.g, Theme.color.accent.b, 0.45)

                Behavior on color {
                    ColorAnimation {
                        duration: Motion.reduceMotion ? 0 : Motion.durationShort
                        easing.type: Easing.BezierSpline
                        easing.bezierCurve: Motion.easeStandard
                    }
                }

                MouseArea {
                    id: plTrackArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onDoubleClicked: PluginManager.playOnlineTrackList(
                        PluginManager.accountPlaylistTracks, plTrackWrap.origIndex,
                        PlaybackController, LyricsModel, AppSettings.networkProxyUrl)
                }

                Artwork {
                    id: plTrackCov
                    anchors.left: parent.left
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.verticalCenter: parent.verticalCenter
                    width: 40
                    height: 40
                    radius: Theme.radius.r8
                    source: String(plTrackWrap.trackObj.coverUrl ?? "")
                }

                Column {
                    anchors.left: plTrackCov.right
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.right: plTrackActions.left
                    anchors.rightMargin: Theme.spacing.s12
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 2

                    Label {
                        width: parent.width
                        text: String(plTrackWrap.trackObj.title ?? "")
                        textStyle: Theme.typography.body
                        color: plTrackRow.playing ? Theme.color.accent : Theme.color.labelPrimary
                        elide: Text.ElideRight
                    }

                    Label {
                        width: parent.width
                        text: {
                            const parts = [];
                            const ar = String(plTrackWrap.trackObj.artist ?? "");
                            if (ar !== "")
                                parts.push(ar);
                            const al = String(plTrackWrap.trackObj.album ?? "");
                            if (al !== "")
                                parts.push(al);
                            if (plTrackRow.hasLocalFile)
                                parts.push(qsTr("Local"));
                            const badge = String(plTrackWrap.trackObj.badge ?? "");
                            if (badge !== "")
                                parts.push(badge);
                            const dur = page.formatNetDuration(Number(plTrackWrap.trackObj.duration ?? 0));
                            if (dur !== "")
                                parts.push(dur);
                            return parts.join(" · ");
                        }
                        textStyle: Theme.typography.caption
                        color: Theme.color.labelSecondary
                        elide: Text.ElideRight
                    }
                }

                Row {
                    id: plTrackActions
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.spacing.s12
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.spacing.s8

                    IconButton {
                        visible: String(plTrackWrap.trackObj.artist ?? "").trim() !== ""
                        anchors.verticalCenter: parent.verticalCenter
                        width: 32
                        height: 32
                        iconSize: 15
                        iconName: "artist"
                        iconColor: Theme.color.labelSecondary
                        accessibleName: qsTr("Open Artist Page")
                        onClicked: {
                            page.onlineArtistSubTab = 0;
                            const aid = String(plTrackWrap.trackObj.artistId ?? "");
                            const aname = String(plTrackWrap.trackObj.artist ?? "").split("/")[0].trim();
                            if (aid !== "") {
                                PluginManager.openOnlineArtist({
                                    id: aid,
                                    name: aname,
                                    pluginId: plTrackRow.rowPluginId,
                                    source: String(plTrackWrap.trackObj.source ?? "")
                                });
                            } else {
                                PluginManager.openOnlineArtistByName(aname, plTrackRow.rowPluginId);
                            }
                        }
                    }

                    IconButton {
                        visible: plTrackRow.canCloudLike
                        anchors.verticalCenter: parent.verticalCenter
                        width: 32
                        height: 32
                        iconSize: 15
                        iconName: plTrackRow.cloudLiked ? "heartFilled" : "heart"
                        iconColor: plTrackRow.cloudLiked ? Theme.color.danger : Theme.color.labelSecondary
                        accessibleName: plTrackRow.cloudLiked ? qsTr("Unlike on Cloud") : qsTr("Like on Cloud")
                        onClicked: PluginManager.toggleCloudTrackLike(plTrackWrap.trackObj)
                    }

                    IconButton {
                        visible: plTrackRow.canCloudCollect
                        anchors.verticalCenter: parent.verticalCenter
                        width: 32
                        height: 32
                        iconSize: 15
                        iconName: "plus"
                        iconColor: Theme.color.labelSecondary
                        accessibleName: qsTr("Add to Cloud Playlist")
                        onClicked: page.openCloudCollectDialog(plTrackWrap.trackObj)
                    }

                    IconButton {
                        visible: PluginManager.activeCloudPlaylistEditable && plTrackRow.canCloudCollect
                        anchors.verticalCenter: parent.verticalCenter
                        width: 32
                        height: 32
                        iconSize: 14
                        iconName: "close"
                        iconColor: Theme.color.labelTertiary
                        accessibleName: qsTr("Remove from Cloud Playlist")
                        onClicked: page.pendingCloudRemoveTrack = plTrackWrap.trackObj
                    }

                    IconButton {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 32
                        height: 32
                        iconSize: 15
                        iconName: "download"
                        iconColor: plTrackRow.hasLocalFile ? Theme.color.accent : Theme.color.labelSecondary
                        enabled: plTrackRow.hasLocalFile || !PluginManager.onlineDownloading
                        accessibleName: plTrackRow.hasLocalFile ? qsTr("Already in Local Library") : qsTr("Download")
                        onClicked: {
                            if (plTrackRow.downloaded) {
                                PluginManager.openDownloadsDirectory();
                            } else if (!plTrackRow.hasLocalFile) {
                                PluginManager.downloadOnlineTrack(
                                    plTrackWrap.trackObj, AppSettings.networkProxyUrl);
                            }
                        }
                    }

                    IconButton {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 32
                        height: 32
                        iconSize: 15
                        iconName: "queue"
                        iconColor: Theme.color.labelSecondary
                        accessibleName: qsTr("Play Next")
                        onClicked: PluginManager.playNextOnlineTrack(plTrackWrap.trackObj)
                    }

                    Button {
                        anchors.verticalCenter: parent.verticalCenter
                        height: 32
                        variant: plTrackRow.playing ? "primary" : "secondary"
                        iconName: "play"
                        text: (plTrackRow.playing && PluginManager.onlineTrackResolving)
                            ? qsTr("Resolving…")
                            : (plTrackRow.playing ? qsTr("Playing") : qsTr("Play"))
                        onClicked: PluginManager.playOnlineTrackList(
                            PluginManager.accountPlaylistTracks, plTrackWrap.origIndex,
                            PlaybackController, LyricsModel, AppSettings.networkProxyUrl)
                    }
                }
            }
        }
    }

    // Floating quick-jump pill for 1,000+ track cloud playlists: appears automatically whenever
    // the currently playing song is scrolled out of view (or hidden by a filter).
    Rectangle {
        id: cloudLocateFab
        readonly property real rowStride: 58 + Theme.spacing.s8
        readonly property bool playingOffscreen: {
            if (!page.showingOpenCloudPlaylist || page.cloudPlayingRawIndex < 0)
                return false;
            const visIdx = page.cloudPlayingFilteredIndex;
            if (visIdx < 0)
                return true;
            if (visIdx < page.cloudPageStartIndex || visIdx >= page.cloudPageStartIndex + page.pagedCloudTrackEntries.length)
                return true;
            const localIdx = visIdx - page.cloudPageStartIndex;
            const topY = localIdx * rowStride;
            const botY = topY + 58;
            const viewTop = cloudPlaylistView.contentY;
            const viewBot = cloudPlaylistView.contentY + Math.max(0, cloudPlaylistView.height - page.bottomInset);
            return botY < viewTop + 8 || topY > viewBot - 8;
        }
        anchors.right: parent.right
        anchors.rightMargin: Theme.spacing.s24
        anchors.bottom: parent.bottom
        anchors.bottomMargin: page.bottomInset + Theme.spacing.s16
        z: 25
        height: 36
        width: cloudLocateRow.implicitWidth + 2 * Theme.spacing.s12
        radius: height / 2
        color: cloudLocateArea.pressed
            ? Theme.color.fillPressed
            : cloudLocateArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceRaised
        border.width: 1
        border.color: cloudLocateArea.containsMouse ? Theme.color.accent : Theme.color.glassEdge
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
            id: cloudLocateRow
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
                text: qsTr("Locate #%1").arg(page.cloudPlayingRawIndex + 1)
                textStyle: Theme.typography.captionStrong
                tabularNumbers: true
                color: Theme.color.labelPrimary
            }
        }

        MouseArea {
            id: cloudLocateArea
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: page.locateCurrentTrack()
        }
    }

    // ===================== ONLINE ARTIST DETAIL PAGE (艺人主页) =====================
    ListView {
        id: onlineArtistView
        anchors.fill: parent
        visible: page.showingOpenOnlineArtist
        clip: true
        interactive: false
        boundsBehavior: Flickable.StopAtBounds
        cacheBuffer: 420
        spacing: Theme.spacing.s8
        readonly property bool artistSearchActive: page.artistSongSearchText.trim() !== ""
        readonly property var displayedArtistTracks: artistSearchActive
            ? PluginManager.onlineArtistSearchResults
            : PluginManager.activeOnlineArtistTracks
        model: !page.showingOpenOnlineArtist
            ? []
            : (page.onlineArtistSubTab === 0
                ? onlineArtistView.displayedArtistTracks
                : page.onlineArtistSubTab === 1
                    ? PluginManager.activeOnlineArtistAlbums
                    : [])

        WheelScroller {
            flickable: onlineArtistView
        }

        header: Item {
            width: onlineArtistView.width
            height: artistHeaderCol.implicitHeight + Theme.spacing.s24 + Theme.spacing.s12

            Column {
                id: artistHeaderCol
                x: Theme.spacing.s32
                y: Theme.spacing.s24
                width: Math.min(onlineArtistView.width - 2 * Theme.spacing.s32, 1040)
                spacing: Theme.spacing.s12

                Item {
                    width: parent.width
                    height: 36

                    Row {
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s12

                        Button {
                            anchors.verticalCenter: parent.verticalCenter
                            height: 32
                            variant: "secondary"
                            iconName: "chevronLeft"
                            text: qsTr("Back")
                            onClicked: {
                                page.artistSongSearchText = "";
                                PluginManager.closeOnlineArtist();
                            }
                        }

                        Label {
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("Artist Page")
                            textStyle: Theme.typography.title2
                        }
                    }

                    Label {
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        text: String(PluginManager.activeOnlineArtist.source ?? "")
                        textStyle: Theme.typography.caption
                        color: Theme.color.labelSecondary
                    }
                }

                // Artist hero card (avatar, name, aliases, identities, counts, bio preview, Play All)
                Rectangle {
                    width: parent.width
                    height: Math.max(108, artistInfoCol.implicitHeight + 2 * Theme.spacing.s16)
                    radius: Theme.radius.r16
                    color: Theme.color.surfaceSunken

                    Artwork {
                        id: artistHeroAvatar
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        width: 78
                        height: 78
                        radius: 39
                        placeholderIcon: "artist"
                        source: String(PluginManager.activeOnlineArtist.avatarUrl ?? "")
                    }

                    Column {
                        id: artistInfoCol
                        anchors.left: artistHeroAvatar.right
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: artistHeroBtns.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s4

                        Label {
                            width: parent.width
                            text: {
                                const nm = String(PluginManager.activeOnlineArtist.name ?? "");
                                const al = String(PluginManager.activeOnlineArtist.alias ?? "");
                                return al !== "" ? (nm + " (" + al + ")") : nm;
                            }
                            textStyle: Theme.typography.title2
                            elide: Text.ElideRight
                        }

                        Label {
                            visible: String(PluginManager.activeOnlineArtist.identities ?? "").trim() !== ""
                            width: parent.width
                            text: String(PluginManager.activeOnlineArtist.identities ?? "")
                            textStyle: Theme.typography.captionStrong
                            color: Theme.color.accent
                            elide: Text.ElideRight
                        }

                        Label {
                            width: parent.width
                            text: {
                                if (PluginManager.onlineArtistLoading)
                                    return qsTr("Loading artist discography…");
                                const parts = [];
                                const sc = Number(PluginManager.activeOnlineArtist.songCount ?? 0);
                                const ac = Number(PluginManager.activeOnlineArtist.albumCount ?? 0);
                                const mc = Number(PluginManager.activeOnlineArtist.mvCount ?? 0);
                                const bd = String(PluginManager.activeOnlineArtist.birthday ?? "").trim();
                                if (sc > 0) parts.push(qsTr("%1 songs").arg(sc));
                                else if (PluginManager.activeOnlineArtistTracks.length > 0)
                                    parts.push(qsTr("%1 songs").arg(PluginManager.activeOnlineArtistTracks.length));
                                if (ac > 0) parts.push(qsTr("%1 albums").arg(ac));
                                else if (PluginManager.activeOnlineArtistAlbums.length > 0)
                                    parts.push(qsTr("%1 albums").arg(PluginManager.activeOnlineArtistAlbums.length));
                                if (mc > 0) parts.push(qsTr("%1 MVs").arg(mc));
                                if (bd !== "") parts.push(bd);
                                return parts.join(" · ");
                            }
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelSecondary
                            elide: Text.ElideRight
                        }

                        Label {
                            visible: String(PluginManager.activeOnlineArtist.bio ?? "").trim() !== ""
                            width: parent.width
                            wrapMode: Text.WordWrap
                            maximumLineCount: 2
                            elide: Text.ElideRight
                            text: String(PluginManager.activeOnlineArtist.bio ?? "")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelTertiary
                        }
                    }

                    Column {
                        id: artistHeroBtns
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s8

                        Button {
                            id: artistPlayAllBtn
                            height: 34
                            variant: "primary"
                            iconName: "play"
                            enabled: onlineArtistView.displayedArtistTracks.length > 0 && !PluginManager.onlineArtistLoading
                            text: qsTr("Play Songs")
                            onClicked: PluginManager.playOnlineTrackList(
                                onlineArtistView.displayedArtistTracks, 0,
                                PlaybackController, LyricsModel, AppSettings.networkProxyUrl)
                        }

                        Button {
                            visible: page.onlineArtistSubTab !== 2
                                && (String(PluginManager.activeOnlineArtist.bio ?? "").trim() !== ""
                                    || (PluginManager.activeOnlineArtist.basicInfo && PluginManager.activeOnlineArtist.basicInfo.length > 0))
                            width: artistPlayAllBtn.width
                            height: 28
                            variant: "secondary"
                            text: qsTr("Full Profile")
                            onClicked: page.onlineArtistSubTab = 2
                        }
                    }
                }

                // Sub-tabs (All Songs | Albums | About) + Sort chips (Hot / Latest)
                Flow {
                    width: parent.width
                    spacing: Theme.spacing.s8

                    Repeater {
                        model: [
                            {
                                idx: 0,
                                label: Number(PluginManager.activeOnlineArtist.songCount ?? 0) > PluginManager.activeOnlineArtistTracks.length
                                    ? qsTr("All Songs (%1 / %2)").arg(PluginManager.activeOnlineArtistTracks.length).arg(Number(PluginManager.activeOnlineArtist.songCount))
                                    : qsTr("All Songs (%1)").arg(PluginManager.activeOnlineArtistTracks.length)
                            },
                            {
                                idx: 1,
                                label: Number(PluginManager.activeOnlineArtist.albumCount ?? 0) > PluginManager.activeOnlineArtistAlbums.length
                                    ? qsTr("Albums (%1 / %2)").arg(PluginManager.activeOnlineArtistAlbums.length).arg(Number(PluginManager.activeOnlineArtist.albumCount))
                                    : qsTr("Albums (%1)").arg(PluginManager.activeOnlineArtistAlbums.length)
                            },
                            { idx: 2, label: qsTr("About Artist") }
                        ]
                        delegate: Rectangle {
                            id: artTabChip
                            required property var modelData
                            readonly property bool active: page.onlineArtistSubTab === Number(artTabChip.modelData.idx)
                            height: 30
                            width: artTabLbl.implicitWidth + 2 * Theme.spacing.s12
                            radius: height / 2
                            color: active ? Theme.color.fillSelected
                                : artTabArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceRaised
                            border.width: 1
                            border.color: active ? Theme.color.accent : Theme.color.separator

                            Label {
                                id: artTabLbl
                                anchors.centerIn: parent
                                text: String(artTabChip.modelData.label)
                                textStyle: artTabChip.active ? Theme.typography.captionStrong : Theme.typography.caption
                                color: artTabChip.active ? Theme.color.accent : Theme.color.labelSecondary
                            }
                            MouseArea {
                                id: artTabArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: page.onlineArtistSubTab = Number(artTabChip.modelData.idx)
                            }
                        }
                    }

                    // Sort order toggle (Hot vs Latest) when viewing All Songs without active search
                    Row {
                        visible: page.onlineArtistSubTab === 0 && !onlineArtistView.artistSearchActive
                        spacing: 6

                        Repeater {
                            model: [
                                { id: "hot", label: qsTr("Popular") },
                                { id: "time", label: qsTr("Latest") }
                            ]
                            delegate: Rectangle {
                                id: sortOrderChip
                                required property var modelData
                                readonly property bool active: PluginManager.onlineArtistSongsOrder === String(sortOrderChip.modelData.id)
                                height: 30
                                width: sortOrderLbl.implicitWidth + 20
                                radius: height / 2
                                color: active ? Theme.color.surfaceSunken
                                    : sortOrderArea.containsMouse ? Theme.color.fillHover : "transparent"
                                border.width: 1
                                border.color: active ? Theme.color.accent : Theme.color.separator

                                Label {
                                    id: sortOrderLbl
                                    anchors.centerIn: parent
                                    text: String(sortOrderChip.modelData.label)
                                    textStyle: sortOrderChip.active ? Theme.typography.captionStrong : Theme.typography.caption
                                    color: sortOrderChip.active ? Theme.color.accent : Theme.color.labelSecondary
                                }
                                MouseArea {
                                    id: sortOrderArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: PluginManager.setOnlineArtistSongsOrder(String(sortOrderChip.modelData.id))
                                }
                            }
                        }
                    }
                }

                // In-page search bar: search this artist's songs (instant local + remote catalog search)
                Rectangle {
                    visible: page.onlineArtistSubTab === 0 && !PluginManager.onlineArtistLoading
                    width: parent.width
                    height: 36
                    radius: Theme.radius.r8
                    color: Theme.color.surfaceRaised
                    border.width: 1
                    border.color: artistSongSearchInput.activeFocus ? Theme.color.accent : Theme.color.separator

                    TextInput {
                        id: artistSongSearchInput
                        anchors.fill: parent
                        anchors.leftMargin: Theme.spacing.s12
                        anchors.rightMargin: 36
                        verticalAlignment: TextInput.AlignVCenter
                        color: Theme.color.labelPrimary
                        selectionColor: Theme.color.fillSelected
                        selectedTextColor: Theme.color.labelPrimary
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.typography.callout.size
                        selectByMouse: true
                        clip: true
                        text: page.artistSongSearchText
                        onTextChanged: {
                            page.artistSongSearchText = text;
                            if (text.trim() === "") {
                                artistSongSearchDebounce.stop();
                                PluginManager.clearOnlineArtistSearch();
                            } else {
                                artistSongSearchDebounce.restart();
                            }
                        }
                        onAccepted: {
                            artistSongSearchDebounce.stop();
                            PluginManager.searchOnlineArtistSongs(text);
                        }

                        Label {
                            anchors.fill: parent
                            verticalAlignment: Text.AlignVCenter
                            visible: artistSongSearchInput.text.length === 0
                            text: qsTr("Search songs by %1…").arg(String(PluginManager.activeOnlineArtist.name ?? ""))
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelTertiary
                        }
                    }

                    IconButton {
                        visible: page.artistSongSearchText !== ""
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s4
                        anchors.verticalCenter: parent.verticalCenter
                        width: 24
                        height: 24
                        iconSize: 13
                        iconName: "close"
                        iconColor: Theme.color.labelSecondary
                        accessibleName: qsTr("Clear search")
                        onClicked: {
                            artistSongSearchDebounce.stop();
                            page.artistSongSearchText = "";
                            PluginManager.clearOnlineArtistSearch();
                        }
                    }
                }

                Label {
                    visible: page.onlineArtistSubTab === 0 && onlineArtistView.artistSearchActive
                    width: parent.width
                    text: PluginManager.onlineArtistSearchLoading
                        ? qsTr("Searching %1's catalog for \"%2\"… (%3 matches so far)")
                            .arg(String(PluginManager.activeOnlineArtist.name ?? ""))
                            .arg(page.artistSongSearchText.trim())
                            .arg(PluginManager.onlineArtistSearchResults.length)
                        : qsTr("Found %1 songs by %2 matching \"%3\"")
                            .arg(PluginManager.onlineArtistSearchResults.length)
                            .arg(String(PluginManager.activeOnlineArtist.name ?? ""))
                            .arg(page.artistSongSearchText.trim())
                    textStyle: Theme.typography.caption
                    color: Theme.color.labelSecondary
                }

                // Full Artist Profile view when sub-tab === 2 ("About Artist")
                Column {
                    visible: page.onlineArtistSubTab === 2
                    width: parent.width
                    spacing: Theme.spacing.s12

                    // Structured Basic Info cards (别名 / 身份 / 生日 / 国籍 / 风格 / 作品数等)
                    Flow {
                        visible: PluginManager.activeOnlineArtist.basicInfo && PluginManager.activeOnlineArtist.basicInfo.length > 0
                        width: parent.width
                        spacing: Theme.spacing.s8

                        Repeater {
                            model: PluginManager.activeOnlineArtist.basicInfo ?? []
                            delegate: Rectangle {
                                id: infoBadgeCard
                                required property var modelData
                                width: Math.min(artistHeaderCol.width, Math.max(150, infoBadgeCol.implicitWidth + 24))
                                height: infoBadgeCol.implicitHeight + 16
                                radius: Theme.radius.r10
                                color: Theme.color.surfaceSunken

                                Column {
                                    id: infoBadgeCol
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    anchors.leftMargin: 12
                                    anchors.rightMargin: 12
                                    spacing: 2

                                    Label {
                                        text: String(infoBadgeCard.modelData.key ?? "")
                                        textStyle: Theme.typography.micro
                                        color: Theme.color.labelTertiary
                                    }
                                    Label {
                                        width: parent.width
                                        wrapMode: Text.WordWrap
                                        text: String(infoBadgeCard.modelData.value ?? "")
                                        textStyle: Theme.typography.callout
                                        color: Theme.color.labelPrimary
                                    }
                                }
                            }
                        }
                    }

                    // Complete biography card
                    Rectangle {
                        visible: String(PluginManager.activeOnlineArtist.bio ?? "").trim() !== ""
                        width: parent.width
                        height: fullBioCol.implicitHeight + 2 * Theme.spacing.s16
                        radius: Theme.radius.r12
                        color: Theme.color.surfaceSunken

                        Column {
                            id: fullBioCol
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: Theme.spacing.s16
                            spacing: Theme.spacing.s8

                            Label {
                                text: qsTr("Biography")
                                textStyle: Theme.typography.headline
                            }
                            Label {
                                width: parent.width
                                wrapMode: Text.Wrap
                                text: String(PluginManager.activeOnlineArtist.bio ?? "")
                                textStyle: Theme.typography.callout
                                color: Theme.color.labelSecondary
                            }
                        }
                    }

                    // Detailed wiki/career sections (e.g. 演艺经历 / 获奖记录 / 早年经历)
                    Repeater {
                        model: PluginManager.activeOnlineArtist.introduction ?? []
                        delegate: Rectangle {
                            id: introSecCard
                            required property var modelData
                            width: parent.width
                            height: introSecCol.implicitHeight + 2 * Theme.spacing.s16
                            radius: Theme.radius.r12
                            color: Theme.color.surfaceSunken

                            Column {
                                id: introSecCol
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.margins: Theme.spacing.s16
                                spacing: Theme.spacing.s8

                                Label {
                                    text: String(introSecCard.modelData.title ?? "")
                                    textStyle: Theme.typography.headline
                                }
                                Label {
                                    width: parent.width
                                    wrapMode: Text.Wrap
                                    text: String(introSecCard.modelData.content ?? "")
                                    textStyle: Theme.typography.callout
                                    color: Theme.color.labelSecondary
                                }
                            }
                        }
                    }

                    Label {
                        visible: String(PluginManager.activeOnlineArtist.bio ?? "").trim() === ""
                            && !(PluginManager.activeOnlineArtist.basicInfo && PluginManager.activeOnlineArtist.basicInfo.length > 0)
                            && !(PluginManager.activeOnlineArtist.introduction && PluginManager.activeOnlineArtist.introduction.length > 0)
                        width: parent.width
                        text: qsTr("No additional biography details provided by this platform.")
                        textStyle: Theme.typography.callout
                        color: Theme.color.labelTertiary
                    }
                }

                Label {
                    visible: PluginManager.onlineArtistError !== ""
                    width: parent.width
                    wrapMode: Text.WordWrap
                    text: PluginManager.onlineArtistError
                    textStyle: Theme.typography.caption
                    color: "#F5C469"
                }
            }
        }

        footer: Item {
            width: onlineArtistView.width
            readonly property bool showSongsMore: page.onlineArtistSubTab === 0
                && !onlineArtistView.artistSearchActive
                && (PluginManager.onlineArtistSongsCanLoadMore || PluginManager.onlineArtistSongsLoadingMore)
            readonly property bool showAlbumsMore: page.onlineArtistSubTab === 1
                && (PluginManager.onlineArtistAlbumsCanLoadMore || PluginManager.onlineArtistAlbumsLoadingMore)
            height: ((showSongsMore || showAlbumsMore) ? 56 : 0) + page.bottomInset + Theme.spacing.s48

            Button {
                visible: parent.showSongsMore
                anchors.horizontalCenter: parent.horizontalCenter
                y: Theme.spacing.s12
                height: 36
                variant: "secondary"
                enabled: !PluginManager.onlineArtistSongsLoadingMore
                text: PluginManager.onlineArtistSongsLoadingMore
                    ? qsTr("Loading more songs…")
                    : (Number(PluginManager.activeOnlineArtist.songCount ?? 0) > PluginManager.activeOnlineArtistTracks.length
                        ? qsTr("Load More Songs (%1 / %2)")
                            .arg(PluginManager.activeOnlineArtistTracks.length)
                            .arg(Number(PluginManager.activeOnlineArtist.songCount))
                        : qsTr("Load More Songs"))
                onClicked: PluginManager.loadMoreOnlineArtistSongs()
            }

            Button {
                visible: parent.showAlbumsMore
                anchors.horizontalCenter: parent.horizontalCenter
                y: Theme.spacing.s12
                height: 36
                variant: "secondary"
                enabled: !PluginManager.onlineArtistAlbumsLoadingMore
                text: PluginManager.onlineArtistAlbumsLoadingMore
                    ? qsTr("Loading more albums…")
                    : qsTr("Load More Albums (%1 / %2)")
                        .arg(PluginManager.activeOnlineArtistAlbums.length)
                        .arg(Math.max(PluginManager.activeOnlineArtistAlbums.length, Number(PluginManager.activeOnlineArtist.albumCount ?? 0)))
                onClicked: PluginManager.loadMoreOnlineArtistAlbums()
            }
        }

        delegate: Item {
            id: artItemWrap
            required property var modelData
            required property int index
            width: onlineArtistView.width
            height: page.onlineArtistSubTab === 0 ? 58 : 68

            // Top Song Row (subTab === 0)
            Rectangle {
                id: artSongRow
                visible: page.onlineArtistSubTab === 0
                x: Theme.spacing.s32
                width: Math.min(onlineArtistView.width - 2 * Theme.spacing.s32, 1040)
                height: 58
                radius: Theme.radius.r12
                readonly property bool playing: page.isCloudTrackCurrentlyPlaying(artItemWrap.modelData)
                readonly property string rowPluginId: String(artItemWrap.modelData.pluginId ?? "")
                readonly property string rowTrackId: String(artItemWrap.modelData.id ?? "")
                readonly property bool downloaded: PluginManager.downloadedCatalogVersion >= 0
                    && PluginManager.isOnlineTrackDownloaded(
                        String(artItemWrap.modelData.title ?? ""), String(artItemWrap.modelData.artist ?? ""))
                readonly property bool hasLocalFile: String(artItemWrap.modelData.localPath ?? "") !== "" || downloaded
                readonly property bool canCloudLike: rowPluginId !== "" && rowTrackId !== ""
                    && PluginManager.pluginSupportsCloudLike(rowPluginId)
                readonly property bool canCloudCollect: rowPluginId !== "" && rowTrackId !== ""
                    && PluginManager.pluginSupportsCloudPlaylistEdit(rowPluginId)
                readonly property bool cloudLiked: canCloudLike && PluginManager.cloudLikesVersion >= 0
                    && PluginManager.isCloudTrackLiked(rowPluginId, rowTrackId)
                color: playing
                    ? Qt.rgba(Theme.color.accent.r, Theme.color.accent.g, Theme.color.accent.b, 0.14)
                    : artSongArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceSunken
                border.width: playing ? 1 : 0
                border.color: Qt.rgba(Theme.color.accent.r, Theme.color.accent.g, Theme.color.accent.b, 0.45)

                MouseArea {
                    id: artSongArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onDoubleClicked: PluginManager.playOnlineTrackList(
                        onlineArtistView.displayedArtistTracks, artItemWrap.index,
                        PlaybackController, LyricsModel, AppSettings.networkProxyUrl)
                }

                Label {
                    id: artRankLbl
                    anchors.left: parent.left
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.verticalCenter: parent.verticalCenter
                    width: 24
                    horizontalAlignment: Text.AlignHCenter
                    text: String(artItemWrap.index + 1)
                    textStyle: Theme.typography.caption
                    tabularNumbers: true
                    color: artSongRow.playing ? Theme.color.accent : Theme.color.labelTertiary
                }

                Artwork {
                    id: artSongCov
                    anchors.left: artRankLbl.right
                    anchors.leftMargin: Theme.spacing.s8
                    anchors.verticalCenter: parent.verticalCenter
                    width: 40
                    height: 40
                    radius: Theme.radius.r8
                    source: String(artItemWrap.modelData.coverUrl ?? "")
                }

                Column {
                    anchors.left: artSongCov.right
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.right: artSongActions.left
                    anchors.rightMargin: Theme.spacing.s12
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 2

                    Label {
                        width: parent.width
                        text: String(artItemWrap.modelData.title ?? "")
                        textStyle: Theme.typography.body
                        color: artSongRow.playing ? Theme.color.accent : Theme.color.labelPrimary
                        elide: Text.ElideRight
                    }

                    Label {
                        width: parent.width
                        text: {
                            const parts = [];
                            const al = String(artItemWrap.modelData.album ?? "");
                            if (al !== "") parts.push(al);
                            if (artSongRow.hasLocalFile) parts.push(qsTr("Local"));
                            const badge = String(artItemWrap.modelData.badge ?? "");
                            if (badge !== "") parts.push(badge);
                            const dur = page.formatNetDuration(Number(artItemWrap.modelData.duration ?? 0));
                            if (dur !== "") parts.push(dur);
                            return parts.join(" · ");
                        }
                        textStyle: Theme.typography.caption
                        color: Theme.color.labelSecondary
                        elide: Text.ElideRight
                    }
                }

                Row {
                    id: artSongActions
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.spacing.s12
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.spacing.s8

                    IconButton {
                        visible: artSongRow.canCloudLike
                        anchors.verticalCenter: parent.verticalCenter
                        width: 32
                        height: 32
                        iconSize: 15
                        iconName: artSongRow.cloudLiked ? "heartFilled" : "heart"
                        iconColor: artSongRow.cloudLiked ? Theme.color.danger : Theme.color.labelSecondary
                        accessibleName: artSongRow.cloudLiked ? qsTr("Unlike on Cloud") : qsTr("Like on Cloud")
                        onClicked: PluginManager.toggleCloudTrackLike(artItemWrap.modelData)
                    }

                    IconButton {
                        visible: artSongRow.canCloudCollect
                        anchors.verticalCenter: parent.verticalCenter
                        width: 32
                        height: 32
                        iconSize: 15
                        iconName: "plus"
                        iconColor: Theme.color.labelSecondary
                        accessibleName: qsTr("Add to Cloud Playlist")
                        onClicked: page.openCloudCollectDialog(artItemWrap.modelData)
                    }

                    IconButton {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 32
                        height: 32
                        iconSize: 15
                        iconName: "download"
                        iconColor: artSongRow.hasLocalFile ? Theme.color.accent : Theme.color.labelSecondary
                        enabled: artSongRow.hasLocalFile || !PluginManager.onlineDownloading
                        accessibleName: artSongRow.hasLocalFile ? qsTr("Already in Local Library") : qsTr("Download")
                        onClicked: {
                            if (artSongRow.downloaded) {
                                PluginManager.openDownloadsDirectory();
                            } else if (!artSongRow.hasLocalFile) {
                                PluginManager.downloadOnlineTrack(
                                    artItemWrap.modelData, AppSettings.networkProxyUrl);
                            }
                        }
                    }

                    IconButton {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 32
                        height: 32
                        iconSize: 15
                        iconName: "queue"
                        iconColor: Theme.color.labelSecondary
                        accessibleName: qsTr("Play Next")
                        onClicked: PluginManager.playNextOnlineTrack(artItemWrap.modelData)
                    }

                    Button {
                        anchors.verticalCenter: parent.verticalCenter
                        height: 32
                        variant: artSongRow.playing ? "primary" : "secondary"
                        iconName: "play"
                        text: (artSongRow.playing && PluginManager.onlineTrackResolving)
                            ? qsTr("Resolving…")
                            : (artSongRow.playing ? qsTr("Playing") : qsTr("Play"))
                        onClicked: PluginManager.playOnlineTrackList(
                            onlineArtistView.displayedArtistTracks, artItemWrap.index,
                            PlaybackController, LyricsModel, AppSettings.networkProxyUrl)
                    }
                }
            }

            // Artist Album Row (subTab === 1)
            Rectangle {
                id: artAlbRow
                visible: page.onlineArtistSubTab === 1
                x: Theme.spacing.s32
                width: Math.min(onlineArtistView.width - 2 * Theme.spacing.s32, 1040)
                height: 68
                radius: Theme.radius.r12
                color: artAlbArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceSunken

                MouseArea {
                    id: artAlbArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: PluginManager.openOnlineAlbum(artItemWrap.modelData)
                }

                Artwork {
                    id: artAlbCov
                    anchors.left: parent.left
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.verticalCenter: parent.verticalCenter
                    width: 48
                    height: 48
                    radius: Theme.radius.r8
                    placeholderIcon: "album"
                    source: String(artItemWrap.modelData.coverUrl ?? "")
                }

                Column {
                    anchors.left: artAlbCov.right
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.right: artAlbChev.left
                    anchors.rightMargin: Theme.spacing.s12
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 2

                    Label {
                        width: parent.width
                        text: String(artItemWrap.modelData.name ?? "")
                        textStyle: Theme.typography.body
                        elide: Text.ElideRight
                    }

                    Label {
                        width: parent.width
                        text: {
                            const parts = [];
                            const yr = String(artItemWrap.modelData.publishYear ?? "");
                            if (yr !== "") parts.push(yr);
                            const tc = Number(artItemWrap.modelData.trackCount ?? 0);
                            if (tc > 0) parts.push(qsTr("%1 tracks").arg(tc));
                            return parts.join(" · ");
                        }
                        textStyle: Theme.typography.caption
                        color: Theme.color.labelSecondary
                        elide: Text.ElideRight
                    }
                }

                Icon {
                    id: artAlbChev
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.spacing.s16
                    anchors.verticalCenter: parent.verticalCenter
                    name: "chevronRight"
                    size: 16
                    color: Theme.color.labelTertiary
                }
            }
        }
    }

    // ===================== ONLINE ALBUM DETAIL PAGE (专辑详情页) =====================
    ListView {
        id: onlineAlbumView
        anchors.fill: parent
        visible: page.showingOpenOnlineAlbum
        clip: true
        interactive: false
        boundsBehavior: Flickable.StopAtBounds
        cacheBuffer: 420
        spacing: Theme.spacing.s8
        model: page.showingOpenOnlineAlbum ? PluginManager.activeOnlineAlbumTracks : []

        WheelScroller {
            flickable: onlineAlbumView
        }

        header: Item {
            width: onlineAlbumView.width
            height: albumHeaderCol.implicitHeight + Theme.spacing.s24 + Theme.spacing.s12

            Column {
                id: albumHeaderCol
                x: Theme.spacing.s32
                y: Theme.spacing.s24
                width: Math.min(onlineAlbumView.width - 2 * Theme.spacing.s32, 1040)
                spacing: Theme.spacing.s12

                Item {
                    width: parent.width
                    height: 36

                    Row {
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s12

                        Button {
                            anchors.verticalCenter: parent.verticalCenter
                            height: 32
                            variant: "secondary"
                            iconName: "chevronLeft"
                            text: qsTr("Back")
                            onClicked: PluginManager.closeOnlineAlbum()
                        }

                        Label {
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("Album")
                            textStyle: Theme.typography.title2
                        }
                    }

                    Label {
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        text: String(PluginManager.activeOnlineAlbum.source ?? "")
                        textStyle: Theme.typography.caption
                        color: Theme.color.labelSecondary
                    }
                }

                Rectangle {
                    width: parent.width
                    height: Math.max(96, albumHeroCol.implicitHeight + 2 * Theme.spacing.s16)
                    radius: Theme.radius.r16
                    color: Theme.color.surfaceSunken

                    Artwork {
                        id: albumHeroCov
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        width: 72
                        height: 72
                        radius: Theme.radius.r12
                        placeholderIcon: "album"
                        source: String(PluginManager.activeOnlineAlbum.coverUrl ?? "")
                    }

                    Column {
                        id: albumHeroCol
                        anchors.left: albumHeroCov.right
                        anchors.leftMargin: Theme.spacing.s16
                        anchors.right: albumPlayAllBtn.left
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s4

                        Label {
                            width: parent.width
                            text: String(PluginManager.activeOnlineAlbum.name ?? "")
                            textStyle: Theme.typography.title2
                            elide: Text.ElideRight
                        }

                        Row {
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Label {
                                id: albumArtistLink
                                visible: String(PluginManager.activeOnlineAlbum.artist ?? "") !== ""
                                text: String(PluginManager.activeOnlineAlbum.artist ?? "")
                                textStyle: Theme.typography.captionStrong
                                color: albumArtistArea.containsMouse ? Theme.color.accent : Theme.color.labelPrimary

                                MouseArea {
                                    id: albumArtistArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        const aid = String(PluginManager.activeOnlineAlbum.artistId ?? "");
                                        const aname = String(PluginManager.activeOnlineAlbum.artist ?? "");
                                        const pid = String(PluginManager.activeOnlineAlbum.pluginId ?? "");
                                        PluginManager.closeOnlineAlbum();
                                        page.onlineArtistSubTab = 0;
                                        if (aid !== "") {
                                            PluginManager.openOnlineArtist({
                                                id: aid,
                                                name: aname,
                                                pluginId: pid,
                                                source: String(PluginManager.activeOnlineAlbum.source ?? "")
                                            });
                                        } else {
                                            PluginManager.openOnlineArtistByName(aname, pid);
                                        }
                                    }
                                }
                            }

                            Label {
                                text: {
                                    if (PluginManager.onlineAlbumLoading)
                                        return qsTr("Loading album tracks…");
                                    const parts = [];
                                    const yr = String(PluginManager.activeOnlineAlbum.publishYear ?? "");
                                    if (yr !== "") parts.push(yr);
                                    const tc = PluginManager.activeOnlineAlbumTracks.length;
                                    if (tc > 0) parts.push(qsTr("%1 tracks").arg(tc));
                                    return parts.join(" · ");
                                }
                                textStyle: Theme.typography.caption
                                color: Theme.color.labelSecondary
                            }
                        }

                        Label {
                            visible: String(PluginManager.activeOnlineAlbum.description ?? "").trim() !== ""
                            width: parent.width
                            wrapMode: Text.WordWrap
                            maximumLineCount: 2
                            elide: Text.ElideRight
                            text: String(PluginManager.activeOnlineAlbum.description ?? "")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelTertiary
                        }
                    }

                    Button {
                        id: albumPlayAllBtn
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing.s16
                        anchors.verticalCenter: parent.verticalCenter
                        height: 34
                        variant: "primary"
                        iconName: "play"
                        enabled: PluginManager.activeOnlineAlbumTracks.length > 0 && !PluginManager.onlineAlbumLoading
                        text: qsTr("Play All")
                        onClicked: PluginManager.playOnlineTrackList(
                            PluginManager.activeOnlineAlbumTracks, 0,
                            PlaybackController, LyricsModel, AppSettings.networkProxyUrl)
                    }
                }

                Label {
                    visible: PluginManager.onlineAlbumError !== ""
                    width: parent.width
                    wrapMode: Text.WordWrap
                    text: PluginManager.onlineAlbumError
                    textStyle: Theme.typography.caption
                    color: "#F5C469"
                }
            }
        }

        footer: Item {
            width: 1
            height: page.bottomInset + Theme.spacing.s48
        }

        delegate: Item {
            id: albTrackWrap
            required property var modelData
            required property int index
            width: onlineAlbumView.width
            height: 58

            Rectangle {
                id: albTrackRow
                x: Theme.spacing.s32
                width: Math.min(onlineAlbumView.width - 2 * Theme.spacing.s32, 1040)
                height: 58
                radius: Theme.radius.r12
                readonly property bool playing: page.isCloudTrackCurrentlyPlaying(albTrackWrap.modelData)
                readonly property string rowPluginId: String(albTrackWrap.modelData.pluginId ?? "")
                readonly property string rowTrackId: String(albTrackWrap.modelData.id ?? "")
                readonly property bool downloaded: PluginManager.downloadedCatalogVersion >= 0
                    && PluginManager.isOnlineTrackDownloaded(
                        String(albTrackWrap.modelData.title ?? ""), String(albTrackWrap.modelData.artist ?? ""))
                readonly property bool hasLocalFile: String(albTrackWrap.modelData.localPath ?? "") !== "" || downloaded
                readonly property bool canCloudLike: rowPluginId !== "" && rowTrackId !== ""
                    && PluginManager.pluginSupportsCloudLike(rowPluginId)
                readonly property bool canCloudCollect: rowPluginId !== "" && rowTrackId !== ""
                    && PluginManager.pluginSupportsCloudPlaylistEdit(rowPluginId)
                readonly property bool cloudLiked: canCloudLike && PluginManager.cloudLikesVersion >= 0
                    && PluginManager.isCloudTrackLiked(rowPluginId, rowTrackId)
                color: playing
                    ? Qt.rgba(Theme.color.accent.r, Theme.color.accent.g, Theme.color.accent.b, 0.14)
                    : albTrackArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceSunken
                border.width: playing ? 1 : 0
                border.color: Qt.rgba(Theme.color.accent.r, Theme.color.accent.g, Theme.color.accent.b, 0.45)

                MouseArea {
                    id: albTrackArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onDoubleClicked: PluginManager.playOnlineTrackList(
                        PluginManager.activeOnlineAlbumTracks, albTrackWrap.index,
                        PlaybackController, LyricsModel, AppSettings.networkProxyUrl)
                }

                Label {
                    id: albTrackNo
                    anchors.left: parent.left
                    anchors.leftMargin: Theme.spacing.s16
                    anchors.verticalCenter: parent.verticalCenter
                    width: 24
                    horizontalAlignment: Text.AlignHCenter
                    text: (albTrackWrap.index + 1 < 10 ? "0" : "") + (albTrackWrap.index + 1)
                    textStyle: Theme.typography.caption
                    tabularNumbers: true
                    color: albTrackRow.playing ? Theme.color.accent : Theme.color.labelTertiary
                }

                Column {
                    anchors.left: albTrackNo.right
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.right: albTrackActions.left
                    anchors.rightMargin: Theme.spacing.s12
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 2

                    Label {
                        width: parent.width
                        text: String(albTrackWrap.modelData.title ?? "")
                        textStyle: Theme.typography.body
                        color: albTrackRow.playing ? Theme.color.accent : Theme.color.labelPrimary
                        elide: Text.ElideRight
                    }

                    Label {
                        width: parent.width
                        text: {
                            const parts = [];
                            const ar = String(albTrackWrap.modelData.artist ?? "");
                            if (ar !== "") parts.push(ar);
                            if (albTrackRow.hasLocalFile) parts.push(qsTr("Local"));
                            const badge = String(albTrackWrap.modelData.badge ?? "");
                            if (badge !== "") parts.push(badge);
                            const dur = page.formatNetDuration(Number(albTrackWrap.modelData.duration ?? 0));
                            if (dur !== "") parts.push(dur);
                            return parts.join(" · ");
                        }
                        textStyle: Theme.typography.caption
                        color: Theme.color.labelSecondary
                        elide: Text.ElideRight
                    }
                }

                Row {
                    id: albTrackActions
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.spacing.s12
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.spacing.s8

                    IconButton {
                        visible: albTrackRow.canCloudLike
                        anchors.verticalCenter: parent.verticalCenter
                        width: 32
                        height: 32
                        iconSize: 15
                        iconName: albTrackRow.cloudLiked ? "heartFilled" : "heart"
                        iconColor: albTrackRow.cloudLiked ? Theme.color.danger : Theme.color.labelSecondary
                        accessibleName: albTrackRow.cloudLiked ? qsTr("Unlike on Cloud") : qsTr("Like on Cloud")
                        onClicked: PluginManager.toggleCloudTrackLike(albTrackWrap.modelData)
                    }

                    IconButton {
                        visible: albTrackRow.canCloudCollect
                        anchors.verticalCenter: parent.verticalCenter
                        width: 32
                        height: 32
                        iconSize: 15
                        iconName: "plus"
                        iconColor: Theme.color.labelSecondary
                        accessibleName: qsTr("Add to Cloud Playlist")
                        onClicked: page.openCloudCollectDialog(albTrackWrap.modelData)
                    }

                    IconButton {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 32
                        height: 32
                        iconSize: 15
                        iconName: "download"
                        iconColor: albTrackRow.hasLocalFile ? Theme.color.accent : Theme.color.labelSecondary
                        enabled: albTrackRow.hasLocalFile || !PluginManager.onlineDownloading
                        accessibleName: albTrackRow.hasLocalFile ? qsTr("Already in Local Library") : qsTr("Download")
                        onClicked: {
                            if (albTrackRow.downloaded) {
                                PluginManager.openDownloadsDirectory();
                            } else if (!albTrackRow.hasLocalFile) {
                                PluginManager.downloadOnlineTrack(
                                    albTrackWrap.modelData, AppSettings.networkProxyUrl);
                            }
                        }
                    }

                    IconButton {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 32
                        height: 32
                        iconSize: 15
                        iconName: "queue"
                        iconColor: Theme.color.labelSecondary
                        accessibleName: qsTr("Play Next")
                        onClicked: PluginManager.playNextOnlineTrack(albTrackWrap.modelData)
                    }

                    Button {
                        anchors.verticalCenter: parent.verticalCenter
                        height: 32
                        variant: albTrackRow.playing ? "primary" : "secondary"
                        iconName: "play"
                        text: (albTrackRow.playing && PluginManager.onlineTrackResolving)
                            ? qsTr("Resolving…")
                            : (albTrackRow.playing ? qsTr("Playing") : qsTr("Play"))
                        onClicked: PluginManager.playOnlineTrackList(
                            PluginManager.activeOnlineAlbumTracks, albTrackWrap.index,
                            PlaybackController, LyricsModel, AppSettings.networkProxyUrl)
                    }
                }
            }
        }
    }

    // Cloud Playlist Picker Modal ("Collect to Cloud Playlist")
    Rectangle {
        id: cloudCollectModal
        visible: page.cloudCollectTrack !== null
        anchors.fill: parent
        z: 60
        color: Qt.rgba(0, 0, 0, 0.48)

        readonly property string targetPluginId: page.cloudCollectTrack
            ? String(page.cloudCollectTrack.pluginId ?? "") : ""
        readonly property var targetPlaylists: {
            void PluginManager.accountPlaylists;
            return targetPluginId !== "" ? PluginManager.editableAccountPlaylists(targetPluginId) : [];
        }

        MouseArea {
            anchors.fill: parent
            onClicked: page.cloudCollectTrack = null
        }

        Rectangle {
            anchors.centerIn: parent
            width: Math.min(440, parent.width - 48)
            height: Math.min(500, parent.height - 96)
            radius: Theme.radius.r16
            color: Theme.color.surfaceRaised
            border.width: 1
            border.color: Theme.color.separator

            MouseArea { anchors.fill: parent }

            Column {
                anchors.fill: parent
                anchors.margins: Theme.spacing.s16
                spacing: Theme.spacing.s12

                Item {
                    width: parent.width
                    height: 30

                    Label {
                        anchors.left: parent.left
                        anchors.right: collectCloseBtn.left
                        anchors.rightMargin: Theme.spacing.s8
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Add to Cloud Playlist")
                        textStyle: Theme.typography.headline
                        elide: Text.ElideRight
                    }

                    IconButton {
                        id: collectCloseBtn
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        width: 28
                        height: 28
                        iconSize: 14
                        iconName: "close"
                        iconColor: Theme.color.labelSecondary
                        accessibleName: qsTr("Close")
                        onClicked: page.cloudCollectTrack = null
                    }
                }

                Label {
                    width: parent.width
                    visible: page.cloudCollectTrack !== null
                    text: page.cloudCollectTrack
                        ? (String(page.cloudCollectTrack.title ?? "")
                           + (String(page.cloudCollectTrack.artist ?? "") !== ""
                              ? (" — " + String(page.cloudCollectTrack.artist ?? "")) : ""))
                        : ""
                    textStyle: Theme.typography.caption
                    color: Theme.color.labelSecondary
                    elide: Text.ElideRight
                }

                Label {
                    width: parent.width
                    visible: PluginManager.accountPlaylistsLoading
                    text: qsTr("Loading your cloud playlists…")
                    textStyle: Theme.typography.caption
                    color: Theme.color.labelTertiary
                }

                Label {
                    width: parent.width
                    visible: !PluginManager.accountPlaylistsLoading && cloudCollectModal.targetPlaylists.length === 0
                    wrapMode: Text.WordWrap
                    text: qsTr("No editable cloud playlists found. Make sure your account Cookie is configured and click Refresh.")
                    textStyle: Theme.typography.caption
                    color: Theme.color.labelTertiary
                }

                Flickable {
                    id: collectPlFlick
                    width: parent.width
                    height: Math.max(80, parent.height - 96)
                    contentWidth: width
                    contentHeight: collectPlCol.implicitHeight
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds

                    WheelScroller { flickable: collectPlFlick }

                    Column {
                        id: collectPlCol
                        width: parent.width
                        spacing: Theme.spacing.s8

                        Repeater {
                            model: cloudCollectModal.targetPlaylists

                            delegate: Rectangle {
                                id: collectPlRow
                                required property var modelData
                                width: parent.width
                                height: 50
                                radius: Theme.radius.r10
                                color: collectPlArea.containsMouse ? Theme.color.fillHover : Theme.color.surfaceSunken

                                Artwork {
                                    id: collectPlCov
                                    anchors.left: parent.left
                                    anchors.leftMargin: Theme.spacing.s8
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 34
                                    height: 34
                                    radius: Theme.radius.r6
                                    source: String(collectPlRow.modelData.coverUrl ?? "")
                                }

                                Column {
                                    anchors.left: collectPlCov.right
                                    anchors.leftMargin: Theme.spacing.s12
                                    anchors.right: collectPlFavIcon.visible ? collectPlFavIcon.left : parent.right
                                    anchors.rightMargin: Theme.spacing.s12
                                    anchors.verticalCenter: parent.verticalCenter
                                    spacing: 1

                                    Label {
                                        width: parent.width
                                        text: String(collectPlRow.modelData.name ?? "")
                                        textStyle: Theme.typography.body
                                        elide: Text.ElideRight
                                    }

                                    Label {
                                        width: parent.width
                                        text: qsTr("%1 tracks").arg(Number(collectPlRow.modelData.trackCount ?? 0))
                                        textStyle: Theme.typography.micro
                                        color: Theme.color.labelTertiary
                                    }
                                }

                                Icon {
                                    id: collectPlFavIcon
                                    visible: Boolean(collectPlRow.modelData.isFavorite)
                                    anchors.right: parent.right
                                    anchors.rightMargin: Theme.spacing.s12
                                    anchors.verticalCenter: parent.verticalCenter
                                    name: "heartFilled"
                                    size: 14
                                    color: Theme.color.danger
                                }

                                MouseArea {
                                    id: collectPlArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        const trk = page.cloudCollectTrack;
                                        page.cloudCollectTrack = null;
                                        if (trk) {
                                            PluginManager.addTrackToCloudPlaylist(trk, collectPlRow.modelData);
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

    // Confirmation dialog before removing a track from a cloud playlist (keeps scroll position & page)
    Item {
        id: cloudRemoveConfirmOverlay
        anchors.fill: parent
        z: 45
        visible: page.pendingCloudRemoveTrack !== null

        Rectangle {
            anchors.fill: parent
            color: Qt.rgba(0, 0, 0, 0.52)

            MouseArea {
                anchors.fill: parent
                onClicked: page.pendingCloudRemoveTrack = null
            }
        }

        Rectangle {
            anchors.centerIn: parent
            width: Math.min(parent.width - 48, 396)
            height: rmConfirmCol.implicitHeight + 2 * Theme.spacing.s20
            radius: Theme.radius.r16
            color: Theme.color.surfaceRaised
            border.width: 1
            border.color: Theme.color.glassEdge

            MouseArea {
                anchors.fill: parent
            }

            Column {
                id: rmConfirmCol
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: Theme.spacing.s20
                spacing: Theme.spacing.s12

                Label {
                    width: parent.width
                    text: qsTr("Remove from Cloud Playlist?")
                    textStyle: Theme.typography.headline
                }

                Label {
                    width: parent.width
                    wrapMode: Text.WordWrap
                    text: page.pendingCloudRemoveTrack !== null
                        ? qsTr("Remove \"%1\" from \"%2\"?")
                            .arg(String(page.pendingCloudRemoveTrack.title ?? ""))
                            .arg(PluginManager.activeCloudPlaylistName)
                        : ""
                    textStyle: Theme.typography.callout
                    color: Theme.color.labelSecondary
                }

                Item {
                    width: parent.width
                    height: 34

                    Row {
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacing.s8

                        Button {
                            height: 32
                            variant: "secondary"
                            text: qsTr("Cancel")
                            onClicked: page.pendingCloudRemoveTrack = null
                        }

                        Button {
                            height: 32
                            variant: "primary"
                            text: qsTr("Remove")
                            onClicked: {
                                const trk = page.pendingCloudRemoveTrack;
                                page.pendingCloudRemoveTrack = null;
                                if (trk) {
                                    page.pendingRemoveScrollY = cloudPlaylistView.contentY;
                                    PluginManager.removeTrackFromCloudPlaylist(
                                        trk, PluginManager.activeCloudPlaylistId);
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
