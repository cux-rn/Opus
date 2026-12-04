// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Dialogs

/// Lazy-loaded native Save File dialog for exporting the Opus Library Audio Quality Audit
/// as Markdown (.md) or CSV (.csv). Loaded by name via Loader.setSource() so QtQuick.Dialogs
/// never impacts cold startup time.
FileDialog {
    id: dialog

    /// "markdown" or "csv".
    property string exportFormat: "markdown"

    signal finished(bool ok, string exportFormat)

    fileMode: FileDialog.SaveFile
    title: dialog.exportFormat === "csv"
        ? qsTr("Export Library Audit Report (CSV)")
        : qsTr("Export Library Audit Report (Markdown)")
    nameFilters: dialog.exportFormat === "csv"
        ? [qsTr("CSV Spreadsheet (*.csv)")]
        : [qsTr("Markdown Report (*.md)")]
    defaultSuffix: dialog.exportFormat === "csv" ? "csv" : "md"

    onAccepted: {
        const ok = LibraryModel.exportHealthReport(dialog.selectedFile, dialog.exportFormat);
        dialog.finished(ok, dialog.exportFormat);
    }

    Component.onCompleted: open()
}
