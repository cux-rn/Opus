// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Dialogs
import Opus.Design

/// Lazy-loaded native file dialog for importing or exporting a custom Opus JSON theme.
/// Loaded via Loader.setSource() so QtQuick.Dialogs is never initialized at startup.
FileDialog {
    id: dialog

    property bool saveMode: false

    fileMode: saveMode ? FileDialog.SaveFile : FileDialog.OpenFile
    title: saveMode ? qsTr("Export Custom Theme") : qsTr("Import Custom Theme")
    nameFilters: [qsTr("Opus Theme (*.json)")]
    defaultSuffix: "json"

    onAccepted: {
        if (dialog.saveMode) {
            AppSettings.exportCustomThemeJson(dialog.selectedFile, {
                accent: Theme.color.accent,
                bgWindow: Theme.color.bgWindow,
                surfaceSidebar: Theme.color.surfaceSidebar,
                surfaceContent: Theme.color.surfaceContent
            });
        } else {
            AppSettings.importCustomThemeJson(dialog.selectedFile);
        }
    }

    Component.onCompleted: open()
}
