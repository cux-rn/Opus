// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Dialogs

/// Lazy-loaded native file dialog for exporting and restoring Opus user data JSON backups
/// or portable settings.ini snapshots.
/// Loaded by name via Loader.setSource() so QtQuick.Dialogs is never initialized at startup.
FileDialog {
    id: dialog

    /// "export", "import", "exportSettings", or "importSettings".
    property string mode: "export"

    signal finished(bool ok, string mode)

    readonly property bool isSettings: dialog.mode === "exportSettings" || dialog.mode === "importSettings"
    readonly property bool isExport: dialog.mode === "export" || dialog.mode === "exportSettings"

    fileMode: dialog.isExport ? FileDialog.SaveFile : FileDialog.OpenFile
    title: dialog.mode === "exportSettings"
        ? qsTr("Export Opus Settings Snapshot")
        : dialog.mode === "importSettings"
            ? qsTr("Import Opus Settings Snapshot")
            : dialog.mode === "export"
                ? qsTr("Export Opus User Data Backup")
                : qsTr("Restore Opus User Data Backup")
    nameFilters: dialog.isSettings ? [qsTr("Opus Settings (*.ini)")] : [qsTr("Opus Backup (*.json)")]
    defaultSuffix: dialog.isSettings ? "ini" : "json"

    onAccepted: {
        let ok = false;
        if (dialog.mode === "exportSettings")
            ok = AppSettings.exportSettingsIni(dialog.selectedFile);
        else if (dialog.mode === "importSettings")
            ok = AppSettings.importSettingsIni(dialog.selectedFile);
        else if (dialog.mode === "export")
            ok = UserLibrary.exportBackupJson(dialog.selectedFile);
        else
            ok = UserLibrary.importBackupJson(dialog.selectedFile);
        dialog.finished(ok, dialog.mode);
    }

    Component.onCompleted: open()
}
