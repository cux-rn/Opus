// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Dialogs

/// The native folder dialog for adding a library folder. Its own file, loaded on first use, so
/// that the dialogs plugin is not loaded at startup.
FolderDialog {
    title: qsTr("Choose a music folder, or an osu! or Malody songs folder")
    onAccepted: LibraryModel.addFolder(selectedFolder)
    Component.onCompleted: open()
}
