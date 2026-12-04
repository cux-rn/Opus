// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Dialogs

/// Lazy-loaded native file dialog for picking a read-only local background image.
/// Loaded by name via Loader.setSource() so QtQuick.Dialogs is never initialized at startup.
FileDialog {
    id: dialog

    fileMode: FileDialog.OpenFile
    title: qsTr("Select Background Image")
    nameFilters: [qsTr("Images (*.png *.jpg *.jpeg *.webp *.bmp)")]

    onAccepted: {
        AppSettings.setCustomBackdropUrl(dialog.selectedFile);
    }

    Component.onCompleted: open()
}
