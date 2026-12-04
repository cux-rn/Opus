// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Dialogs

/// Lazy-loaded native Save File dialog for exporting the user's timestamped listening history
/// archive as an RFC 4180 UTF-8 CSV spreadsheet. Loaded via Loader.setSource() on click so
/// QtQuick.Dialogs never impacts cold startup time.
FileDialog {
    id: dialog

    signal finished(bool ok)

    fileMode: FileDialog.SaveFile
    title: qsTr("Export Listening History (CSV)")
    nameFilters: [qsTr("CSV Spreadsheet (*.csv)")]
    defaultSuffix: "csv"

    onAccepted: {
        const ok = UserLibrary.exportListeningHistoryCsv(dialog.selectedFile, LibraryModel.visibleTrackMetadata());
        dialog.finished(ok);
    }

    Component.onCompleted: open()
}
