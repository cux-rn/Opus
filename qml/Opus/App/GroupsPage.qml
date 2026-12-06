// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import Opus.Design

/// Albums or Artists: a grid of covers (DESIGN_SYSTEM §8.3). A click opens the group's songs on
/// the same page, with a back button; the sidebar search narrows the grid.
Item {
    id: page

    /// "album" or "artist".
    required property string kind
    /// Space kept free at the bottom for the floating player bar.
    property real bottomInset: 0
    /// The page is on screen: only then is the grid built.
    property bool active: false
    readonly property bool detailOpen: LibraryModel.scopeKind === page.kind

    signal goToGroupRequested(string kind, string path)
    signal fileInfoRequested(string path, string title, string artist, string album, string source, string mapper, real bpm)

    LibraryGroups {
        id: groups
        library: LibraryModel
        kind: page.kind
        active: page.active
        Component.onCompleted: {
            if (page.kind === "folder")
                groups.sortBy = "count";
        }
    }

    Connections {
        target: UserLibrary
        function onLovedChanged() {
            if (groups.lovedOnly)
                groups.refresh();
        }
    }

    Spring {
        id: detailSpring
        spec: Motion.smooth
        target: page.detailOpen ? 1.0 : 0.0
    }

    Item {
        id: gridStage
        anchors.fill: parent
        opacity: page.detailOpen ? 0.0 : 1.0
        visible: opacity > 0.01
        enabled: !page.detailOpen
        transformOrigin: Item.Center
        scale: Motion.reduceMotion ? 1.0 : (1.0 - detailSpring.value * 0.025)

        Behavior on opacity {
            NumberAnimation {
                duration: Motion.reduceMotion ? 0 : Motion.durationMedium
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Motion.easeStandard
            }
        }

        Column {
            id: header
            x: Theme.spacing.s32
            y: Theme.spacing.s24
            width: page.width - 2 * Theme.spacing.s32
            spacing: Theme.spacing.s4

            Item {
                width: parent.width
                height: Math.max(pageTitleLbl.implicitHeight, groupActionsRow.implicitHeight)

                Label {
                    id: pageTitleLbl
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    text: page.kind === "album" ? qsTr("Albums")
                        : page.kind === "folder" ? qsTr("Folders") : qsTr("Artists")
                    textStyle: Theme.typography.largeTitle
                }

                Row {
                    id: groupActionsRow
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.spacing.s8

                    Button {
                        visible: groups.count > 0
                        variant: "secondary"
                        iconName: "shuffle"
                        text: page.kind === "album" ? qsTr("Random Album")
                            : page.kind === "folder" ? qsTr("Random Folder") : qsTr("Random Artist")
                        onClicked: {
                            const k = groups.randomGroupKey();
                            if (k !== "")
                                PlaybackController.playGroup(LibraryModel, page.kind, k);
                        }
                    }

                    Button {
                        visible: page.kind === "album" || page.kind === "artist"
                        variant: groups.lovedOnly ? "primary" : "secondary"
                        iconName: groups.lovedOnly ? "heartFilled" : "heart"
                        text: qsTr("Loved")
                        onClicked: groups.lovedOnly = !groups.lovedOnly
                    }

                    SegmentedControl {
                        visible: groups.count > 1 || groups.sortBy !== "name"
                        anchors.verticalCenter: parent.verticalCenter
                        segmentWidth: 84
                        options: [qsTr("A–Z"), qsTr("Most Songs")]
                        currentIndex: groups.sortBy === "count" ? 1 : 0
                        onActivated: index => groups.sortBy = index === 1 ? "count" : "name"
                    }
                }
            }
            Label {
                text: page.kind === "album" ? qsTr("%n albums", "", groups.count)
                    : page.kind === "folder" ? qsTr("%n folders", "", groups.count)
                    : qsTr("%n artists", "", groups.count)
                textStyle: Theme.typography.callout
                tabularNumbers: true
                color: Theme.color.labelSecondary
            }
        }

        GridView {
            id: grid

            // 160-220 px covers (DESIGN_SYSTEM §8.3), 24 px apart. Each cell is a cover plus the gap
            // after it; the last column's gap falls into the page's right margin (8 + 24 = 32).
            readonly property int columns: Math.max(2, Math.floor(width / (200 + Theme.spacing.s24)))
            readonly property real tileWidth: width / columns - Theme.spacing.s24

            anchors.top: header.bottom
            anchors.topMargin: Theme.spacing.s24
            anchors.left: parent.left
            anchors.leftMargin: Theme.spacing.s32
            anchors.right: parent.right
            anchors.rightMargin: Theme.spacing.s8
            anchors.bottom: parent.bottom
            bottomMargin: page.bottomInset
            clip: true
            interactive: false
            cellWidth: tileWidth + Theme.spacing.s24
            cellHeight: tileWidth + 2 * Theme.typography.headline.lineHeight + Theme.spacing.s8 + Theme.spacing.s32
            model: page.active ? groups : null
            currentIndex: -1
            activeFocusOnTab: true
            reuseItems: true

            Keys.onLeftPressed: if (count > 0) currentIndex = Math.max(0, currentIndex <= 0 ? 0 : currentIndex - 1)
            Keys.onRightPressed: if (count > 0) currentIndex = Math.min(count - 1, currentIndex < 0 ? 0 : currentIndex + 1)
            Keys.onUpPressed: if (count > 0) currentIndex = Math.max(0, currentIndex < 0 ? 0 : currentIndex - columns)
            Keys.onDownPressed: if (count > 0) currentIndex = Math.min(count - 1, currentIndex < 0 ? 0 : currentIndex + columns)
            Keys.onReturnPressed: {
                if (currentIndex >= 0 && currentIndex < groups.count) {
                    const idx = groups.index(currentIndex, 0);
                    const k = groups.data(idx, 257); // KeyRole
                    const n = groups.data(idx, 258); // NameRole
                    if (k)
                        LibraryModel.setScope(page.kind, k, n || "");
                }
            }
            Keys.onEnterPressed: {
                if (currentIndex >= 0 && currentIndex < groups.count) {
                    const idx = groups.index(currentIndex, 0);
                    const k = groups.data(idx, 257); // KeyRole
                    const n = groups.data(idx, 258); // NameRole
                    if (k)
                        LibraryModel.setScope(page.kind, k, n || "");
                }
            }

            delegate: GridTile {
                id: tile

                // `artwork` is GridTile's own property: the role fills it directly.
                required artwork
                required property int index
                required property string key
                required property string name
                required property string nameFont
                required property string albumArtist
                required property string albumArtistFont
                required property int songCount

                width: grid.tileWidth
                title: tile.name
                titleFont: tile.nameFont
                subtitle: page.kind === "album" ? tile.albumArtist
                    : page.kind === "folder" ? qsTr("%n songs", "", tile.songCount)
                    : qsTr("%n songs", "", tile.songCount)
                subtitleFont: page.kind === "album" ? tile.albumArtistFont : ""
                round: page.kind === "artist"
                showPlayButton: true
                selected: grid.activeFocus && grid.currentIndex === tile.index
                onClicked: {
                    grid.currentIndex = tile.index;
                    LibraryModel.setScope(page.kind, tile.key, tile.name);
                }
                onPlayClicked: PlaybackController.playGroup(LibraryModel, page.kind, tile.key)
            }

            WheelScroller {
                flickable: grid
            }
        }

        Label {
            anchors.centerIn: grid
            visible: page.active && groups.count === 0
            width: Math.min(grid.width, 420)
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            elide: Text.ElideNone
            text: LibraryModel.filter.trim() !== "" ? qsTr("Nothing matches “%1”").arg(LibraryModel.filter.trim())
                : page.kind === "album" ? qsTr("No albums yet. Songs with an album tag show up here; osu! and Malody songs usually have none.")
                : page.kind === "folder" ? qsTr("No folders yet")
                : qsTr("No artists yet")
            textStyle: Theme.typography.body
            color: Theme.color.labelSecondary
        }
    }

    function locateCurrentTrack(): bool {
        return page.detailOpen ? detailPage.locateCurrentTrack() : false;
    }

    SongsPage {
        id: detailPage
        anchors.fill: parent
        opacity: page.detailOpen ? 1.0 : 0.0
        visible: opacity > 0.01
        enabled: page.detailOpen
        listActive: page.detailOpen
        bottomInset: page.bottomInset
        title: LibraryModel.scopeName
        titleFont: Fonts.familyFor(LibraryModel.scopeName)
        showBack: true
        transform: Translate { y: Motion.reduceMotion ? 0 : (1.0 - detailSpring.value) * Theme.spacing.s16 }
        onBack: LibraryModel.clearScope()
        onGoToGroupRequested: (kind, path) => page.goToGroupRequested(kind, path)
        onFileInfoRequested: (path, title, artist, album, source, mapper, bpm) =>
            page.fileInfoRequested(path, title, artist, album, source, mapper, bpm)

        Behavior on opacity {
            NumberAnimation {
                duration: Motion.reduceMotion ? 0 : Motion.durationMedium
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Motion.easeStandard
            }
        }
    }
}
