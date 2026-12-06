// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import Opus.Design

/// Spotlight-style Command Palette (DESIGN_SYSTEM §10, Ctrl+K): instant unified search across
/// navigation/DSP actions and all songs (including Pinyin & Kana-Romaji).
Item {
    id: palette

    required property Item backdrop
    property bool open: false
    property string query: ""
    property int selectedIndex: 0
    property var results: []

    signal closed()
    signal navigateRequested(string page)
    signal openPlaylistRequested(string id, string name)
    signal openOsuCollectionRequested(string name)
    signal openSavedViewRequested(var view)
    signal toggleNowPlayingRequested()
    signal toggleCinemaRequested()
    signal toggleQueueRequested()
    signal locateTrackRequested()
    signal toggleSignalPathRequested()
    signal toggleSpeedRequested()
    signal toggleEqRequested()
    signal toggleAbxRequested()
    signal toggleShortcutsRequested()
    signal importPlaylistRequested()

    visible: palette.opacity > 0.005 || appear.value > 0.005
    opacity: palette.open ? 1.0 : 0.0
    focus: open

    Behavior on opacity {
        NumberAnimation {
            duration: Motion.reduceMotion ? 0 : (palette.open ? Motion.durationShort : Motion.durationMicro)
            easing.type: Easing.BezierSpline
            easing.bezierCurve: palette.open ? Motion.easeStandard : Motion.easeExit
        }
    }

    Spring {
        id: appear
        spec: Motion.snappy
        target: palette.open ? 1.0 : 0.0
    }

    onOpenChanged: {
        if (open) {
            query = "";
            selectedIndex = 0;
            rebuildResults();
            input.forceActiveFocus();
        }
    }

    function allCommands(): var {
        return [
            { kind: "cmd", id: "playPause", icon: PlaybackController.playing ? "pause" : "play",
              title: PlaybackController.playing ? qsTr("Pause Playback") : qsTr("Resume Playback"),
              subtitle: "Space", keywords: "play pause toggle music" },
            { kind: "cmd", id: "next", icon: "next",
              title: qsTr("Next Song"), subtitle: "Ctrl+→", keywords: "next skip track" },
            { kind: "cmd", id: "prev", icon: "previous",
              title: qsTr("Previous Song"), subtitle: "Ctrl+←", keywords: "previous back track" },
            { kind: "cmd", id: "nowPlaying", icon: "lyrics",
              title: qsTr("Toggle Now Playing & Lyrics"), subtitle: "Ctrl+L", keywords: "now playing lyrics fullscreen" },
            { kind: "cmd", id: "locateTrack", icon: "locate",
              title: qsTr("Locate Currently Playing Song in Playlist"), subtitle: "Ctrl+G", keywords: "locate jump scroll find current playing song track playlist position" },
            { kind: "cmd", id: "cinema", icon: "video",
              title: qsTr("Cinema Mode (Pure Video / Storyboard)"), subtitle: "C", keywords: "cinema theater video storyboard immersive mv clean" },
            { kind: "cmd", id: "desktopLyrics", icon: "desktopLyrics",
              title: AppSettings.desktopLyricsOpen ? qsTr("Hide Desktop Lyrics") : qsTr("Show Desktop Lyrics"),
              subtitle: "Ctrl+Shift+L", keywords: "desktop lyrics floating bar" },
            { kind: "cmd", id: "miniPlayer", icon: "play",
              title: AppSettings.miniPlayerOpen ? qsTr("Close Mini Player") : qsTr("Open Mini Player"),
              subtitle: "Ctrl+Shift+M", keywords: "mini player compact floating window" },
            { kind: "cmd", id: "eq", icon: "eq",
              title: qsTr("Open Equalizer"), subtitle: "", keywords: "eq equalizer peq bass treble" },
            { kind: "cmd", id: "abx", icon: "signal",
              title: qsTr("ABX Blind Listening Test"), subtitle: "", keywords: "abx blind test audiophile r3 signalsmith dsp dither" },
            { kind: "cmd", id: "vocalRemover", icon: "eq",
              title: PlaybackController.vocalRemover ? qsTr("Disable Vocal Remover (Karaoke)")
                                                     : qsTr("Enable Vocal Remover (Karaoke)"),
              subtitle: "DSP", keywords: "vocal remover karaoke instrumental mid side sing" },
            { kind: "cmd", id: "autoPreamp", icon: "eq",
              title: qsTr("PEQ: Auto-Level Anti-Clipping Preamp"),
              subtitle: "DSP", keywords: "peq eq preamp auto level clipping headroom" },
            { kind: "cmd", id: "loudnessComp", icon: "signal",
              title: PlaybackController.loudnessCompensation ? qsTr("Disable ISO 226 Loudness Compensation")
                                                             : qsTr("Enable ISO 226 Loudness Compensation"),
              subtitle: "DSP", keywords: "iso 226 loudness fletcher munson low volume bass treble" },
            { kind: "cmd", id: "nightDyn", icon: "moon",
              title: qsTr("Cycle Night Mode Dynamics (Off / Gentle / Night)"),
              subtitle: "DSP", keywords: "night dynamics compressor soft knee late quiet" },
            { kind: "cmd", id: "monoBass", icon: "signal",
              title: qsTr("Cycle Sub-Bass Mono Maker (Off / 80 / 120 / 160 Hz)"),
              subtitle: "DSP", keywords: "sub bass mono maker subwoofer side hpf phase" },
            { kind: "cmd", id: "monitorInvert", icon: "signal",
              title: PlaybackController.monitorMode === "invert" ? qsTr("Monitor Matrix: Restore Normal Stereo")
                                                                 : qsTr("Monitor Matrix: 180° Polarity Invert"),
              subtitle: "DSP", keywords: "monitor matrix polarity invert 180 phase stereo mid side" },
            { kind: "cmd", id: "toggleMono", icon: "signal",
              title: PlaybackController.monoDownmix ? qsTr("Disable Studio Mono Check")
                                                    : qsTr("Enable Studio Mono Check"),
              subtitle: "DSP", keywords: "mono downmix sum compatibility studio check stereo" },
            { kind: "cmd", id: "toggleSwapLR", icon: "signal",
              title: PlaybackController.swapChannels ? qsTr("Restore Normal L/R Channels")
                                                     : qsTr("Swap Left / Right Channels"),
              subtitle: "DSP", keywords: "swap reverse flip left right stereo channels" },
            { kind: "cmd", id: "silenceSkip", icon: "signal",
              title: qsTr("Cycle Auto Silence Trimmer (Off / Edges / All)"),
              subtitle: "DSP", keywords: "silence trimmer skipper dead air gap intro outro podcast" },
            { kind: "cmd", id: "subsonic", icon: "signal",
              title: PlaybackController.subsonicFilter ? qsTr("Disable Subsonic 20 Hz DC Filter")
                                                       : qsTr("Enable Subsonic 20 Hz DC Filter"),
              subtitle: "DSP", keywords: "subsonic rumble dc offset 20hz high pass vinyl filter" },
            { kind: "cmd", id: "cdDeEmphasis", icon: "signal",
              title: PlaybackController.cdDeEmphasis ? qsTr("Disable CD De-Emphasis (50/15 µs)")
                                                     : qsTr("Enable CD De-Emphasis (50/15 µs)"),
              subtitle: "DSP", keywords: "cd deemphasis de-emphasis red book 50 15 pre-emphasis iec 60908" },
            { kind: "cmd", id: "tiltWarm", icon: "eq",
              title: qsTr("Tilt EQ: Warm (−2.0 dB)"),
              subtitle: "DSP", keywords: "tilt eq warm dark bass treble quad tonal balance" },
            { kind: "cmd", id: "tiltBright", icon: "eq",
              title: qsTr("Tilt EQ: Bright (+2.0 dB)"),
              subtitle: "DSP", keywords: "tilt eq bright air crisp treble quad tonal balance" },
            { kind: "cmd", id: "tiltFlat", icon: "eq",
              title: qsTr("Tilt EQ: Flat (0.0 dB Bypass)"),
              subtitle: "DSP", keywords: "tilt eq flat bypass reset neutral 0db" },
            { kind: "cmd", id: "resetDsp", icon: "signal",
              title: qsTr("Reset All Audio DSP (Keep Volume)"),
              subtitle: "DSP", keywords: "reset clear dsp flat bypass neutral bit perfect" },
            { kind: "cmd", id: "queueShuffle", icon: "shuffle",
              title: qsTr("Shuffle Up Next Queue"),
              subtitle: "Queue", keywords: "queue up next shuffle randomize upcoming" },
            { kind: "cmd", id: "queueSortBpm", icon: "speed",
              title: qsTr("Sort Up Next Queue by BPM"),
              subtitle: "Queue", keywords: "queue up next sort bpm tempo ascending warmup" },
            { kind: "cmd", id: "queueReverse", icon: "repeat",
              title: qsTr("Reverse Up Next Queue"),
              subtitle: "Queue", keywords: "queue up next reverse invert flip order" },
            { kind: "cmd", id: "queueClear", icon: "close",
              title: qsTr("Clear Up Next Queue"),
              subtitle: "Queue", keywords: "queue up next clear empty reset drop" },
            { kind: "cmd", id: "queueCopyMd", icon: "playlist",
              title: qsTr("Copy Queue Tracklist (Markdown)"),
              subtitle: "Queue", keywords: "queue copy tracklist markdown share export list" },
            { kind: "cmd", id: "toggleAutoContinue", icon: "smart",
              title: PlaybackController.autoContinue ? qsTr("Disable Infinite Auto-Continue Radio")
                                                     : qsTr("Enable Infinite Auto-Continue Radio"),
              subtitle: "Queue", keywords: "infinite radio auto continue endless queue automix" },
            { kind: "cmd", id: "queueSpread", icon: "shuffle",
              title: qsTr("Spread Artists in Up Next Queue"),
              subtitle: "Queue", keywords: "queue spread artists interleave separate clump anti repeat" },
            { kind: "cmd", id: "queueDedup", icon: "queue",
              title: qsTr("Deduplicate Up Next Queue"),
              subtitle: "Queue", keywords: "queue deduplicate dedup remove duplicate tracks clean" },
            { kind: "cmd", id: "copyNowPlaying", icon: "songs",
              title: qsTr("Copy Now Playing (Title — Artist)"),
              subtitle: "Track", keywords: "copy title artist current song track clipboard share" },
            { kind: "cmd", id: "revealNowPlaying", icon: "folder",
              title: qsTr("Show Current Song in Explorer"),
              subtitle: "Track", keywords: "explorer folder reveal locate file path open directory" },
            { kind: "cmd", id: "dropBookmark", icon: "recent",
              title: qsTr("Drop Timestamp Bookmark on Current Song"),
              subtitle: "Ctrl+B", keywords: "bookmark mark timestamp save position passage" },
            { kind: "cmd", id: "jumpChorus", icon: "smart",
              title: qsTr("Jump to Kiai / Chorus Drop Preview"),
              subtitle: "Ctrl+J", keywords: "kiai chorus drop climax preview jump highlight" },
            { kind: "cmd", id: "scene:bitperfect", icon: "signal",
              title: qsTr("Scene: Hi-Fi Bit-Perfect Bypass"), subtitle: "Scene", keywords: "scene bit perfect pure direct hifi bypass reset dsp" },
            { kind: "cmd", id: "scene:latenight", icon: "moon",
              title: qsTr("Scene: Late Night Comfort"), subtitle: "Scene", keywords: "scene late night crossfeed replaygain smart crossfade chill" },
            { kind: "cmd", id: "scene:practice", icon: "speed",
              title: qsTr("Scene: Rhythm Practice Ramp"), subtitle: "Scene", keywords: "scene rhythm practice ab loop ramp rubber band" },
            { kind: "cmd", id: "scene:karaoke", icon: "eq",
              title: qsTr("Scene: Karaoke Sing-Along"), subtitle: "Scene", keywords: "scene karaoke sing vocal remover instrumental" },
            { kind: "cmd", id: "automix:steady", icon: "smart",
              title: qsTr("Auto-Mix: Steady Groove (30 min)"), subtitle: "DJ", keywords: "automix dj mix steady bpm groove smart crossfade" },
            { kind: "cmd", id: "automix:rampup", icon: "smart",
              title: qsTr("Auto-Mix: Energy Ramp-Up (30 min)"), subtitle: "DJ", keywords: "automix dj ramp up workout bpm energy" },
            { kind: "cmd", id: "automix:cooldown", icon: "smart",
              title: qsTr("Auto-Mix: Night Cool-Down (30 min)"), subtitle: "DJ", keywords: "automix dj cool down chill night sleep bpm" },
            { kind: "cmd", id: "discovery", icon: "shuffle",
              title: qsTr("Discover Unheard Gems (50 songs)"), subtitle: "Mix", keywords: "discover unheard unplayed shuffle random hidden gems fresh" },
            { kind: "cmd", id: "luckyPick", icon: "shuffle",
              title: qsTr("Lucky Pick: Play Random Song"), subtitle: "Mix", keywords: "lucky pick random surprise single song play" },
            { kind: "cmd", id: "sleep:15", icon: "moon",
              title: qsTr("Sleep Timer: 15 Minutes"), subtitle: "Timer", keywords: "sleep timer 15 minutes bedtime stop" },
            { kind: "cmd", id: "sleep:30", icon: "moon",
              title: qsTr("Sleep Timer: 30 Minutes"), subtitle: "Timer", keywords: "sleep timer 30 minutes bedtime stop" },
            { kind: "cmd", id: "sleep:track", icon: "moon",
              title: qsTr("Sleep Timer: After Current Song"), subtitle: "Timer", keywords: "sleep timer end of track after song stop" },
            { kind: "cmd", id: "sleep:off", icon: "moon",
              title: qsTr("Cancel Sleep Timer"), subtitle: "Timer", keywords: "sleep timer cancel off stop clear" },
            { kind: "cmd", id: "cal:sine1k", icon: "signal",
              title: qsTr("Calibration: 1 kHz Reference (-12 dBFS)"), subtitle: "Lab", keywords: "calibration test signal sine 1khz dac level" },
            { kind: "cmd", id: "cal:lr", icon: "signal",
              title: qsTr("Calibration: Left / Right Channel Check"), subtitle: "Lab", keywords: "calibration test signal left right channel stereo" },
            { kind: "cmd", id: "cal:polarity", icon: "signal",
              title: qsTr("Calibration: Polarity (+ / −) Check"), subtitle: "Lab", keywords: "calibration test signal polarity phase correlation speaker" },
            { kind: "cmd", id: "speed", icon: "speed",
              title: qsTr("Open Playback Speed"), subtitle: "", keywords: "speed rate nightcore dt" },
            { kind: "cmd", id: "speed100", icon: "speed",
              title: qsTr("Reset Speed to 1.00×"), subtitle: "Ctrl+0", keywords: "speed 1.0 reset normal" },
            { kind: "cmd", id: "speed125", icon: "speed",
              title: qsTr("Set Speed to 1.25×"), subtitle: "", keywords: "speed 1.25 rate" },
            { kind: "cmd", id: "speed150", icon: "speed",
              title: qsTr("Set Speed to 1.50× (DT / Nightcore)"), subtitle: "", keywords: "speed 1.5 dt doubletime nightcore" },
            { kind: "cmd", id: "signalPath", icon: "signal",
              title: qsTr("Open Signal Path"), subtitle: "", keywords: "signal path dsp bit-perfect wasapi" },
            { kind: "cmd", id: "queue", icon: "queue",
              title: qsTr("Toggle Up Next Queue"), subtitle: "Ctrl+Q", keywords: "queue up next" },
            { kind: "cmd", id: "page:songs", icon: "songs",
              title: qsTr("Go to Songs"), subtitle: "", keywords: "songs library all tracks" },
            { kind: "cmd", id: "page:albums", icon: "album",
              title: qsTr("Go to Albums"), subtitle: "", keywords: "albums grid" },
            { kind: "cmd", id: "page:artists", icon: "artist",
              title: qsTr("Go to Artists"), subtitle: "", keywords: "artists singers" },
            { kind: "cmd", id: "page:folders", icon: "folder",
              title: qsTr("Go to Folders"), subtitle: "", keywords: "folders directory browse" },
            { kind: "cmd", id: "page:loved", icon: "heart",
              title: qsTr("Go to Loved"), subtitle: "", keywords: "loved favorites hearts" },
            { kind: "cmd", id: "page:mostPlayed", icon: "smart",
              title: qsTr("Go to Most Played"), subtitle: "", keywords: "most played top frequent" },
            { kind: "cmd", id: "page:history", icon: "recent",
              title: qsTr("Go to History"), subtitle: "", keywords: "history recent played" },
            { kind: "cmd", id: "page:online", icon: "songs",
              title: qsTr("Go to Online Music & Cloud Playlists"), subtitle: "Online",
              keywords: "online cloud music netease qq kugou audius deezer streaming playlist" },
            { kind: "cmd", id: "page:radio", icon: "signal",
              title: qsTr("Go to Internet Radio, Podcasts & Network Libraries"), subtitle: "Stream",
              keywords: "radio podcast rss subsonic jellyfin webdav navidrome stream" },
            { kind: "cmd", id: "page:settings", icon: "settings",
              title: qsTr("Open Settings"), subtitle: "Ctrl+,", keywords: "settings preferences audio output" },
            { kind: "cmd", id: "toggleTheme", icon: Theme.dark ? "sun" : "moon",
              title: Theme.dark ? qsTr("Switch to Light Theme") : qsTr("Switch to Dark Theme"),
              subtitle: "", keywords: "theme dark light appearance" },
            { kind: "cmd", id: "toggleCompact", icon: "songs",
              title: AppSettings.compactList ? qsTr("Normal Song List Density") : qsTr("Compact Song List Density"),
              subtitle: "", keywords: "compact density list rows" },
            { kind: "cmd", id: "toggleHideDups", icon: "songs",
              title: LibraryModel.hideDuplicates ? qsTr("Show All Duplicate Copies") : qsTr("Hide Duplicate Copies (Keep Best Quality)"),
              subtitle: "Library", keywords: "duplicate dedup hide lossless collapse songs" },
            { kind: "cmd", id: "rescan", icon: "repeat",
              title: qsTr("Rescan Library Folders"), subtitle: "", keywords: "rescan refresh library folders" },
            { kind: "cmd", id: "importPlaylist", icon: "playlist",
              title: qsTr("Import Playlist (.m3u8)…"), subtitle: "", keywords: "import m3u m3u8 playlist file" },
            { kind: "cmd", id: "scanLoudness", icon: "signal",
              title: qsTr("Scan Library Loudness (EBU R128)"), subtitle: "", keywords: "loudness replaygain r128 scan" },
            { kind: "cmd", id: "shortcuts", icon: "settings",
              title: qsTr("Keyboard Shortcuts"), subtitle: "Ctrl+/", keywords: "shortcuts keys hotkeys help cheat sheet" }
        ];
    }

    function rebuildResults() {
        const q = palette.query.trim().toLowerCase();
        const items = [];
        const cmds = allCommands();

        // When user typed a query, search songs first (up to 6) + matching commands (up to 6).
        if (q !== "") {
            const songs = LibraryModel.quickSearch(palette.query, 6);
            for (let i = 0; i < songs.length; ++i) {
                const s = songs[i];
                items.push({
                    kind: "song",
                    entryIndex: s.entryIndex,
                    title: s.title,
                    titleFont: s.titleFont,
                    subtitle: s.artist !== "" ? (s.artist + (s.detail !== "" ? " · " + s.detail : "")) : s.detail,
                    artwork: s.artwork,
                    icon: "songs"
                });
            }
            let addedCmds = 0;
            for (let i = 0; i < cmds.length && addedCmds < 6; ++i) {
                const c = cmds[i];
                const hay = (c.title + " " + c.keywords).toLowerCase();
                if (hay.indexOf(q) >= 0) {
                    items.push(c);
                    ++addedCmds;
                }
            }
            // Instant jump to user playlists, saved smart views, osu! collections, and custom EQ presets
            const playlists = UserLibrary.playlists || [];
            let addedDynamic = 0;
            for (let i = 0; i < playlists.length && addedDynamic < 6; ++i) {
                const p = playlists[i];
                if ((String(p.name) + " playlist").toLowerCase().indexOf(q) >= 0) {
                    items.push({
                        kind: "playlist",
                        id: p.id,
                        title: p.name,
                        subtitle: qsTr("Playlist · %1").arg(p.count),
                        icon: "playlist"
                    });
                    ++addedDynamic;
                }
            }
            const views = UserLibrary.savedViews || [];
            for (let i = 0; i < views.length && addedDynamic < 6; ++i) {
                const v = views[i];
                if ((String(v.name) + " view smart").toLowerCase().indexOf(q) >= 0) {
                    items.push({
                        kind: "savedView",
                        view: v,
                        title: v.name,
                        subtitle: qsTr("Smart View"),
                        icon: "smart"
                    });
                    ++addedDynamic;
                }
            }
            const cols = LibraryModel.osuCollections || [];
            for (let i = 0; i < cols.length && addedDynamic < 6; ++i) {
                const col = cols[i];
                if ((String(col.name) + " osu collection").toLowerCase().indexOf(q) >= 0) {
                    items.push({
                        kind: "osuCollection",
                        name: col.name,
                        title: col.name,
                        subtitle: qsTr("osu! Collection · %1").arg(col.count),
                        icon: "osu"
                    });
                    ++addedDynamic;
                }
            }
            const eqPresets = UserLibrary.eqPresets() || [];
            for (let i = 0; i < eqPresets.length && addedDynamic < 6; ++i) {
                const ep = eqPresets[i];
                if ((String(ep.name) + " eq preset").toLowerCase().indexOf(q) >= 0) {
                    items.push({
                        kind: "eqPreset",
                        apoText: ep.apoText,
                        title: ep.name,
                        subtitle: qsTr("EQ Preset"),
                        icon: "eq"
                    });
                    ++addedDynamic;
                }
            }
            if (PlaybackController.hasTrack) {
                const bms = UserLibrary.trackBookmarks(PlaybackController.currentPath) || [];
                for (let i = 0; i < bms.length && addedDynamic < 8; ++i) {
                    const bm = bms[i];
                    const sec = Math.max(0, Math.floor(Number(bm.position)));
                    const ts = Math.floor(sec / 60) + ":" + ((sec % 60) < 10 ? "0" : "") + (sec % 60);
                    const lbl = bm.label && String(bm.label).length > 0 ? String(bm.label) : qsTr("Bookmark at %1").arg(ts);
                    if ((lbl + " " + ts + " bookmark bm").toLowerCase().indexOf(q) >= 0) {
                        items.push({
                            kind: "bookmark",
                            position: Number(bm.position),
                            title: lbl,
                            subtitle: qsTr("Bookmark · %1").arg(ts),
                            icon: "recent"
                        });
                        ++addedDynamic;
                    }
                }
            }
        } else {
            for (let i = 0; i < Math.min(cmds.length, 9); ++i) {
                items.push(cmds[i]);
            }
        }
        palette.results = items;
        palette.selectedIndex = items.length > 0 ? 0 : -1;
    }

    function executeItem(item: var) {
        if (!item)
            return;
        palette.closed();
        if (item.kind === "song") {
            PlaybackController.playLibraryEntry(LibraryModel, item.entryIndex);
            return;
        }
        if (item.kind === "playlist") {
            palette.openPlaylistRequested(item.id, item.title);
            return;
        }
        if (item.kind === "savedView") {
            palette.openSavedViewRequested(item.view);
            return;
        }
        if (item.kind === "osuCollection") {
            palette.openOsuCollectionRequested(item.name);
            return;
        }
        if (item.kind === "eqPreset") {
            PlaybackController.importEqualizerApo(item.apoText);
            return;
        }
        if (item.kind === "bookmark") {
            PlaybackController.seek(item.position);
            return;
        }
        const id = item.id;
        if (id === "playPause") {
            if (PlaybackController.hasTrack) PlaybackController.togglePlay();
        } else if (id === "next") {
            if (PlaybackController.hasTrack) PlaybackController.next();
        } else if (id === "prev") {
            if (PlaybackController.hasTrack) PlaybackController.previous();
        } else if (id === "nowPlaying") {
            palette.toggleNowPlayingRequested();
        } else if (id === "locateTrack") {
            palette.locateTrackRequested();
        } else if (id === "cinema") {
            palette.toggleCinemaRequested();
        } else if (id === "desktopLyrics") {
            AppSettings.desktopLyricsOpen = !AppSettings.desktopLyricsOpen;
        } else if (id === "miniPlayer") {
            AppSettings.miniPlayerOpen = !AppSettings.miniPlayerOpen;
        } else if (id === "eq") {
            palette.toggleEqRequested();
        } else if (id === "abx") {
            palette.toggleAbxRequested();
        } else if (id === "vocalRemover") {
            PlaybackController.vocalRemover = !PlaybackController.vocalRemover;
        } else if (id === "autoPreamp") {
            PlaybackController.autoLevelEqPreamp();
        } else if (id === "loudnessComp") {
            PlaybackController.loudnessCompensation = !PlaybackController.loudnessCompensation;
        } else if (id === "nightDyn") {
            const cur = PlaybackController.nightDynamics;
            PlaybackController.nightDynamics = cur === "off" ? "gentle" : cur === "gentle" ? "night" : "off";
        } else if (id === "monoBass") {
            const hz = PlaybackController.monoBassHz;
            PlaybackController.monoBassHz = hz === 0 ? 80 : hz === 80 ? 120 : hz === 120 ? 160 : 0;
        } else if (id === "monitorInvert") {
            PlaybackController.monitorMode = PlaybackController.monitorMode === "invert" ? "stereo" : "invert";
        } else if (id === "toggleMono") {
            PlaybackController.monoDownmix = !PlaybackController.monoDownmix;
        } else if (id === "toggleSwapLR") {
            PlaybackController.swapChannels = !PlaybackController.swapChannels;
        } else if (id === "silenceSkip") {
            const cur = PlaybackController.silenceSkipMode;
            PlaybackController.silenceSkipMode = cur === "off" ? "edges" : cur === "edges" ? "all" : "off";
        } else if (id === "subsonic") {
            PlaybackController.subsonicFilter = !PlaybackController.subsonicFilter;
        } else if (id === "cdDeEmphasis") {
            PlaybackController.cdDeEmphasis = !PlaybackController.cdDeEmphasis;
        } else if (id === "tiltWarm") {
            PlaybackController.tiltDb = -2.0;
        } else if (id === "tiltBright") {
            PlaybackController.tiltDb = 2.0;
        } else if (id === "tiltFlat") {
            PlaybackController.tiltDb = 0.0;
        } else if (id === "resetDsp") {
            PlaybackController.resetAllDsp();
        } else if (id === "queueShuffle") {
            PlaybackController.shuffleUpNext();
        } else if (id === "queueSortBpm") {
            PlaybackController.sortUpNextByBpm(false);
        } else if (id === "queueReverse") {
            PlaybackController.reverseUpNext();
        } else if (id === "queueClear") {
            PlaybackController.clearUpNext();
        } else if (id === "queueCopyMd") {
            if (PlaybackController.hasTrack)
                UserLibrary.copyTracklistMarkdown(qsTr("Up Next Queue"), PlaybackController.queueTrackMetadata());
        } else if (id === "toggleAutoContinue") {
            PlaybackController.autoContinue = !PlaybackController.autoContinue;
        } else if (id === "queueSpread") {
            PlaybackController.spreadUpNextArtists();
        } else if (id === "queueDedup") {
            PlaybackController.deduplicateUpNext();
        } else if (id === "copyNowPlaying") {
            if (PlaybackController.hasTrack) {
                const txt = PlaybackController.artist !== ""
                    ? (PlaybackController.title + " — " + PlaybackController.artist)
                    : PlaybackController.title;
                AppSettings.copyToClipboard(txt);
            }
        } else if (id === "revealNowPlaying") {
            if (PlaybackController.hasTrack && PlaybackController.currentPath !== "")
                PlaybackController.showInExplorer(PlaybackController.currentPath);
        } else if (id === "dropBookmark") {
            if (PlaybackController.hasTrack)
                UserLibrary.addTrackBookmark(PlaybackController.currentPath, PlaybackController.position);
        } else if (id === "jumpChorus") {
            PlaybackController.jumpToChorusPreview();
        } else if (id.startsWith("scene:")) {
            PlaybackController.applyListeningScene(id.substring(6));
        } else if (id.startsWith("automix:")) {
            PlaybackController.startAutoMix(LibraryModel, id.substring(8), 30);
        } else if (id === "discovery") {
            PlaybackController.startDiscoveryShuffle(LibraryModel, 50);
        } else if (id === "luckyPick") {
            PlaybackController.playRandomTrackFromLibrary(LibraryModel);
        } else if (id === "sleep:15") {
            PlaybackController.setSleepTimer(15);
        } else if (id === "sleep:30") {
            PlaybackController.setSleepTimer(30);
        } else if (id === "sleep:track") {
            PlaybackController.setSleepTimer(-1);
        } else if (id === "sleep:off") {
            PlaybackController.setSleepTimer(0);
        } else if (id.startsWith("cal:")) {
            PlaybackController.playTestSignal(id.substring(4));
        } else if (id === "speed") {
            palette.toggleSpeedRequested();
        } else if (id === "speed100") {
            PlaybackController.speed = 1.0;
        } else if (id === "speed125") {
            PlaybackController.speed = 1.25;
        } else if (id === "speed150") {
            PlaybackController.speed = 1.5;
        } else if (id === "signalPath") {
            palette.toggleSignalPathRequested();
        } else if (id === "queue") {
            palette.toggleQueueRequested();
        } else if (id.startsWith("page:")) {
            palette.navigateRequested(id.substring(5));
        } else if (id === "toggleTheme") {
            AppSettings.theme = Theme.dark ? "light" : "dark";
        } else if (id === "toggleCompact") {
            AppSettings.compactList = !AppSettings.compactList;
        } else if (id === "toggleHideDups") {
            LibraryModel.hideDuplicates = !LibraryModel.hideDuplicates;
        } else if (id === "rescan") {
            LibraryModel.rescan();
        } else if (id === "importPlaylist") {
            palette.importPlaylistRequested();
        } else if (id === "scanLoudness") {
            LibraryModel.startLoudnessScan();
        } else if (id === "shortcuts") {
            palette.toggleShortcutsRequested();
        }
    }

    // Dim scrim & click-outside dismiss
    Rectangle {
        anchors.fill: parent
        color: Qt.rgba(0, 0, 0, Theme.dark ? 0.45 : 0.22)

        MouseArea {
            anchors.fill: parent
            onClicked: palette.closed()
        }
    }

    // Centered floating glass card (macOS Spotlight spring scale & settle)
    Item {
        id: card
        anchors.horizontalCenter: parent.horizontalCenter
        y: Math.max(56, Math.round(parent.height * 0.14))
        width: Math.min(620, parent.width - 2 * Theme.spacing.s32)
        height: Math.min(500, cardCol.implicitHeight + 2 * Theme.spacing.s12)
        transformOrigin: Item.Top
        scale: Motion.reduceMotion ? 1.0 : (0.95 + appear.value * 0.05)
        transform: Translate { y: Motion.reduceMotion ? 0 : (1.0 - appear.value) * -12 }

        Rectangle {
            anchors.fill: parent
            anchors.topMargin: Theme.spacing.s8
            radius: Theme.radius.r20
            color: Theme.color.shadow
            opacity: 0.45
            scale: 0.99
        }

        Material {
            anchors.fill: parent
            backdrop: palette.backdrop
            spec: Theme.material.thick
            radius: Theme.radius.r20
        }

        Column {
            id: cardCol
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: Theme.spacing.s12
            spacing: Theme.spacing.s8

            // Search input row
            Rectangle {
                width: parent.width
                height: 44
                radius: Theme.radius.r12
                color: Theme.color.surfaceSunken

                Icon {
                    id: searchIcon
                    anchors.left: parent.left
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.verticalCenter: parent.verticalCenter
                    name: "search"
                    size: 18
                    color: Theme.color.labelSecondary
                }

                TextInput {
                    id: input
                    anchors.left: searchIcon.right
                    anchors.leftMargin: Theme.spacing.s12
                    anchors.right: escHint.left
                    anchors.rightMargin: Theme.spacing.s8
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    verticalAlignment: Text.AlignVCenter
                    color: Theme.color.labelPrimary
                    selectionColor: Theme.color.fillSelected
                    selectedTextColor: Theme.color.labelPrimary
                    font.family: Fonts.uiFamily
                    font.pixelSize: Theme.typography.body.size
                    clip: true
                    text: palette.query
                    onTextChanged: {
                        palette.query = text;
                        palette.rebuildResults();
                    }

                    Keys.onEscapePressed: palette.closed()
                    Keys.onDownPressed: {
                        if (palette.results.length > 0)
                            palette.selectedIndex = (palette.selectedIndex + 1) % palette.results.length;
                    }
                    Keys.onUpPressed: {
                        if (palette.results.length > 0)
                            palette.selectedIndex = (palette.selectedIndex - 1 + palette.results.length) % palette.results.length;
                    }
                    Keys.onReturnPressed: {
                        if (palette.selectedIndex >= 0 && palette.selectedIndex < palette.results.length)
                            palette.executeItem(palette.results[palette.selectedIndex]);
                    }
                    Keys.onEnterPressed: {
                        if (palette.selectedIndex >= 0 && palette.selectedIndex < palette.results.length)
                            palette.executeItem(palette.results[palette.selectedIndex]);
                    }
                }

                Label {
                    anchors.left: input.left
                    anchors.verticalCenter: parent.verticalCenter
                    visible: input.text === ""
                    text: qsTr("Search songs (Pinyin / Romaji) or run a command…")
                    textStyle: Theme.typography.body
                    color: Theme.color.labelTertiary
                }

                Label {
                    id: escHint
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.spacing.s12
                    anchors.verticalCenter: parent.verticalCenter
                    text: "ESC"
                    textStyle: Theme.typography.micro
                    color: Theme.color.labelTertiary
                }
            }

            // Results list
            Column {
                width: parent.width
                spacing: Theme.spacing.s2

                Repeater {
                    model: palette.results

                    delegate: Rectangle {
                        id: rowItem
                        required property int index
                        required property var modelData
                        readonly property bool selected: rowItem.index === palette.selectedIndex

                        width: cardCol.width
                        height: 44
                        radius: Theme.radius.r10
                        color: selected ? Theme.color.fillSelected
                            : rowArea.containsMouse ? Theme.color.fillHover : "transparent"

                        Behavior on color {
                            ColorAnimation {
                                duration: Motion.reduceMotion ? 0 : Motion.durationMicro
                                easing.type: Easing.BezierSpline
                                easing.bezierCurve: Motion.easeStandard
                            }
                        }

                        Artwork {
                            id: songThumb
                            visible: rowItem.modelData.kind === "song"
                            anchors.left: parent.left
                            anchors.leftMargin: Theme.spacing.s12
                            anchors.verticalCenter: parent.verticalCenter
                            width: 30
                            height: 30
                            radius: Theme.radius.r6
                            source: rowItem.modelData.artwork ? rowItem.modelData.artwork : ""
                        }

                        Icon {
                            id: cmdIcon
                            visible: rowItem.modelData.kind !== "song"
                            anchors.left: parent.left
                            anchors.leftMargin: Theme.spacing.s12
                            anchors.verticalCenter: parent.verticalCenter
                            name: rowItem.modelData.icon ? rowItem.modelData.icon : "smart"
                            size: 18
                            color: rowItem.selected ? Theme.color.accent : Theme.color.labelSecondary
                        }

                        Column {
                            anchors.left: rowItem.modelData.kind === "song" ? songThumb.right : cmdIcon.right
                            anchors.leftMargin: Theme.spacing.s12
                            anchors.right: trailingHint.left
                            anchors.rightMargin: Theme.spacing.s12
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 1

                            Label {
                                width: parent.width
                                text: rowItem.modelData.title
                                family: rowItem.modelData.titleFont ? rowItem.modelData.titleFont : ""
                                textStyle: rowItem.selected ? Theme.typography.calloutStrong : Theme.typography.callout
                                color: rowItem.selected ? Theme.color.accent : Theme.color.labelPrimary
                            }
                            Label {
                                width: parent.width
                                visible: rowItem.modelData.kind === "song" && rowItem.modelData.subtitle !== ""
                                text: rowItem.modelData.subtitle
                                textStyle: Theme.typography.caption
                                color: Theme.color.labelSecondary
                            }
                        }

                        Label {
                            id: trailingHint
                            anchors.right: parent.right
                            anchors.rightMargin: Theme.spacing.s12
                            anchors.verticalCenter: parent.verticalCenter
                            text: rowItem.modelData.kind === "song"
                                ? qsTr("Play")
                                : (rowItem.modelData.subtitle ? rowItem.modelData.subtitle : "")
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelTertiary
                        }

                        MouseArea {
                            id: rowArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onEntered: palette.selectedIndex = rowItem.index
                            onClicked: palette.executeItem(rowItem.modelData)
                        }
                    }
                }

                Label {
                    width: parent.width
                    height: 52
                    visible: palette.results.length === 0
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    text: qsTr("No matching songs or commands")
                    textStyle: Theme.typography.callout
                    color: Theme.color.labelSecondary
                }
            }
        }
    }
}
