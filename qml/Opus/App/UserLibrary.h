// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtCore/QHash>
#include <QtCore/QObject>
#include <QtCore/QSet>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QUrl>
#include <QtCore/QVariantList>
#include <QtCore/QVariantMap>
#include <QtQml/qqmlregistration.h>

#include <cstdint>

namespace opus::ui {

/// Precious user data (loved tracks, playlists and play counts), kept separate from the rebuildable
/// library cache in user.json (transitioning to user.db in M1, ADR-0003). Atomic writes via QSaveFile.
/// [thread: ui]
class UserLibrary : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(int lovedCount READ lovedCount NOTIFY lovedChanged)
    /// Bumped whenever the loved set changes so QML bindings to isLoved() re-evaluate.
    Q_PROPERTY(int revision READ revision NOTIFY lovedChanged)
    /// User playlists as maps: { id, name, count }.
    Q_PROPERTY(QVariantList playlists READ playlists NOTIFY playlistsChanged)
    /// User-saved smart views as maps: { id, name, filter, quickFilter, sortBy, sortDescending }.
    Q_PROPERTY(QVariantList savedViews READ savedViews NOTIFY savedViewsChanged)
    /// Saved Internet Radio stations as maps: { id, name, url, genre }.
    Q_PROPERTY(QVariantList radioStations READ radioStations NOTIFY radioStationsChanged)
    /// Subscribed Podcast RSS feeds as maps: { id, title, url, author }.
    Q_PROPERTY(QVariantList podcastFeeds READ podcastFeeds NOTIFY podcastFeedsChanged)
    /// Saved network music servers (Subsonic/Navidrome, Jellyfin/Emby, WebDAV/AList) as maps:
    /// { id, name, kind, url, username, secret }.
    Q_PROPERTY(QVariantList networkSources READ networkSources NOTIFY networkSourcesChanged)
    /// Cumulative listening insights: { totalPlays, uniquePlayed, lovedCount, ratedCount }.
    Q_PROPERTY(QVariantMap listeningStats READ listeningStats NOTIFY playCountChanged)

public:
    explicit UserLibrary(QObject* parent = nullptr);

    /// Redirects persistence to `path` and reloads state from it (for unit tests).
    static void setFilePathForTests(const QString& path);
    /// Fast lookup for C++ models (LibraryModel) without holding a QObject pointer.
    [[nodiscard]] static bool pathIsLoved(const QString& path);
    /// Play count of `path` (static helper for PlaybackController / File Info).
    [[nodiscard]] static int trackPlayCount(const QString& path);
    /// Normalized track keys ordered by most recently played first.
    [[nodiscard]] static QStringList recentHistoryPaths();
    /// Normalized track path keys of playlist `id`, in user order.
    Q_INVOKABLE [[nodiscard]] static QStringList playlistTracks(const QString& id);
    Q_INVOKABLE [[nodiscard]] bool playlistContainsTrack(const QString& id, const QString& path) const;
    Q_INVOKABLE [[nodiscard]] int trackPlaylistCount(const QString& path) const;
    /// Per-track lyric sync offset in milliseconds (0 when unset).
    [[nodiscard]] static int trackLyricOffsetMs(const QString& path);
    static void setTrackLyricOffsetMs(const QString& path, int offsetMs);
    /// Per-track bound external .lrc path (empty when unset; never writes into user music folders).
    [[nodiscard]] static QString trackCustomLyricPath(const QString& path);
    static void setTrackCustomLyricPath(const QString& path, const QString& lrcPath);
    /// Per-track remembered playback speed (1.0 when unset) and pitch shift in semitones (0.0 when unset).
    [[nodiscard]] static double trackSpeed(const QString& path);
    [[nodiscard]] static double trackPitchSemitones(const QString& path);
    static void setTrackSpeedPitch(const QString& path, double speed, double pitchSemitones);
    /// Per-track bound local MV video file + sync offset (read-only; never touches user folders).
    [[nodiscard]] static QString trackCustomVideoPath(const QString& path);
    [[nodiscard]] static int trackCustomVideoOffsetMs(const QString& path);
    static void setTrackCustomVideo(const QString& path, const QString& videoPath, int offsetMs = 0);
    /// Per-track user-marked Kiai climax intervals `[startSec, endSec)` sorted & merged ascending.
    [[nodiscard]] static std::vector<std::pair<double, double>> trackKiaiIntervals(const QString& path);
    static void addTrackKiaiInterval(const QString& path, double startSec, double endSec);
    static void removeTrackKiaiInterval(const QString& path, double startSec);
    static void clearTrackKiaiIntervals(const QString& path);
    /// Per-track 1..5 star rating (0 = unrated; static helper for LibraryModel smart filters).
    [[nodiscard]] static int trackRatingValue(const QString& path);
    [[nodiscard]] static int trackPlayCountValue(const QString& path);
    [[nodiscard]] static bool groupIsLoved(const QString& kind, const QString& key);

    /// Read-only in-app metadata override for a track (never modifies files on disk).
    struct TrackMetaOverrideData {
        QString title;
        QString artist;
        QString album;
        double bpm = 0.0;
        [[nodiscard]] bool isEmpty() const {
            return title.isEmpty() && artist.isEmpty() && album.isEmpty() && bpm <= 0.0;
        }
    };
    [[nodiscard]] static bool hasMetadataOverrides();
    [[nodiscard]] static TrackMetaOverrideData trackMetaOverrideData(const QString& path);
    /// Cached local custom cover image path for `path` (never modifies user audio files).
    [[nodiscard]] static QString trackCustomArtworkPath(const QString& path);
    static void setTrackCustomArtworkPath(const QString& path, const QString& coverPath);
    /// Cached artist bio/country/years/tags/portrait for `artistName`.
    [[nodiscard]] static QVariantMap artistInfoRecord(const QString& artistName);
    static void setArtistInfoRecord(const QString& artistName, const QVariantMap& info);

    /// Cached metadata for an online track recorded in play history (`online://<pluginId>/<trackId>`).
    struct OnlineTrackData {
        QString key;
        QString pluginId;
        QString trackId;
        QString title;
        QString artist;
        QString album;
        QString coverUrl;
        QString source;
        double duration = 0.0;
        QString metaJson;
    };
    [[nodiscard]] static QString makeOnlineTrackKey(const QVariantMap& track);
    [[nodiscard]] static bool hasOnlineTrackData(const QString& key);
    [[nodiscard]] static OnlineTrackData onlineTrackData(const QString& key);
    [[nodiscard]] static QStringList onlineTrackKeys();
    /// Synchronizes known live library paths for accurate playlist counts and automatically
    /// relinks local tracks whose parent folder/drive moved (e.g. D:/Music -> E:/Music).
    /// Returns the number of distinct stale track keys successfully relinked.
    static int syncWithLibraryPaths(const QStringList& livePaths);

    [[nodiscard]] int lovedCount() const;
    [[nodiscard]] int revision() const { return m_revision; }
    [[nodiscard]] QVariantList playlists() const;
    [[nodiscard]] QVariantList savedViews() const;
    [[nodiscard]] QVariantList radioStations() const;
    [[nodiscard]] QVariantList podcastFeeds() const;
    [[nodiscard]] QVariantList networkSources() const;
    [[nodiscard]] QVariantMap listeningStats() const;
    /// Windowed listening insights: `days <= 0` for all time, `7` for weekly, `30` for monthly.
    Q_INVOKABLE [[nodiscard]] QVariantMap listeningStatsForDays(int days) const;
    Q_INVOKABLE void copyListeningRecap(const QVariantList& topTracks) const;
    Q_INVOKABLE void copyListeningRecapForDays(int days, const QVariantList& topTracks) const;
    /// Exports timestamped listening history to an RFC 4180 UTF-8 CSV file (newest first).
    Q_INVOKABLE bool exportListeningHistoryCsv(const QUrl& fileUrl,
                                               const QVariantList& trackMetadata = {}) const;
    /// Records a play event at a specific UTC epoch timestamp (ms) for deterministic unit tests.
    void recordPlayAtForTests(const QString& path, qint64 playedAtMs);

    Q_INVOKABLE [[nodiscard]] bool isLoved(const QString& path) const;
    Q_INVOKABLE void toggleLove(const QString& path);
    Q_INVOKABLE [[nodiscard]] int trackRating(const QString& path) const;
    Q_INVOKABLE void setTrackRating(const QString& path, int stars);
    Q_INVOKABLE [[nodiscard]] bool isGroupLoved(const QString& kind, const QString& key) const;
    Q_INVOKABLE void toggleGroupLove(const QString& kind, const QString& key);
    Q_INVOKABLE [[nodiscard]] QVariantMap trackMetaOverride(const QString& path) const;
    Q_INVOKABLE void setTrackMetaOverride(const QString& path, const QString& title, const QString& artist,
                                          const QString& album, double bpm);
    Q_INVOKABLE void clearTrackMetaOverride(const QString& path);
    Q_INVOKABLE void recordPlay(const QString& path);
    Q_INVOKABLE QString recordOnlinePlay(const QVariantMap& track);
    Q_INVOKABLE [[nodiscard]] QVariantMap onlineTrackMeta(const QString& key) const;
    Q_INVOKABLE [[nodiscard]] int playCount(const QString& path) const;
    Q_INVOKABLE [[nodiscard]] int lyricOffsetMs(const QString& path) const;
    Q_INVOKABLE void setLyricOffsetMs(const QString& path, int offsetMs);
    Q_INVOKABLE [[nodiscard]] QString customLyricPath(const QString& path) const;
    Q_INVOKABLE void setCustomLyricPath(const QString& path, const QString& lrcPath);
    Q_INVOKABLE [[nodiscard]] QString customArtworkPath(const QString& path) const;
    Q_INVOKABLE void setCustomArtworkPath(const QString& path, const QString& coverPath);
    Q_INVOKABLE void clearCustomArtwork(const QString& path);
    Q_INVOKABLE [[nodiscard]] QVariantMap artistInfo(const QString& artistName) const;
    Q_INVOKABLE void setArtistInfo(const QString& artistName, const QVariantMap& info);
    Q_INVOKABLE void clearArtistInfo(const QString& artistName);

    Q_INVOKABLE QString createPlaylist(const QString& name, const QStringList& initialTracks = {});
    Q_INVOKABLE void renamePlaylist(const QString& id, const QString& name);
    Q_INVOKABLE void deletePlaylist(const QString& id);
    Q_INVOKABLE void addTrackToPlaylist(const QString& id, const QString& path);
    /// Batch-appends normalized unique track paths to playlist `id`. Returns number of tracks added.
    Q_INVOKABLE int addTracksToPlaylist(const QString& id, const QStringList& paths);
    /// Permanently reverses track order of playlist `id`.
    Q_INVOKABLE bool reversePlaylist(const QString& id);
    /// Permanently Fisher-Yates shuffles track order of playlist `id` (`seed == 0` uses random seed).
    Q_INVOKABLE bool shufflePlaylist(const QString& id, quint64 seed = 0);
    /// Clones playlist `id` (with all tracks in order) into a new playlist and returns its id.
    Q_INVOKABLE QString duplicatePlaylist(const QString& id, const QString& copySuffix = {});
    Q_INVOKABLE void removeTrackFromPlaylist(const QString& id, const QString& path);
    Q_INVOKABLE void moveTrackInPlaylist(const QString& id, const QString& path, int delta);
    /// Removes duplicate path entries and same-song copies (by `audioHash` or `title + artist`
    /// within 3 s, preferring lossless / larger files) from playlist `id`. Returns removed count.
    Q_INVOKABLE int deduplicatePlaylist(const QString& id, const QVariantList& trackMetadata = {});
    /// Permanently reorders tracks in playlist `id` to match `orderedPaths`, preserving any
    /// unlisted playlist entries at the end so tracks are never dropped.
    Q_INVOKABLE bool reorderPlaylist(const QString& id, const QStringList& orderedPaths);
    /// Removes all missing/deleted local track references from playlist `id`. Returns removed count.
    Q_INVOKABLE int pruneMissingPlaylistTracks(const QString& id);
    /// Imports a UTF-8 .m3u / .m3u8 file as a new playlist; returns { id, name, count } (empty on error).
    Q_INVOKABLE QVariantMap importPlaylistM3u8(const QUrl& fileUrl);
    /// Imports playlists, star ratings, loved flags, and play counts from Apple Music / iTunes
    /// Library XML, XSPF (.xspf), PLS (.pls), or M3U/M3U8 (strictly read-only).
    /// Returns `{ ok, format, playlistsImported, tracksRated, tracksLoved, playCountsMerged, error }`.
    Q_INVOKABLE QVariantMap importThirdPartyLibrary(const QUrl& fileUrl);
    /// Exports playlist `id` to a UTF-8 .m3u8 file; optional `trackMetadata` supplies
    /// titles/artists/durations.
    Q_INVOKABLE bool exportPlaylistM3u8(const QString& id, const QUrl& fileUrl,
                                        const QVariantList& trackMetadata = {});
    /// Exports playlist `id` to standard UTF-8 XSPF 1.0 XML (`.xspf`, VLC / foobar2000 compatible).
    Q_INVOKABLE bool exportPlaylistXspf(const QString& id, const QUrl& fileUrl,
                                        const QVariantList& trackMetadata = {});
    /// Copies a formatted Markdown tracklist for `title` and `trackMetadata` to the clipboard.
    Q_INVOKABLE void copyTracklistMarkdown(const QString& title, const QVariantList& trackMetadata) const;
    /// Saves the active search / smart filter / sort combination as a pinned sidebar Smart View.
    Q_INVOKABLE QString saveSmartView(const QString& name, const QString& filter, const QString& quickFilter,
                                      const QString& sortBy, bool sortDescending);
    Q_INVOKABLE void deleteSmartView(const QString& id);
    /// Saves an HTTP(S) Internet Radio station to user.db; returns its id (empty if URL invalid).
    Q_INVOKABLE QString addRadioStation(const QString& name, const QString& url, const QString& genre = {});
    Q_INVOKABLE void removeRadioStation(const QString& id);
    /// Subscribes to an HTTP(S) Podcast RSS feed in user.db; returns its id (empty if URL invalid).
    Q_INVOKABLE QString addPodcastFeed(const QString& title, const QString& url, const QString& author = {});
    Q_INVOKABLE void removePodcastFeed(const QString& id);
    /// Saves a network music server (kind: "subsonic", "jellyfin", or "webdav") in user.db.
    Q_INVOKABLE QString addNetworkSource(const QString& name, const QString& kind, const QString& url,
                                         const QString& username = {}, const QString& secret = {});
    Q_INVOKABLE void removeNetworkSource(const QString& id);
    /// Personal tags per track (FEATURE_MATRIX §6; stored in user.db, searchable via `tag:` or `#tag`).
    [[nodiscard]] static std::string trackTagsJoinedLower(const QString& path);
    Q_INVOKABLE [[nodiscard]] QStringList trackTags(const QString& path) const;
    Q_INVOKABLE void addTrackTag(const QString& path, const QString& tag);
    /// Batch-adds a normalized personal `#tag` to every path in `paths`. Returns count newly tagged.
    Q_INVOKABLE int addTagToTracks(const QStringList& paths, const QString& tag);
    Q_INVOKABLE void removeTrackTag(const QString& path, const QString& tag);
    Q_INVOKABLE [[nodiscard]] QStringList allTags() const;
    /// Timestamped practice / reference bookmarks for `path`: [{ position, label }] sorted ascending.
    Q_INVOKABLE [[nodiscard]] QVariantList trackBookmarks(const QString& path) const;
    Q_INVOKABLE void addTrackBookmark(const QString& path, double positionSec, const QString& label = {});
    Q_INVOKABLE void removeTrackBookmark(const QString& path, double positionSec);
    /// User-marked custom Kiai climax intervals for `path`: [{ start, end }] sorted ascending.
    Q_INVOKABLE [[nodiscard]] QVariantList trackKiai(const QString& path) const;
    Q_INVOKABLE void addTrackKiai(const QString& path, double startSec, double endSec);
    Q_INVOKABLE void removeTrackKiai(const QString& path, double startSec);
    Q_INVOKABLE void clearTrackKiai(const QString& path);
    /// User-saved custom PEQ presets stored in Equalizer APO text format: [{ name, apoText }].
    Q_INVOKABLE [[nodiscard]] QVariantList eqPresets() const;
    Q_INVOKABLE bool saveEqPreset(const QString& name, const QString& apoText);
    Q_INVOKABLE void deleteEqPreset(const QString& name);

    /// Exports all user data (loved, playlists, smart views, play stats, lyric offsets, per-track
    /// speed/pitch) to a portable UTF-8 JSON backup file.
    Q_INVOKABLE bool exportBackupJson(const QUrl& fileUrl) const;
    /// Restores/merges user data from a JSON backup file into user.db.
    Q_INVOKABLE bool importBackupJson(const QUrl& fileUrl);
    /// Re-links user data whose old audio file path no longer exists on disk to unambiguous moved
    /// files found in `libraryPaths` (matches `parent/filename` first, then unique `filename`).
    /// Returns `{ relinkedCount, missingCount }`.
    Q_INVOKABLE QVariantMap relinkMissingTracks(const QStringList& libraryPaths);

signals:
    void lovedChanged();
    void playCountChanged();
    void playlistsChanged();
    void playlistImported(const QString& id, const QString& name);
    void savedViewsChanged();
    void radioStationsChanged();
    void podcastFeedsChanged();
    void networkSourcesChanged();
    void metadataOverridesChanged();

private:
    int m_revision = 0;
};

} // namespace opus::ui
