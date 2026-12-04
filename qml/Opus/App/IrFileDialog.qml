// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Dialogs

/// Lazy-loaded native file dialog for choosing a headphone / room Impulse Response audio file.
/// Loaded by name via Loader.setSource() so QtQuick.Dialogs is never initialized at startup.
FileDialog {
    id: dialog

    fileMode: FileDialog.OpenFile
    title: qsTr("Select Impulse Response (.wav / .flac)")
    nameFilters: [qsTr("Impulse Response Audio (*.wav *.flac *.aiff *.aif *.ogg)")]

    onAccepted: {
        PlaybackController.setConvolverIrUrl(dialog.selectedFile);
    }

    Component.onCompleted: open()
}
