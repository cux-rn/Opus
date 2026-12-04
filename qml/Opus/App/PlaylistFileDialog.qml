// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Dialogs

/// Lazy-loaded native file dialog for importing/exporting .m3u / .m3u8 playlists and explicitly
/// exporting Opus playlists to osu! stable's collection.db (with mandatory automatic backup).
/// Loaded by name via Loader.setSource() so QtQuick.Dialogs is never initialized at startup.
FileDialog {
    id: dialog

    /// "import", "export", "exportOsu", or "importThirdParty".
    property string mode: "import"
    property string playlistId: ""
    property string playlistName: ""

    signal osuExportCompleted(var result)
    signal thirdPartyImportCompleted(var result)
    signal playlistImportCompleted(var result)

    fileMode: (dialog.mode === "import" || dialog.mode === "importThirdParty") ? FileDialog.OpenFile : FileDialog.SaveFile
    title: dialog.mode === "export"
        ? qsTr("Export Playlist (.m3u8 / .xspf)")
        : dialog.mode === "exportOsu"
        ? qsTr("Export Playlist to osu! collection.db (auto-backup)")
        : dialog.mode === "importThirdParty"
        ? qsTr("Import from Apple Music / iTunes XML, XSPF, PLS or M3U")
        : qsTr("Import Playlist (.m3u / .m3u8 / .xspf / .pls / .kgl / .txt)")
    nameFilters: dialog.mode === "export"
        ? [qsTr("M3U8 Playlists (*.m3u8)"), qsTr("XSPF XML Playlists (*.xspf)")]
        : dialog.mode === "exportOsu"
        ? [qsTr("osu! Collections (collection.db)"), qsTr("All Files (*)")]
        : dialog.mode === "importThirdParty"
        ? [qsTr("Player Libraries & Playlists (*.xml *.xspf *.pls *.m3u *.m3u8)"), qsTr("All Files (*)")]
        : [qsTr("Playlists (*.m3u *.m3u8 *.xspf *.pls *.kgl *.txt)"), qsTr("All Files (*)")]
    defaultSuffix: dialog.mode === "exportOsu" ? "db" : "m3u8"

    onAccepted: {
        if (dialog.mode === "export") {
            const lowerOut = dialog.selectedFile.toString().toLowerCase();
            if (lowerOut.endsWith(".xspf"))
                UserLibrary.exportPlaylistXspf(dialog.playlistId, dialog.selectedFile, LibraryModel.visibleTrackMetadata());
            else
                UserLibrary.exportPlaylistM3u8(dialog.playlistId, dialog.selectedFile, LibraryModel.visibleTrackMetadata());
        } else if (dialog.mode === "exportOsu") {
            const tracks = UserLibrary.playlistTracks(dialog.playlistId);
            const result = LibraryModel.exportPlaylistToOsuCollectionDb(dialog.playlistName, tracks, dialog.selectedFile);
            dialog.osuExportCompleted(result);
        } else if (dialog.mode === "importThirdParty") {
            dialog.thirdPartyImportCompleted(UserLibrary.importThirdPartyLibrary(dialog.selectedFile));
        } else {
            dialog.playlistImportCompleted(PluginManager.importPlaylistFile(dialog.selectedFile));
        }
    }

    Component.onCompleted: open()
}
