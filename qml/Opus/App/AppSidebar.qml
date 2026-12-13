// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import Opus.Design

/// Library navigation (DESIGN_SYSTEM §8.2): Library, user Playlists, read-only osu! Collections,
/// and bottom utility links.
Rectangle {
    id: sidebar

    property bool galleryOpen: false
    property bool fullScreen: false
    /// Narrow-window icon rail mode (DESIGN_SYSTEM §8.1 breakpoint < 960 px).
    property bool compact: false
    /// "songs", "recent", "loved", "albums", "artists", "playlist", "osuCollection", or "settings".
    property string current: "songs"
    /// Active playlist id or osu! collection name when `current` is "playlist" or "osuCollection".
    property string activeCollectionKey: ""
    property string activeCollectionName: ""
    property bool creatingPlaylist: false

    signal galleryToggled()
    signal fullScreenToggled()
    signal pageSelected()
    signal importPlaylistRequested()
    signal commandPaletteRequested()
    signal savedViewActivated(var view)

    function focusSearch() {
        search.forceActiveFocus(Qt.ShortcutFocusReason);
    }

    function setSearchText(value: string) {
        search.text = value;
    }

    function select(name: string) {
        sidebar.activeCollectionKey = "";
        sidebar.activeCollectionName = "";
        sidebar.current = name;
        sidebar.pageSelected();
    }

    function selectSavedView(id: string, name: string) {
        sidebar.activeCollectionKey = id;
        sidebar.activeCollectionName = name;
        sidebar.current = "savedView";
        sidebar.pageSelected();
    }

    function selectPlaylist(id: string, name: string) {
        sidebar.activeCollectionKey = id;
        sidebar.activeCollectionName = name;
        sidebar.current = "playlist";
        sidebar.pageSelected();
    }

    function selectOsuCollection(name: string) {
        sidebar.activeCollectionKey = name;
        sidebar.activeCollectionName = name;
        sidebar.current = "osuCollection";
        sidebar.pageSelected();
    }

    function commitNewPlaylist() {
        const name = newPlaylistInput.text.trim();
        sidebar.creatingPlaylist = false;
        newPlaylistInput.text = "";
        if (name === "")
            return;
        const id = UserLibrary.createPlaylist(name);
        if (id !== "")
            sidebar.selectPlaylist(id, name);
    }

    color: Theme.color.surfaceSidebar

    Flickable {
        id: navFlick
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: bottomActions.top
        anchors.margins: Theme.spacing.s12
        anchors.bottomMargin: Theme.spacing.s4
        contentWidth: width
        contentHeight: column.implicitHeight + Theme.spacing.s12
        clip: true
        interactive: false
        boundsBehavior: Flickable.StopAtBounds

        WheelScroller {
            flickable: navFlick
        }

        Column {
            id: column
            width: navFlick.width
            spacing: Theme.spacing.s2

            Row {
                leftPadding: sidebar.compact ? Math.round((parent.width - 24) / 2) : Theme.spacing.s8
                bottomPadding: Theme.spacing.s12
                spacing: Theme.spacing.s8

                BrandMark {
                    anchors.verticalCenter: parent.verticalCenter
                    size: 24
                }
                Label {
                    visible: !sidebar.compact
                    anchors.verticalCenter: parent.verticalCenter
                    text: "opus." // the wordmark: never translated, always set in Inter
                    content: true
                    textStyle: Theme.typography.title2
                }
            }

            SearchField {
                id: search
                visible: !sidebar.compact
                width: parent.width
                placeholder: qsTr("Search songs, artists, mappers")
                onTextChanged: LibraryModel.filter = text
            }

            SidebarItem {
                visible: sidebar.compact
                compact: true
                width: parent.width
                iconName: "search"
                title: qsTr("Search & Commands")
                onClicked: sidebar.commandPaletteRequested()
            }

            Label {
                visible: !sidebar.compact
                leftPadding: Theme.spacing.s12
                topPadding: Theme.spacing.s16
                bottomPadding: Theme.spacing.s4
                text: qsTr("Library")
                textStyle: Theme.typography.captionStrong
                color: Theme.color.labelSecondary
            }

            SidebarItem {
                width: parent.width
                compact: sidebar.compact
                iconName: "recent"
                title: qsTr("Recently Added")
                selected: sidebar.current === "recent" && !sidebar.galleryOpen
                onClicked: sidebar.select("recent")
            }
            SidebarItem {
                width: parent.width
                compact: sidebar.compact
                iconName: "songs"
                title: qsTr("Songs")
                selected: sidebar.current === "songs" && !sidebar.galleryOpen
                onClicked: sidebar.select("songs")
            }
            SidebarItem {
                width: parent.width
                compact: sidebar.compact
                iconName: "album"
                title: qsTr("Albums")
                selected: sidebar.current === "albums" && !sidebar.galleryOpen
                onClicked: sidebar.select("albums")
            }
            SidebarItem {
                width: parent.width
                compact: sidebar.compact
                iconName: "artist"
                title: qsTr("Artists")
                selected: sidebar.current === "artists" && !sidebar.galleryOpen
                onClicked: sidebar.select("artists")
            }
            SidebarItem {
                width: parent.width
                compact: sidebar.compact
                iconName: "folder"
                title: qsTr("Folders")
                selected: sidebar.current === "folders" && !sidebar.galleryOpen
                onClicked: sidebar.select("folders")
            }
            SidebarItem {
                width: parent.width
                compact: sidebar.compact
                iconName: "globe"
                title: qsTr("Radio")
                selected: sidebar.current === "radio" && !sidebar.galleryOpen
                onClicked: sidebar.select("radio")
            }
            SidebarItem {
                visible: PluginManager.hasOnlineTrackPlugins || PluginManager.hasAccountPlaylistPlugins
                width: parent.width
                compact: sidebar.compact
                iconName: "playlist"
                title: qsTr("Online & Cloud")
                badge: PluginManager.accountPlaylists.length > 0 ? PluginManager.accountPlaylists.length : 0
                selected: sidebar.current === "online" && !sidebar.galleryOpen
                onClicked: sidebar.select("online")
            }
            SidebarItem {
                width: parent.width
                compact: sidebar.compact
                iconName: "heart"
                title: qsTr("Loved")
                badge: UserLibrary.lovedCount
                selected: sidebar.current === "loved" && !sidebar.galleryOpen
                onClicked: sidebar.select("loved")
            }
            SidebarItem {
                width: parent.width
                compact: sidebar.compact
                iconName: "recent"
                title: qsTr("History")
                selected: sidebar.current === "history" && !sidebar.galleryOpen
                onClicked: sidebar.select("history")
            }
            SidebarItem {
                width: parent.width
                compact: sidebar.compact
                iconName: "smart"
                title: qsTr("Most Played")
                selected: sidebar.current === "mostPlayed" && !sidebar.galleryOpen
                onClicked: sidebar.select("mostPlayed")
            }

            // User Saved Smart Views section (appears once the user saves a filtered view)
            Label {
                visible: !sidebar.compact && UserLibrary.savedViews.length > 0
                leftPadding: Theme.spacing.s12
                topPadding: Theme.spacing.s16
                bottomPadding: Theme.spacing.s4
                text: qsTr("Smart Views")
                textStyle: Theme.typography.captionStrong
                color: Theme.color.labelSecondary
            }

            Repeater {
                model: sidebar.compact ? [] : UserLibrary.savedViews

                delegate: SidebarItem {
                    required property var modelData

                    width: column.width
                    iconName: "smart"
                    title: modelData.name
                    selected: sidebar.current === "savedView" && sidebar.activeCollectionKey === modelData.id && !sidebar.galleryOpen
                    onClicked: sidebar.savedViewActivated(modelData)
                }
            }

            // User Playlists section
            Item {
                visible: !sidebar.compact
                width: parent.width
                height: 36

                Label {
                    anchors.left: parent.left
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: Theme.spacing.s4
                    text: qsTr("Playlists")
                    textStyle: Theme.typography.captionStrong
                    color: Theme.color.labelSecondary
                }

                Row {
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    spacing: Theme.spacing.s2

                    IconButton {
                        width: 24
                        height: 24
                        iconSize: 13
                        iconName: "folder"
                        iconColor: Theme.color.labelSecondary
                        accessibleName: qsTr("Import Playlist (.m3u8)")
                        onClicked: sidebar.importPlaylistRequested()
                    }
                    IconButton {
                        width: 24
                        height: 24
                        iconSize: 14
                        iconName: "plus"
                        iconColor: Theme.color.labelSecondary
                        accessibleName: qsTr("New Playlist")
                        onClicked: {
                            sidebar.creatingPlaylist = true;
                            newPlaylistInput.forceActiveFocus(Qt.MouseFocusReason);
                        }
                    }
                }
            }

            // Inline new-playlist input (smooth height + opacity reveal, no modal dialog interruption)
            Rectangle {
                id: newPlaylistBox
                readonly property bool shown: !sidebar.compact && sidebar.creatingPlaylist
                width: parent.width
                height: shown ? 32 : 0
                opacity: shown ? 1.0 : 0.0
                visible: height > 0.5
                clip: true
                radius: Theme.radius.r8
                color: Theme.color.surfaceSunken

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

                TextInput {
                    id: newPlaylistInput
                    anchors.fill: parent
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.rightMargin: Theme.spacing.s12
                    verticalAlignment: TextInput.AlignVCenter
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.typography.callout.size
                    color: Theme.color.labelPrimary
                    selectionColor: Theme.color.fillSelected
                    clip: true
                    onAccepted: sidebar.commitNewPlaylist()
                    Keys.onEscapePressed: {
                        sidebar.creatingPlaylist = false;
                        text = "";
                    }

                    Label {
                        anchors.fill: parent
                        verticalAlignment: Text.AlignVCenter
                        visible: newPlaylistInput.text === ""
                        text: qsTr("Playlist name…")
                        textStyle: Theme.typography.callout
                        color: Theme.color.labelTertiary
                    }
                }
            }

            Repeater {
                model: sidebar.compact ? [] : UserLibrary.playlists

                delegate: SidebarItem {
                    required property var modelData

                    width: column.width
                    iconName: "playlist"
                    title: modelData.name
                    badge: modelData.count
                    selected: sidebar.current === "playlist" && sidebar.activeCollectionKey === modelData.id && !sidebar.galleryOpen
                    onClicked: sidebar.selectPlaylist(modelData.id, modelData.name)
                }
            }

            // Read-only osu! Collections mirror (appears when collection.db matches songs)
            Label {
                visible: !sidebar.compact && LibraryModel.osuCollections.length > 0
                leftPadding: Theme.spacing.s12
                topPadding: Theme.spacing.s16
                bottomPadding: Theme.spacing.s4
                text: qsTr("osu! Collections")
                textStyle: Theme.typography.captionStrong
                color: Theme.color.labelSecondary
            }

            Repeater {
                model: sidebar.compact ? [] : LibraryModel.osuCollections

                delegate: SidebarItem {
                    required property var modelData

                    width: column.width
                    iconName: "lock"
                    title: modelData.name
                    badge: modelData.count
                    selected: sidebar.current === "osuCollection" && sidebar.activeCollectionKey === modelData.name && !sidebar.galleryOpen
                    onClicked: sidebar.selectOsuCollection(modelData.name)
                }
            }
        }
    }

    Column {
        id: bottomActions
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: Theme.spacing.s12
        spacing: Theme.spacing.s2

        // A newer Opus is out (UpdateChecker): opens its release page; Settings → About can skip it.
        SidebarItem {
            width: parent.width
            visible: UpdateChecker.showNotice
            compact: sidebar.compact
            iconName: "download"
            title: qsTr("Update to %1").arg(UpdateChecker.latestVersion)
            selected: true
            onClicked: Qt.openUrlExternally(UpdateChecker.releaseUrl)
        }
        SidebarItem {
            width: parent.width
            compact: sidebar.compact
            iconName: sidebar.fullScreen ? "exitFullscreen" : "fullscreen"
            title: sidebar.fullScreen ? qsTr("Exit Full Screen") : qsTr("Full Screen")
            selected: sidebar.fullScreen
            onClicked: sidebar.fullScreenToggled()
        }
        SidebarItem {
            width: parent.width
            compact: sidebar.compact
            iconName: "smart"
            title: qsTr("Design Gallery")
            selected: sidebar.galleryOpen
            onClicked: sidebar.galleryToggled()
        }
        SidebarItem {
            width: parent.width
            compact: sidebar.compact
            iconName: "settings"
            title: qsTr("Settings")
            selected: sidebar.current === "settings" && !sidebar.galleryOpen
            onClicked: sidebar.select("settings")
        }
    }
}
