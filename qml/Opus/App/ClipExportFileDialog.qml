// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Dialogs

/// Lazy-loaded native Save File dialog for exporting the current track (or A-B loop range)
/// through Opus's 64-bit DSP chain as a lossless 24-bit WAV file.
FileDialog {
    id: dialog

    fileMode: FileDialog.SaveFile
    title: qsTr("Export Processed 24-bit WAV")
    nameFilters: [qsTr("24-bit Lossless WAV (*.wav)")]
    defaultSuffix: "wav"

    onAccepted: PlaybackController.exportCurrentClipToWav(dialog.selectedFile)

    Component.onCompleted: open()
}
