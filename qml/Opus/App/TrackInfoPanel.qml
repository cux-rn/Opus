// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import Opus.Design

/// Floating frosted-glass File Info inspector (PRODUCT §3.5): codec, bit depth, sample rate,
/// bitrate, file size, ReplayGain tags, rhythm-game chart metadata, play count, and raw tags.
Item {
    id: panel

    required property Item backdrop
    property bool open: false
    property bool editing: false
    property string tagWriteStatus: ""
    property var pluginMetaResults: []
    property string pluginMetaStatus: ""
    property int tapBpmCount: 0
    property bool specsCopied: false
    readonly property var info: PlaybackController.inspectedFile

    Timer {
        id: specsCopiedReset
        interval: 1600
        onTriggered: panel.specsCopied = false
    }

    function copySpecsSummary(): void {
        const i = panel.info;
        if (!i || !i.rawPath)
            return;
        const lines = [];
        const title = String(i.title ?? "");
        const artist = String(i.artist ?? "");
        if (title !== "")
            lines.push(artist !== "" ? (title + " — " + artist) : title);
        if (String(i.album ?? "") !== "")
            lines.push("Album: " + String(i.album));
        const fmtParts = [];
        if (String(i.codec ?? "") !== "")
            fmtParts.push(String(i.codec).toUpperCase());
        if (Number(i.bitsPerSample ?? 0) > 0)
            fmtParts.push(Number(i.bitsPerSample) + "-bit");
        if (Number(i.sampleRate ?? 0) > 0)
            fmtParts.push((Number(i.sampleRate) / 1000.0).toFixed(1) + " kHz");
        if (Number(i.bitrateKbps ?? 0) > 0)
            fmtParts.push(Number(i.bitrateKbps) + " kbps");
        if (Number(i.fileSize ?? 0) > 0)
            fmtParts.push(panel.formatSize(Number(i.fileSize)));
        if (Number(i.duration ?? 0) > 0)
            fmtParts.push(panel.formatDuration(Number(i.duration)));
        if (fmtParts.length > 0)
            lines.push("Audio: " + fmtParts.join(" · "));
        if (Number(i.bpm ?? 0) > 0.5)
            lines.push("BPM: " + Math.round(Number(i.bpm)) + (String(i.mapper ?? "") !== "" ? (" · Mapper: " + String(i.mapper)) : ""));
        if (i.metricsReady) {
            const mParts = [];
            if (i.integratedLufs !== undefined)
                mParts.push(Number(i.integratedLufs).toFixed(1) + " LUFS");
            if (i.truePeakDb !== undefined)
                mParts.push(Number(i.truePeakDb).toFixed(1) + " dBTP");
            if (Number(i.drScore ?? 0) > 0)
                mParts.push("DR" + Number(i.drScore));
            if (mParts.length > 0)
                lines.push("Measured: " + mParts.join(" · "));
        }
        lines.push("Path: " + String(i.rawPath));
        AppSettings.copyToClipboard(lines.join("\n"));
        panel.specsCopied = true;
        specsCopiedReset.restart();
    }
    readonly property var currentTags: UserLibrary.revision >= 0
        ? UserLibrary.trackTags(String(panel.info.rawPath ?? "")) : []
    readonly property var currentOverride: UserLibrary.revision >= 0
        ? UserLibrary.trackMetaOverride(String(panel.info.rawPath ?? ""))
        : ({ hasOverride: false, title: "", artist: "", album: "", bpm: 0 })
    readonly property string customCoverPath: UserLibrary.revision >= 0 && String(info.rawPath ?? "") !== ""
        ? UserLibrary.customArtworkPath(String(info.rawPath ?? ""))
        : ""
    readonly property var cachedArtistInfo: UserLibrary.revision >= 0 && String(info.artist ?? "").trim() !== ""
        ? UserLibrary.artistInfo(String(info.artist ?? "").trim())
        : ({})

    visible: sheet.opacity > 0.005 || slide.value < 0.995
    focus: open
    Keys.onEscapePressed: {
        if (panel.editing)
            panel.editing = false;
        else
            panel.open = false;
    }

    onOpenChanged: {
        if (!open) {
            editing = false;
            tagWriteStatus = "";
            pluginMetaResults = [];
            pluginMetaStatus = "";
            MusicBrainzClient.clear();
            OnlineEnrichmentClient.clearMetadata();
            OnlineEnrichmentClient.clearArtist();
        }
    }

    onEditingChanged: {
        panel.tapBpmCount = 0;
        PlaybackController.resetTapTempo();
        if (!editing) {
            pluginMetaResults = [];
            pluginMetaStatus = "";
            MusicBrainzClient.clear();
            OnlineEnrichmentClient.clearMetadata();
        } else {
            tagWriteStatus = "";
            pluginMetaResults = [];
            pluginMetaStatus = "";
        }
    }

    function beginEditing(): void {
        editTitleField.text = String(panel.info.title ?? "");
        editArtistField.text = String(panel.info.artist ?? "");
        editAlbumField.text = String(panel.info.album ?? "");
        const b = Number(panel.info.bpm ?? 0);
        editBpmField.text = b > 0 ? String(Math.round(b * 100) / 100) : "";
        panel.editing = true;
    }

    function saveEditing(): void {
        const path = String(panel.info.rawPath ?? "");
        if (path === "")
            return;
        const t = editTitleField.text.trim();
        const a = editArtistField.text.trim();
        const al = editAlbumField.text.trim();
        const bpmNum = Number(editBpmField.text.trim());
        const bpm = Number.isFinite(bpmNum) && bpmNum > 0 ? bpmNum : 0;
        UserLibrary.setTrackMetaOverride(path, t, a, al, bpm);
        const eff = LibraryModel.entryMetadata(path);
        PlaybackController.updateInspectedMetadata(
            path,
            eff.title !== undefined ? String(eff.title) : (t !== "" ? t : String(panel.info.title ?? "")),
            eff.artist !== undefined ? String(eff.artist) : (a !== "" ? a : String(panel.info.artist ?? "")),
            eff.album !== undefined ? String(eff.album) : al,
            eff.bpm !== undefined ? Number(eff.bpm) : bpm);
        panel.editing = false;
    }

    function resetEditing(): void {
        const path = String(panel.info.rawPath ?? "");
        if (path === "")
            return;
        UserLibrary.clearTrackMetaOverride(path);
        const eff = LibraryModel.entryMetadata(path);
        if (eff.title !== undefined) {
            PlaybackController.updateInspectedMetadata(
                path,
                String(eff.title ?? ""),
                String(eff.artist ?? ""),
                String(eff.album ?? ""),
                Number(eff.bpm ?? 0));
        }
        panel.editing = false;
    }

    function writeTagsDirectlyToFile(): void {
        const path = String(panel.info.rawPath ?? "");
        if (path === "")
            return;
        const t = editTitleField.text.trim();
        const a = editArtistField.text.trim();
        const al = editAlbumField.text.trim();
        const bpmNum = Number(editBpmField.text.trim());
        const bpm = Number.isFinite(bpmNum) && bpmNum > 0 ? bpmNum : 0;
        const res = PlaybackController.writeTagsToFile(path, t, a, al, bpm);
        if (res.ok) {
            UserLibrary.setTrackMetaOverride(path, t, a, al, bpm);
            PlaybackController.updateInspectedMetadata(path, t, a, al, bpm);
            panel.tagWriteStatus = qsTr("Tags written losslessly (backup: %1)").arg(String(res.backupFile ?? ""));
        } else {
            panel.tagWriteStatus = String(res.error ?? qsTr("Could not write tags to file."));
        }
    }

    function formatSize(bytes: real): string {
        if (!bytes || bytes <= 0)
            return "—";
        if (bytes >= 1024 * 1024)
            return (bytes / (1024 * 1024)).toFixed(2) + " MB";
        return Math.round(bytes / 1024) + " KB";
    }

    function formatDuration(seconds: real): string {
        if (!seconds || seconds <= 0)
            return "—";
        const s = Math.floor(seconds);
        const m = Math.floor(s / 60);
        const r = s % 60;
        return m + ":" + (r < 10 ? "0" : "") + r;
    }

    function formatFormatLine(): string {
        const parts = [];
        const codec = String(info.codec ?? "");
        const isDsd = codec.startsWith("DSD");
        if (codec !== "")
            parts.push(codec);
        if (isDsd) {
            parts.push("1 bit");
            if (info.sampleRate && info.sampleRate > 0) {
                const mhz = ((Number(info.sampleRate) * 8.0) / 1000000.0).toFixed(2);
                const pcmKhz = (Number(info.sampleRate) / 1000.0).toFixed(1);
                parts.push(mhz + " MHz (" + pcmKhz + " kHz PCM)");
            }
        } else {
            if (info.bitsPerSample && info.bitsPerSample > 0)
                parts.push(info.bitsPerSample + " bit");
            if (info.sampleRate && info.sampleRate > 0)
                parts.push((info.sampleRate / 1000.0).toFixed(1) + " kHz");
        }
        if (info.channels && info.channels > 0)
            parts.push(info.channels === 2 ? qsTr("Stereo") : info.channels === 1 ? qsTr("Mono") : info.channels + " ch");
        if (!isDsd && info.bitRate && info.bitRate > 0)
            parts.push(Math.round(info.bitRate / 1000) + " kbps");
        return parts.length > 0 ? parts.join(" · ") : "—";
    }

    function formatReplayGain(): string {
        const parts = [];
        if (info.rgTrackGain !== undefined) {
            const g = Number(info.rgTrackGain);
            parts.push(qsTr("Track %1%2 dB").arg(g >= 0 ? "+" : "").arg(g.toFixed(2)));
        }
        if (info.rgAlbumGain !== undefined) {
            const g = Number(info.rgAlbumGain);
            parts.push(qsTr("Album %1%2 dB").arg(g >= 0 ? "+" : "").arg(g.toFixed(2)));
        }
        if (info.rgTrackPeak !== undefined)
            parts.push(qsTr("Peak %1").arg(Number(info.rgTrackPeak).toFixed(3)));
        return parts.length > 0 ? parts.join(" · ") : qsTr("None");
    }

    function formatMeasuredLoudness(): string {
        if (PlaybackController.analyzingInspectedLoudness)
            return qsTr("Analyzing…");
        if (info.r128Lufs === undefined)
            return qsTr("Not analyzed");
        const lufs = Number(info.r128Lufs).toFixed(1);
        const g = Number(info.r128GainDb ?? 0);
        const pk = Number(info.r128Peak ?? 0).toFixed(3);
        return qsTr("%1 LUFS · %2%3 dB · Peak %4")
            .arg(lufs)
            .arg(g >= 0 ? "+" : "")
            .arg(g.toFixed(2))
            .arg(pk);
    }

    function formatAudioQuality(): string {
        if (PlaybackController.analyzingInspectedLoudness)
            return qsTr("Analyzing…");
        if (info.truePeakDbtp === undefined)
            return qsTr("Not analyzed");
        const drScore = Number(info.dynamicRangeScore ?? 0);
        const drDb = Number(info.dynamicRangeDb ?? 0).toFixed(1);
        const tp = Number(info.truePeakDbtp).toFixed(2);
        const clips = Number(info.clippedSamples ?? 0);
        const clipText = clips > 0 ? qsTr("%1 clipped").arg(clips) : qsTr("0 clips");
        return qsTr("DR%1 (%2 dB) · %3 dBTP · %4").arg(drScore).arg(drDb).arg(tp).arg(clipText);
    }

    function formatSpectralBandwidth(): string {
        if (PlaybackController.analyzingInspectedLoudness)
            return qsTr("Analyzing…");
        if (info.spectralCutoffHz === undefined || Number(info.spectralCutoffHz) <= 0)
            return qsTr("Not analyzed");
        const khz = (Number(info.spectralCutoffHz) / 1000.0).toFixed(1);
        const lossless = Boolean(info.lossless);
        const brickwall = Boolean(info.brickwallCutoff);
        const md5 = info.flacMd5 ?? "";
        const md5Suffix = md5 === "verified" ? (" · " + qsTr("FLAC MD5 OK"))
            : md5 === "mismatch" ? (" · " + qsTr("FLAC MD5 MISMATCH"))
            : "";
        const hdcdSuffix = Boolean(info.hdcdDetected)
            ? (" · " + (Boolean(info.hdcdPeakExtend) ? qsTr("HDCD 20-bit (PE)") : qsTr("HDCD 20-bit")))
            : "";
        if (lossless && brickwall)
            return qsTr("%1 kHz · Possible lossy transcode").arg(khz) + md5Suffix + hdcdSuffix;
        if (lossless)
            return qsTr("%1 kHz · Verified full-band").arg(khz) + md5Suffix + hdcdSuffix;
        return qsTr("%1 kHz").arg(khz) + md5Suffix + hdcdSuffix;
    }

    function formatSource(): string {
        const src = info.source ?? "";
        const label = src === "osu" ? "osu!"
            : src === "lazer" ? "osu! lazer"
            : src === "malody" ? "Malody"
            : src === "stepmania" ? "StepMania"
            : src === "quaver" ? "Quaver"
            : src === "taiko" ? "Taiko (.tja)"
            : src === "gd" ? "Geometry Dash"
            : qsTr("Local Folder");
        const extras = [];
        if ((info.mapper ?? "") !== "")
            extras.push(info.mapper);
        if ((info.bpm ?? 0) > 0)
            extras.push(Math.round(info.bpm) + " BPM");
        return extras.length > 0 ? label + " · " + extras.join(" · ") : label;
    }

    Spring {
        id: slide
        spec: Motion.smooth
        target: panel.open ? 0 : 1
    }

    Item {
        id: sheet
        anchors.fill: parent
        opacity: panel.open ? 1.0 : 0.0
        transformOrigin: Item.Right
        scale: Motion.reduceMotion ? 1.0 : (1.0 - slide.value * 0.028)
        transform: Translate { x: Motion.reduceMotion ? 0 : slide.value * Theme.spacing.s20 }

        Behavior on opacity {
            NumberAnimation {
                duration: Motion.reduceMotion ? 0 : (panel.open ? Motion.durationShort : Motion.durationMicro)
                easing.type: Easing.BezierSpline
                easing.bezierCurve: panel.open ? Motion.easeStandard : Motion.easeExit
            }
        }

        Material {
            anchors.fill: parent
            backdrop: panel.backdrop
            spec: Theme.material.thick
            radius: Theme.radius.r20
        }

        Column {
            id: header
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: Theme.spacing.s20
            spacing: Theme.spacing.s8

            Item {
                width: parent.width
                height: 30

                Label {
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("File Info")
                    textStyle: Theme.typography.title2
                }

                IconButton {
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    width: 28
                    height: 28
                    iconSize: 16
                    iconName: "close"
                    iconColor: Theme.color.labelSecondary
                    accessibleName: qsTr("Close")
                    onClicked: panel.open = false
                }
            }

            Flow {
                width: parent.width
                spacing: Theme.spacing.s8

                Button {
                    variant: "secondary"
                    text: panel.editing ? qsTr("Cancel") : qsTr("Edit Tags")
                    enabled: (panel.info.rawPath ?? "") !== ""
                    onClicked: {
                        if (panel.editing)
                            panel.editing = false;
                        else
                            panel.beginEditing();
                    }
                }

                Button {
                    variant: "secondary"
                    text: panel.specsCopied ? qsTr("Copied") : qsTr("Copy Specs")
                    enabled: (panel.info.rawPath ?? "") !== ""
                    onClicked: panel.copySpecsSummary()
                }

                Button {
                    variant: "secondary"
                    text: qsTr("Show in Explorer")
                    enabled: (panel.info.rawPath ?? "") !== ""
                    onClicked: PlaybackController.showInExplorer(panel.info.rawPath ?? "")
                }
            }
        }

        Flickable {
            id: flick
            anchors.top: header.bottom
            anchors.topMargin: Theme.spacing.s12
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.leftMargin: Theme.spacing.s20
            anchors.rightMargin: Theme.spacing.s20
            anchors.bottomMargin: Theme.spacing.s20
            contentWidth: width
            contentHeight: bodyCol.implicitHeight
            clip: true
            interactive: false
            boundsBehavior: Flickable.StopAtBounds

            WheelScroller {
                flickable: flick
            }

            Column {
                id: bodyCol
                width: flick.width
                spacing: Theme.spacing.s12

                // Title & artist
                Column {
                    width: parent.width
                    spacing: Theme.spacing.s2

                    Label {
                        width: parent.width
                        content: true
                        wrapMode: Text.WordWrap
                        elide: Text.ElideNone
                        text: panel.info.title ?? ""
                        textStyle: Theme.typography.headline
                    }
                    Label {
                        width: parent.width
                        content: true
                        text: panel.info.artist ?? ""
                        textStyle: Theme.typography.callout
                        color: Theme.color.labelSecondary
                    }

                    // Interactive 1-5 star personal rating (click active star to clear)
                    Row {
                        id: ratingRow
                        visible: (panel.info.rawPath ?? "") !== ""
                        topPadding: Theme.spacing.s4
                        spacing: Theme.spacing.s4

                        readonly property int currentStars: UserLibrary.revision >= 0
                            ? UserLibrary.trackRating(String(panel.info.rawPath ?? "")) : 0
                        property int hoveredStar: 0

                        Repeater {
                            model: 5

                            delegate: Item {
                                id: starCell
                                required property int index
                                readonly property int starNumber: index + 1
                                readonly property bool previewFilled: ratingRow.hoveredStar > 0
                                    ? (starNumber <= ratingRow.hoveredStar)
                                    : (starNumber <= ratingRow.currentStars)

                                width: 22
                                height: 22

                                Spring {
                                    id: starBounce
                                    spec: Motion.bouncy
                                    target: starArea.pressed ? 0.88 : (starArea.containsMouse ? 1.12 : 1.0)
                                }

                                Label {
                                    anchors.centerIn: parent
                                    text: starCell.previewFilled ? "★" : "☆"
                                    textStyle: Theme.typography.title2
                                    scale: starBounce.value
                                    color: starCell.previewFilled ? Theme.color.accent : Theme.color.labelTertiary

                                    Behavior on color {
                                        ColorAnimation {
                                            duration: Motion.reduceMotion ? 0 : Motion.durationMicro
                                            easing.type: Easing.BezierSpline
                                            easing.bezierCurve: Motion.easeStandard
                                        }
                                    }
                                }

                                MouseArea {
                                    id: starArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onEntered: ratingRow.hoveredStar = starCell.starNumber
                                    onExited: {
                                        if (ratingRow.hoveredStar === starCell.starNumber)
                                            ratingRow.hoveredStar = 0;
                                    }
                                    onClicked: {
                                        const path = String(panel.info.rawPath ?? "");
                                        const next = starCell.starNumber === ratingRow.currentStars
                                            ? 0 : starCell.starNumber;
                                        if (next > 0 && !Motion.reduceMotion) {
                                            starBounce.snap(1.28);
                                            starBounce.target = 1.0;
                                        }
                                        UserLibrary.setTrackRating(path, next);
                                    }
                                }
                            }
                        }

                        Label {
                            anchors.verticalCenter: parent.verticalCenter
                            leftPadding: Theme.spacing.s4
                            text: ratingRow.currentStars > 0
                                ? qsTr("%1 / 5").arg(ratingRow.currentStars)
                                : qsTr("Rate track")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelTertiary
                        }

                        Rectangle {
                            visible: Boolean(panel.currentOverride.hasOverride)
                            anchors.verticalCenter: parent.verticalCenter
                            width: overrideBadgeLbl.implicitWidth + Theme.spacing.s8 * 2
                            height: 20
                            radius: Theme.radius.r8
                            color: Theme.color.fillSelected

                            Label {
                                id: overrideBadgeLbl
                                anchors.centerIn: parent
                                text: qsTr("Edited in Opus")
                                textStyle: Theme.typography.micro
                                color: Theme.color.accent
                            }
                        }
                    }

                    // Personal user tags (#chill, #study, ... searchable via `tag:` or `#tag`)
                    Flow {
                        visible: (panel.info.rawPath ?? "") !== ""
                        width: parent.width
                        topPadding: Theme.spacing.s4
                        spacing: Theme.spacing.s8

                        Repeater {
                            model: panel.currentTags

                            delegate: Rectangle {
                                id: tagPill
                                required property string modelData
                                height: 24
                                width: tagPillRow.implicitWidth + Theme.spacing.s12
                                radius: Theme.radius.r12
                                color: Theme.color.fillSelected

                                Row {
                                    id: tagPillRow
                                    anchors.centerIn: parent
                                    spacing: Theme.spacing.s4

                                    Label {
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: "#" + tagPill.modelData
                                        textStyle: Theme.typography.caption
                                        color: Theme.color.accent
                                    }
                                    Label {
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: "×"
                                        textStyle: Theme.typography.captionStrong
                                        color: Theme.color.labelSecondary
                                    }
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: UserLibrary.removeTrackTag(
                                        String(panel.info.rawPath ?? ""), tagPill.modelData)
                                }
                            }
                        }

                        Rectangle {
                            width: 118
                            height: 24
                            radius: Theme.radius.r12
                            color: Theme.color.surfaceSunken
                            border.width: newTagField.activeFocus ? 1 : 0
                            border.color: Theme.color.accent

                            TextInput {
                                id: newTagField
                                anchors.fill: parent
                                anchors.leftMargin: Theme.spacing.s8
                                anchors.rightMargin: Theme.spacing.s8
                                verticalAlignment: Text.AlignVCenter
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.typography.caption.size
                                color: Theme.color.labelPrimary
                                selectionColor: Theme.color.accent
                                selectedTextColor: Theme.color.onAccentFill
                                selectByMouse: true
                                clip: true
                                onAccepted: {
                                    const raw = text.trim();
                                    if (raw !== "") {
                                        UserLibrary.addTrackTag(String(panel.info.rawPath ?? ""), raw);
                                        text = "";
                                    }
                                }

                                Label {
                                    anchors.verticalCenter: parent.verticalCenter
                                    visible: newTagField.text === "" && !newTagField.activeFocus
                                    text: qsTr("+ Add tag…")
                                    textStyle: Theme.typography.caption
                                    color: Theme.color.labelTertiary
                                }
                            }
                        }
                    }
                }

                // Inline read-only metadata override editor (stored strictly in user.db)
                Rectangle {
                    id: editCard
                    visible: panel.editing
                    width: parent.width
                    height: editFormCol.implicitHeight + Theme.spacing.s12 * 2
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceRaised
                    border.width: 1
                    border.color: Theme.color.separator

                    Column {
                        id: editFormCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: Theme.spacing.s12
                        spacing: Theme.spacing.s8

                        Label {
                            width: parent.width
                            text: qsTr("Save stores edits only in Opus. Use Write to File to losslessly remux tags with a mandatory .opus.bak backup.")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelSecondary
                            wrapMode: Text.WordWrap
                        }

                        Column {
                            width: parent.width
                            spacing: Theme.spacing.s4

                            Label {
                                text: qsTr("Title")
                                textStyle: Theme.typography.captionStrong
                                color: Theme.color.labelSecondary
                            }
                            Rectangle {
                                width: parent.width
                                height: 32
                                radius: Theme.radius.r8
                                color: Theme.color.surfaceSunken
                                border.width: editTitleField.activeFocus ? 1 : 0
                                border.color: Theme.color.accent

                                TextInput {
                                    id: editTitleField
                                    anchors.fill: parent
                                    anchors.leftMargin: Theme.spacing.s8
                                    anchors.rightMargin: Theme.spacing.s8
                                    verticalAlignment: Text.AlignVCenter
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.typography.body.size
                                    color: Theme.color.labelPrimary
                                    selectionColor: Theme.color.accent
                                    selectedTextColor: Theme.color.onAccentFill
                                    selectByMouse: true
                                    clip: true
                                    onAccepted: panel.saveEditing()
                                }
                            }
                        }

                        Column {
                            width: parent.width
                            spacing: Theme.spacing.s4

                            Label {
                                text: qsTr("Artist")
                                textStyle: Theme.typography.captionStrong
                                color: Theme.color.labelSecondary
                            }
                            Rectangle {
                                width: parent.width
                                height: 32
                                radius: Theme.radius.r8
                                color: Theme.color.surfaceSunken
                                border.width: editArtistField.activeFocus ? 1 : 0
                                border.color: Theme.color.accent

                                TextInput {
                                    id: editArtistField
                                    anchors.fill: parent
                                    anchors.leftMargin: Theme.spacing.s8
                                    anchors.rightMargin: Theme.spacing.s8
                                    verticalAlignment: Text.AlignVCenter
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.typography.body.size
                                    color: Theme.color.labelPrimary
                                    selectionColor: Theme.color.accent
                                    selectedTextColor: Theme.color.onAccentFill
                                    selectByMouse: true
                                    clip: true
                                    onAccepted: panel.saveEditing()
                                }
                            }
                        }

                        Row {
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Column {
                                width: parent.width - 160 - Theme.spacing.s8
                                spacing: Theme.spacing.s4

                                Label {
                                    text: qsTr("Album")
                                    textStyle: Theme.typography.captionStrong
                                    color: Theme.color.labelSecondary
                                }
                                Rectangle {
                                    width: parent.width
                                    height: 32
                                    radius: Theme.radius.r8
                                    color: Theme.color.surfaceSunken
                                    border.width: editAlbumField.activeFocus ? 1 : 0
                                    border.color: Theme.color.accent

                                    TextInput {
                                        id: editAlbumField
                                        anchors.fill: parent
                                        anchors.leftMargin: Theme.spacing.s8
                                        anchors.rightMargin: Theme.spacing.s8
                                        verticalAlignment: Text.AlignVCenter
                                        font.family: Theme.fontFamily
                                        font.pixelSize: Theme.typography.body.size
                                        color: Theme.color.labelPrimary
                                        selectionColor: Theme.color.accent
                                        selectedTextColor: Theme.color.onAccentFill
                                        selectByMouse: true
                                        clip: true
                                        onAccepted: panel.saveEditing()
                                    }
                                }
                            }

                            Column {
                                width: 160
                                spacing: Theme.spacing.s4

                                Label {
                                    text: qsTr("BPM")
                                    textStyle: Theme.typography.captionStrong
                                    color: Theme.color.labelSecondary
                                }
                                Row {
                                    width: parent.width
                                    spacing: Theme.spacing.s4

                                    Rectangle {
                                        width: parent.width - tapBpmBtn.implicitWidth - Theme.spacing.s4
                                        height: 32
                                        radius: Theme.radius.r8
                                        color: Theme.color.surfaceSunken
                                        border.width: editBpmField.activeFocus ? 1 : 0
                                        border.color: Theme.color.accent

                                        TextInput {
                                            id: editBpmField
                                            anchors.fill: parent
                                            anchors.leftMargin: Theme.spacing.s8
                                            anchors.rightMargin: Theme.spacing.s8
                                            verticalAlignment: TextInput.AlignVCenter
                                            font.family: Theme.fontFamily
                                            font.pixelSize: Theme.typography.body.size
                                            color: Theme.color.labelPrimary
                                            selectionColor: Theme.color.accent
                                            selectedTextColor: Theme.color.onAccentFill
                                            selectByMouse: true
                                            clip: true
                                            onAccepted: panel.saveEditing()
                                        }
                                    }

                                    Button {
                                        id: tapBpmBtn
                                        height: 32
                                        variant: "secondary"
                                        text: panel.tapBpmCount > 0 ? qsTr("Tap %1").arg(panel.tapBpmCount) : qsTr("Tap")
                                        Accessible.name: qsTr("Tap along to measure BPM")
                                        onClicked: {
                                            const res = PlaybackController.tapTempo();
                                            panel.tapBpmCount = Number(res.tapCount ?? 0);
                                            const measured = Number(res.bpm ?? 0);
                                            if (measured > 0)
                                                editBpmField.text = String(measured);
                                        }
                                    }
                                }
                            }
                        }

                        Row {
                            width: parent.width
                            spacing: Theme.spacing.s8
                            topPadding: Theme.spacing.s4

                            Button {
                                variant: "primary"
                                text: qsTr("Save")
                                onClicked: panel.saveEditing()
                            }

                            Button {
                                variant: "secondary"
                                text: qsTr("Reset to File Tags")
                                enabled: Boolean(panel.currentOverride.hasOverride)
                                onClicked: panel.resetEditing()
                            }

                            Button {
                                variant: "secondary"
                                enabled: !OnlineEnrichmentClient.metadataSearching
                                    && (editTitleField.text.trim() !== "" || editArtistField.text.trim() !== "")
                                text: OnlineEnrichmentClient.metadataSearching ? qsTr("Searching…") : qsTr("Online Match")
                                onClicked: OnlineEnrichmentClient.searchMetadata(
                                    editTitleField.text, editArtistField.text, PluginManager)
                            }
                        }

                        // Selectable online metadata & cover sources
                        Flow {
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Repeater {
                                model: [
                                    { id: "itunes", label: "iTunes", active: AppSettings.onlineSourceItunes },
                                    { id: "mb", label: "MusicBrainz", active: AppSettings.onlineSourceMusicBrainz },
                                    { id: "plugins", label: qsTr("Plugins (%1)").arg(PluginManager.enabledCount), active: AppSettings.onlineSourcePlugins }
                                ]

                                delegate: Rectangle {
                                    id: srcPill
                                    required property var modelData
                                    height: 22
                                    width: srcPillRow.implicitWidth + Theme.spacing.s12
                                    radius: 11
                                    color: srcPill.modelData.active ? Theme.color.fillSelected : Theme.color.surfaceSunken
                                    border.width: srcPill.modelData.active ? 1 : 0
                                    border.color: Theme.color.accent

                                    // An icon, not a "✓" character: the CJK faces lack it (DESIGN_SYSTEM §3.1).
                                    Row {
                                        id: srcPillRow
                                        anchors.centerIn: parent
                                        spacing: Theme.spacing.s4

                                        Label {
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: srcPill.modelData.label
                                            textStyle: Theme.typography.caption
                                            color: srcPill.modelData.active ? Theme.color.accent : Theme.color.labelSecondary
                                        }
                                        Icon {
                                            anchors.verticalCenter: parent.verticalCenter
                                            visible: srcPill.modelData.active
                                            name: "check"
                                            size: 11
                                            color: Theme.color.accent
                                        }
                                    }
                                    MouseArea {
                                        anchors.fill: parent
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: {
                                            if (srcPill.modelData.id === "itunes")
                                                AppSettings.onlineSourceItunes = !AppSettings.onlineSourceItunes;
                                            else if (srcPill.modelData.id === "mb")
                                                AppSettings.onlineSourceMusicBrainz = !AppSettings.onlineSourceMusicBrainz;
                                            else
                                                AppSettings.onlineSourcePlugins = !AppSettings.onlineSourcePlugins;
                                        }
                                    }
                                }
                            }
                        }

                        Row {
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Button {
                                variant: "secondary"
                                text: qsTr("Write to File (Backup)")
                                enabled: PlaybackController.canWriteTags(String(panel.info.rawPath ?? ""))
                                onClicked: panel.writeTagsDirectlyToFile()
                            }

                            Button {
                                variant: "secondary"
                                visible: panel.customCoverPath !== ""
                                text: qsTr("Reset Cover")
                                onClicked: {
                                    const path = String(panel.info.rawPath ?? "");
                                    if (path === "")
                                        return;
                                    UserLibrary.clearCustomArtwork(path);
                                    LibraryModel.applyMetadataOverrides();
                                    const art = LibraryModel.entryArtwork(path);
                                    PlaybackController.updateTrackArtwork(
                                        path, String(art.artworkFile ?? ""), Boolean(art.embeddedArtwork));
                                }
                            }
                        }

                        Label {
                            visible: panel.tagWriteStatus !== ""
                            width: parent.width
                            wrapMode: Text.WordWrap
                            text: panel.tagWriteStatus
                            textStyle: Theme.typography.caption
                            color: Theme.color.accent
                        }

                        Label {
                            visible: OnlineEnrichmentClient.coverStatus !== ""
                            width: parent.width
                            wrapMode: Text.WordWrap
                            text: OnlineEnrichmentClient.coverStatus
                            textStyle: Theme.typography.caption
                            color: Theme.color.accent
                        }

                        Label {
                            visible: OnlineEnrichmentClient.metadataError !== ""
                            width: parent.width
                            wrapMode: Text.WordWrap
                            text: OnlineEnrichmentClient.metadataError
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelSecondary
                        }

                        Column {
                            visible: OnlineEnrichmentClient.metadataResults.length > 0
                            width: parent.width
                            spacing: Theme.spacing.s8

                            Label {
                                text: qsTr("Online metadata & cover matches")
                                textStyle: Theme.typography.captionStrong
                                color: Theme.color.labelSecondary
                            }

                            Repeater {
                                model: OnlineEnrichmentClient.metadataResults

                                delegate: Rectangle {
                                    id: omRow
                                    required property var modelData
                                    width: parent.width
                                    height: Math.max(58, omContentCol.implicitHeight + Theme.spacing.s12)
                                    radius: Theme.radius.r8
                                    color: Theme.color.surfaceSunken

                                    Row {
                                        anchors.fill: parent
                                        anchors.margins: Theme.spacing.s8
                                        spacing: Theme.spacing.s8

                                        Rectangle {
                                            width: 44
                                            height: 44
                                            radius: Theme.radius.r6
                                            color: Theme.color.surfaceRaised
                                            anchors.verticalCenter: parent.verticalCenter
                                            clip: true

                                            Image {
                                                anchors.fill: parent
                                                source: String(omRow.modelData.coverArtUrl ?? "")
                                                fillMode: Image.PreserveAspectCrop
                                                asynchronous: true
                                                cache: true
                                            }
                                        }

                                        Column {
                                            id: omContentCol
                                            width: parent.width - 44 - Theme.spacing.s8
                                            anchors.verticalCenter: parent.verticalCenter
                                            spacing: Theme.spacing.s4

                                            Label {
                                                width: parent.width
                                                text: String(omRow.modelData.title ?? "")
                                                textStyle: Theme.typography.callout
                                                elide: Text.ElideRight
                                            }
                                            Label {
                                                width: parent.width
                                                text: String(omRow.modelData.artist ?? "")
                                                    + (String(omRow.modelData.album ?? "") !== "" ? (" · " + String(omRow.modelData.album)) : "")
                                                    + (String(omRow.modelData.date ?? "") !== "" ? (" (" + String(omRow.modelData.date).slice(0, 4) + ")") : "")
                                                    + (String(omRow.modelData.source ?? "") !== "" ? (" · " + String(omRow.modelData.source)) : "")
                                                textStyle: Theme.typography.caption
                                                color: Theme.color.labelSecondary
                                                elide: Text.ElideRight
                                            }
                                            Row {
                                                spacing: Theme.spacing.s8

                                                Rectangle {
                                                    height: 22
                                                    width: fillInfoLbl.implicitWidth + Theme.spacing.s12
                                                    radius: 6
                                                    color: fillInfoMouse.containsMouse ? Theme.color.fillSelected : Theme.color.surfaceRaised
                                                    Label {
                                                        id: fillInfoLbl
                                                        anchors.centerIn: parent
                                                        text: qsTr("Fill Info")
                                                        textStyle: Theme.typography.captionStrong
                                                        color: Theme.color.labelPrimary
                                                    }
                                                    MouseArea {
                                                        id: fillInfoMouse
                                                        anchors.fill: parent
                                                        hoverEnabled: true
                                                        cursorShape: Qt.PointingHandCursor
                                                        onClicked: {
                                                            if (String(omRow.modelData.title ?? "") !== "")
                                                                editTitleField.text = String(omRow.modelData.title);
                                                            if (String(omRow.modelData.artist ?? "") !== "")
                                                                editArtistField.text = String(omRow.modelData.artist);
                                                            if (String(omRow.modelData.album ?? "") !== "")
                                                                editAlbumField.text = String(omRow.modelData.album);
                                                            if (omRow.modelData.bpm && Number(omRow.modelData.bpm) > 0)
                                                                editBpmField.text = String(omRow.modelData.bpm);
                                                        }
                                                    }
                                                }

                                                Rectangle {
                                                    visible: String(omRow.modelData.coverArtUrl ?? "") !== ""
                                                    height: 22
                                                    width: applyCovLbl.implicitWidth + Theme.spacing.s12
                                                    radius: 6
                                                    color: applyCovMouse.containsMouse ? Theme.color.fillSelected : Theme.color.surfaceRaised
                                                    Label {
                                                        id: applyCovLbl
                                                        anchors.centerIn: parent
                                                        text: OnlineEnrichmentClient.coverDownloading ? qsTr("Saving…") : qsTr("Apply Cover")
                                                        textStyle: Theme.typography.captionStrong
                                                        color: Theme.color.accent
                                                    }
                                                    MouseArea {
                                                        id: applyCovMouse
                                                        anchors.fill: parent
                                                        hoverEnabled: true
                                                        enabled: !OnlineEnrichmentClient.coverDownloading
                                                        cursorShape: Qt.PointingHandCursor
                                                        onClicked: OnlineEnrichmentClient.downloadAndApplyCover(
                                                            String(panel.info.rawPath ?? ""),
                                                            String(omRow.modelData.coverArtUrl ?? ""),
                                                            LibraryModel,
                                                            PlaybackController,
                                                            UserLibrary)
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                // Online Artist Info & Bio card (Wikipedia + MusicBrainz + Plugins, cached locally)
                Rectangle {
                    visible: String(panel.info.artist ?? "").trim() !== ""
                    width: parent.width
                    height: artistInfoCol.implicitHeight + 2 * Theme.spacing.s12
                    radius: Theme.radius.r12
                    color: Theme.color.surfaceSunken

                    Column {
                        id: artistInfoCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: Theme.spacing.s12
                        spacing: Theme.spacing.s8

                        Item {
                            width: parent.width
                            height: 26

                            Label {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Artist Info")
                                textStyle: Theme.typography.captionStrong
                                color: Theme.color.labelSecondary
                            }

                            Button {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                height: 26
                                variant: "secondary"
                                enabled: !OnlineEnrichmentClient.artistFetching
                                text: OnlineEnrichmentClient.artistFetching
                                    ? qsTr("Fetching…")
                                    : (Boolean(panel.cachedArtistInfo.hasInfo) ? qsTr("Refresh") : qsTr("Fetch Online"))
                                onClicked: OnlineEnrichmentClient.fetchArtistInfo(
                                    String(panel.info.artist ?? ""),
                                    LanguageManager.effectiveLanguage,
                                    UserLibrary,
                                    PluginManager)
                            }
                        }

                        Label {
                            visible: OnlineEnrichmentClient.artistError !== ""
                            width: parent.width
                            wrapMode: Text.WordWrap
                            text: OnlineEnrichmentClient.artistError
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelSecondary
                        }

                        Row {
                            visible: Boolean(panel.cachedArtistInfo.hasInfo)
                            width: parent.width
                            spacing: Theme.spacing.s12

                            Rectangle {
                                visible: String(panel.cachedArtistInfo.imageUrl ?? "") !== ""
                                width: 52
                                height: 52
                                radius: 26
                                color: Theme.color.surfaceRaised
                                clip: true

                                Image {
                                    anchors.fill: parent
                                    source: String(panel.cachedArtistInfo.imageUrl ?? "")
                                    fillMode: Image.PreserveAspectCrop
                                    asynchronous: true
                                }
                            }

                            Column {
                                width: parent.width - (String(panel.cachedArtistInfo.imageUrl ?? "") !== "" ? (52 + Theme.spacing.s12) : 0)
                                spacing: Theme.spacing.s4

                                Label {
                                    width: parent.width
                                    text: String(panel.cachedArtistInfo.name ?? panel.info.artist ?? "")
                                    textStyle: Theme.typography.callout
                                    elide: Text.ElideRight
                                }
                                Label {
                                    visible: text !== ""
                                    width: parent.width
                                    wrapMode: Text.WordWrap
                                    text: {
                                        let meta = [];
                                        if (String(panel.cachedArtistInfo.country ?? "") !== "")
                                            meta.push(String(panel.cachedArtistInfo.country));
                                        if (String(panel.cachedArtistInfo.activeYears ?? "") !== "")
                                            meta.push(String(panel.cachedArtistInfo.activeYears));
                                        if (String(panel.cachedArtistInfo.tags ?? "") !== "")
                                            meta.push(String(panel.cachedArtistInfo.tags));
                                        return meta.join(" · ");
                                    }
                                    textStyle: Theme.typography.caption
                                    color: Theme.color.accent
                                }
                            }
                        }

                        Label {
                            visible: Boolean(panel.cachedArtistInfo.hasInfo) && String(panel.cachedArtistInfo.bio ?? "") !== ""
                            width: parent.width
                            wrapMode: Text.WordWrap
                            maximumLineCount: 6
                            elide: Text.ElideRight
                            text: String(panel.cachedArtistInfo.bio ?? "")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelPrimary
                        }

                        Label {
                            visible: Boolean(panel.cachedArtistInfo.hasInfo) && String(panel.cachedArtistInfo.source ?? "") !== ""
                            width: parent.width
                            text: qsTr("Source: %1").arg(String(panel.cachedArtistInfo.source ?? ""))
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelTertiary
                        }
                    }
                }

                Rectangle {
                    width: parent.width
                    height: 1
                    color: Theme.color.separator
                }

                // Technical summary grid
                Column {
                    width: parent.width
                    spacing: Theme.spacing.s8

                    Repeater {
                        model: [
                            { k: qsTr("Format"), v: PlaybackController.inspectingFile ? qsTr("Reading…") : panel.formatFormatLine() },
                            { k: qsTr("Duration"), v: panel.formatDuration(panel.info.duration ?? 0) },
                            { k: qsTr("File Size"), v: panel.formatSize(panel.info.fileSize ?? 0) },
                            { k: qsTr("ReplayGain"), v: PlaybackController.inspectingFile ? "…" : panel.formatReplayGain() },
                            { k: qsTr("Measured Loudness (R128)"), v: PlaybackController.inspectingFile ? "…" : panel.formatMeasuredLoudness() },
                            { k: qsTr("Dynamic Range & True Peak"), v: PlaybackController.inspectingFile ? "…" : panel.formatAudioQuality() },
                            { k: qsTr("Spectral Bandwidth"), v: PlaybackController.inspectingFile ? "…" : panel.formatSpectralBandwidth() },
                            { k: qsTr("Play Count"), v: String(panel.info.playCount ?? 0) },
                            { k: qsTr("Source"), v: panel.formatSource() },
                            { k: qsTr("Location"), v: panel.info.path ?? "" }
                        ]

                        delegate: Column {
                            id: fieldRow
                            required property var modelData
                            width: bodyCol.width
                            spacing: Theme.spacing.s2

                            Label {
                                text: fieldRow.modelData.k
                                textStyle: Theme.typography.captionStrong
                                color: Theme.color.labelSecondary
                            }
                            Label {
                                width: parent.width
                                content: true
                                wrapMode: Text.WrapAnywhere
                                elide: Text.ElideNone
                                text: fieldRow.modelData.v
                                textStyle: Theme.typography.callout
                                tabularNumbers: true
                            }
                        }
                    }

                    Button {
                        visible: !PlaybackController.inspectingFile
                            && (panel.info.rawPath ?? "") !== ""
                            && panel.info.truePeakDbtp === undefined
                        enabled: !PlaybackController.analyzingInspectedLoudness
                        variant: "secondary"
                        text: PlaybackController.analyzingInspectedLoudness
                            ? qsTr("Analyzing Audio Quality…")
                            : qsTr("Analyze Audio Quality (R128 · DR · Spectrum)")
                        onClicked: PlaybackController.analyzeInspectedLoudness()
                    }

                    // Full-track STFT Spectrogram heatmap (FEATURE_MATRIX §12)
                    Column {
                        visible: (panel.info.spectrogramUrl ?? "") !== ""
                        width: parent.width
                        spacing: Theme.spacing.s8

                        Item {
                            width: parent.width
                            height: specTitle.implicitHeight

                            Label {
                                id: specTitle
                                anchors.left: parent.left
                                text: qsTr("Acoustic Spectrogram")
                                textStyle: Theme.typography.captionStrong
                                color: Theme.color.labelSecondary
                            }

                            Label {
                                anchors.right: parent.right
                                text: qsTr("0 – %1 kHz · −96 to −6 dB")
                                    .arg(Number(panel.info.nyquistKhz ?? 22.05).toFixed(1))
                                textStyle: Theme.typography.caption
                                color: Theme.color.labelTertiary
                                tabularNumbers: true
                            }
                        }

                        Rectangle {
                            width: parent.width
                            height: 112
                            radius: Theme.radius.r8
                            color: Theme.darkPalette.bgWindow
                            clip: true

                            Image {
                                anchors.fill: parent
                                source: String(panel.info.spectrogramUrl ?? "")
                                fillMode: Image.Stretch
                                smooth: true
                                cache: false
                            }

                            // Subtle frequency axis reference labels on left edge
                            Column {
                                anchors.left: parent.left
                                anchors.top: parent.top
                                anchors.bottom: parent.bottom
                                anchors.margins: Theme.spacing.s4
                                spacing: 0

                                Label {
                                    text: Number(panel.info.nyquistKhz ?? 22.05).toFixed(0) + "k"
                                    textStyle: Theme.typography.micro
                                    color: Theme.darkPalette.labelPrimary
                                }
                                Item { width: 1; height: Math.max(0, (parent.height - 36) / 2) }
                                Label {
                                    text: (Number(panel.info.nyquistKhz ?? 22.05) * 0.5).toFixed(0) + "k"
                                    textStyle: Theme.typography.micro
                                    color: Theme.darkPalette.labelSecondary
                                }
                                Item { width: 1; height: Math.max(0, (parent.height - 36) / 2) }
                                Label {
                                    text: "0 Hz"
                                    textStyle: Theme.typography.micro
                                    color: Theme.darkPalette.labelSecondary
                                }
                            }
                        }
                    }
                }

                // Raw embedded container tags (if any)
                Column {
                    width: parent.width
                    visible: (panel.info.tags ?? []).length > 0
                    spacing: Theme.spacing.s8

                    Rectangle {
                        width: parent.width
                        height: 1
                        color: Theme.color.separator
                    }

                    Label {
                        text: qsTr("Embedded Tags")
                        textStyle: Theme.typography.captionStrong
                        color: Theme.color.labelSecondary
                    }

                    Repeater {
                        model: panel.info.tags ?? []

                        delegate: Row {
                            id: tagRow
                            required property var modelData
                            width: bodyCol.width
                            spacing: Theme.spacing.s8

                            Label {
                                width: 92
                                text: tagRow.modelData.key
                                textStyle: Theme.typography.caption
                                color: Theme.color.labelTertiary
                            }
                            Label {
                                width: parent.width - 100
                                content: true
                                wrapMode: Text.WrapAnywhere
                                elide: Text.ElideNone
                                text: tagRow.modelData.value
                                textStyle: Theme.typography.caption
                                color: Theme.color.labelPrimary
                            }
                        }
                    }
                }
            }
        }
    }
}
