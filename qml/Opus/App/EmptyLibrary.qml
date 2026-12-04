// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import Opus.Design

/// First-run state of the library: explains what Opus does with your files and offers the two
/// ways in. Kept calm and specific; no spinner, no wizard.
Item {
    id: page

    /// Space kept free at the bottom for the floating player bar.
    property real bottomInset: 0
    /// Set when "Find osu! and Malody Songs" looked and found nothing.
    property bool notFound: false

    Column {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.verticalCenter: parent.verticalCenter
        anchors.verticalCenterOffset: -page.bottomInset / 2
        width: Math.min(page.width - 2 * Theme.spacing.s48, 460)
        spacing: Theme.spacing.s16

        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            width: 72
            height: 72
            radius: width / 2
            color: Theme.color.fillSelected

            Icon {
                anchors.centerIn: parent
                name: "songs"
                size: 34
                color: Theme.color.accent
            }
        }

        Label {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            text: LibraryModel.scanning ? qsTr("Looking for songs…") : qsTr("Your library is empty")
            textStyle: Theme.typography.title1
        }

        Label {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            elide: Text.ElideNone
            text: qsTr("Add a music folder, or let Opus find your osu! and Malody songs. Opus only reads your files. It never moves, renames or changes them.")
            textStyle: Theme.typography.body
            color: Theme.color.labelSecondary
        }

        Row {
            anchors.horizontalCenter: parent.horizontalCenter
            topPadding: Theme.spacing.s8
            spacing: Theme.spacing.s12

            Button {
                variant: "primary"
                iconName: "plus"
                text: qsTr("Add Music Folder…")
                onClicked: {
                    folderPicker.active = false; // a fresh dialog each time; it opens itself
                    folderPicker.active = true;
                }
            }
            Button {
                variant: "secondary"
                iconName: "osu"
                text: qsTr("Find osu! and Malody Songs")
                onClicked: page.notFound = LibraryModel.findRhythmGameFolders() === 0
            }
        }

        Label {
            width: parent.width
            visible: page.notFound
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            elide: Text.ElideNone
            text: qsTr("No osu! or Malody folder in the usual places. Use Add Music Folder… and pick your Songs folder.")
            textStyle: Theme.typography.callout
            color: Theme.color.labelSecondary
        }
    }

    Loader {
        id: folderPicker
        active: false
        source: "FolderPicker.qml" // by name: the dialogs plugin loads on first use, not at startup
    }
}
