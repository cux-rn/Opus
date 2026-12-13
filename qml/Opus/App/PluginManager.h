// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtCore/QHash>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QSet>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QThreadPool>
#include <QtCore/QVariantList>
#include <QtCore/QVariantMap>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <functional>
#include <memory>
#include <vector>

class QJSEngine;

namespace opus::audio {
class PlayOrder;
}

namespace opus::ui {

class AppSettings;
class LibraryModel;
class LyricsModel;
class PlaybackController;
class UserLibrary;

/// Permission-gated sandboxed plugin host supporting both JavaScript extensions (`QJSEngine`) and
/// strictly read-only native audio container plugins (C ABI v1, ADR-0004).
/// Discovers plugins in `%APPDATA%/Opus/plugins/<id>/manifest.json`. Every plugin is disabled
/// until explicitly enabled by the user after reviewing its requested permission badges:
///   - `playback.read`    : inspect active track & playback state
///   - `playback.control` : play/pause, next/prev, seek, speed, volume
///   - `library.read`     : search loaded catalog (read-only)
///   - `settings.read`    : read theme & UI language
///   - `network`          : opt-in HTTP(S) requests via Opus's configured proxy
///   - `storage`          : isolated per-plugin JSON key-value store
///   - `audio.container`  : load read-only native audio container shared library (ADR-0004)
/// Supports lifecycle hooks (`onLoad`, `onUnload`, `onTrackChanged`) and provider hooks
/// (`searchLyrics`, `searchMetadata`, `importPlaylist`).
/// [thread: ui]
class PluginManager : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_MOC_INCLUDE("LyricsModel.h")
    Q_MOC_INCLUDE("PlaybackController.h")

    Q_PROPERTY(QString pluginsDirectory READ pluginsDirectory CONSTANT)
    /// Discovered plugins: { id, name, version, author, description, permissions, extensions, enabled,
    /// loaded, error }.
    Q_PROPERTY(QVariantList plugins READ plugins NOTIFY pluginsChanged)
    Q_PROPERTY(int enabledCount READ enabledCount NOTIFY pluginsChanged)
    /// File extensions currently provided by enabled native audio container plugins (e.g. [".foo"]).
    Q_PROPERTY(QStringList containerExtensions READ containerExtensions NOTIFY pluginsChanged)
    /// True when at least one enabled plugin exports `searchTracks(query)` for online track streaming.
    Q_PROPERTY(bool hasOnlineTrackPlugins READ hasOnlineTrackPlugins NOTIFY pluginsChanged)
    /// Enabled online track search plugins (`[{ id, name }]`) for platform filter chips.
    Q_PROPERTY(QVariantList onlineTrackSources READ onlineTrackSources NOTIFY pluginsChanged)
    Q_PROPERTY(bool onlineTracksSearching READ onlineTracksSearching NOTIFY onlineTracksChanged)
    Q_PROPERTY(bool onlineTrackResolving READ onlineTrackResolving NOTIFY onlineTracksChanged)
    Q_PROPERTY(QVariantList onlineTrackResults READ onlineTrackResults NOTIFY onlineTracksChanged)
    Q_PROPERTY(QString onlineTracksError READ onlineTracksError NOTIFY onlineTracksChanged)
    Q_PROPERTY(QString onlineSearchType READ onlineSearchType NOTIFY onlineTracksChanged)
    Q_PROPERTY(QString onlineSearchKeyword READ onlineSearchKeyword NOTIFY onlineTracksChanged)
    Q_PROPERTY(bool onlineSearchCanLoadMore READ onlineSearchCanLoadMore NOTIFY onlineTracksChanged)
    Q_PROPERTY(QVariantList onlineArtistResults READ onlineArtistResults NOTIFY onlineTracksChanged)
    Q_PROPERTY(QVariantList onlineAlbumResults READ onlineAlbumResults NOTIFY onlineTracksChanged)
    Q_PROPERTY(QVariantList onlinePlaylistResults READ onlinePlaylistResults NOTIFY onlineTracksChanged)
    Q_PROPERTY(QStringList onlineSearchHistory READ onlineSearchHistory NOTIFY onlineSearchHistoryChanged)
    Q_PROPERTY(
        QVariantList onlineSearchSuggestions READ onlineSearchSuggestions NOTIFY onlineSuggestionsChanged)
    Q_PROPERTY(QStringList onlineHotKeywords READ onlineHotKeywords NOTIFY onlineHotKeywordsChanged)
    Q_PROPERTY(bool onlineArtistOpen READ onlineArtistOpen NOTIFY onlineArtistChanged)
    Q_PROPERTY(bool onlineArtistLoading READ onlineArtistLoading NOTIFY onlineArtistChanged)
    Q_PROPERTY(QVariantMap activeOnlineArtist READ activeOnlineArtist NOTIFY onlineArtistChanged)
    Q_PROPERTY(QVariantList activeOnlineArtistTracks READ activeOnlineArtistTracks NOTIFY onlineArtistChanged)
    Q_PROPERTY(QVariantList activeOnlineArtistAlbums READ activeOnlineArtistAlbums NOTIFY onlineArtistChanged)
    Q_PROPERTY(QString onlineArtistError READ onlineArtistError NOTIFY onlineArtistChanged)
    Q_PROPERTY(QString onlineArtistSongsOrder READ onlineArtistSongsOrder NOTIFY onlineArtistChanged)
    Q_PROPERTY(bool onlineArtistSongsCanLoadMore READ onlineArtistSongsCanLoadMore NOTIFY onlineArtistChanged)
    Q_PROPERTY(bool onlineArtistSongsLoadingMore READ onlineArtistSongsLoadingMore NOTIFY onlineArtistChanged)
    Q_PROPERTY(
        bool onlineArtistAlbumsCanLoadMore READ onlineArtistAlbumsCanLoadMore NOTIFY onlineArtistChanged)
    Q_PROPERTY(
        bool onlineArtistAlbumsLoadingMore READ onlineArtistAlbumsLoadingMore NOTIFY onlineArtistChanged)
    Q_PROPERTY(QString onlineArtistSearchKeyword READ onlineArtistSearchKeyword NOTIFY onlineArtistChanged)
    Q_PROPERTY(bool onlineArtistSearchLoading READ onlineArtistSearchLoading NOTIFY onlineArtistChanged)
    Q_PROPERTY(
        QVariantList onlineArtistSearchResults READ onlineArtistSearchResults NOTIFY onlineArtistChanged)
    Q_PROPERTY(bool onlineAlbumOpen READ onlineAlbumOpen NOTIFY onlineAlbumChanged)
    Q_PROPERTY(bool onlineAlbumLoading READ onlineAlbumLoading NOTIFY onlineAlbumChanged)
    Q_PROPERTY(QVariantMap activeOnlineAlbum READ activeOnlineAlbum NOTIFY onlineAlbumChanged)
    Q_PROPERTY(QVariantList activeOnlineAlbumTracks READ activeOnlineAlbumTracks NOTIFY onlineAlbumChanged)
    Q_PROPERTY(QString onlineAlbumError READ onlineAlbumError NOTIFY onlineAlbumChanged)
    Q_PROPERTY(bool pluginActionRunning READ pluginActionRunning NOTIFY pluginActionChanged)
    Q_PROPERTY(QString pluginActionPluginId READ pluginActionPluginId NOTIFY pluginActionChanged)
    Q_PROPERTY(bool pluginActionOk READ pluginActionOk NOTIFY pluginActionChanged)
    Q_PROPERTY(QString pluginActionMessage READ pluginActionMessage NOTIFY pluginActionChanged)
    Q_PROPERTY(bool onlineDownloading READ onlineDownloading NOTIFY onlineDownloadChanged)
    Q_PROPERTY(double onlineDownloadProgress READ onlineDownloadProgress NOTIFY onlineDownloadChanged)
    Q_PROPERTY(QString onlineDownloadTitle READ onlineDownloadTitle NOTIFY onlineDownloadChanged)
    Q_PROPERTY(QString onlineDownloadArtist READ onlineDownloadArtist NOTIFY onlineDownloadChanged)
    Q_PROPERTY(QString onlineDownloadStatus READ onlineDownloadStatus NOTIFY onlineDownloadChanged)
    Q_PROPERTY(QString onlineDownloadPath READ onlineDownloadPath NOTIFY onlineDownloadChanged)
    Q_PROPERTY(bool onlineDownloadOk READ onlineDownloadOk NOTIFY onlineDownloadChanged)
    /// Monotonically incremented whenever a download finishes so QML downloaded badges refresh.
    Q_PROPERTY(int downloadedCatalogVersion READ downloadedCatalogVersion NOTIFY onlineDownloadChanged)
    /// True when at least one enabled plugin exports `listAccountPlaylists()`.
    Q_PROPERTY(bool hasAccountPlaylistPlugins READ hasAccountPlaylistPlugins NOTIFY pluginsChanged)
    Q_PROPERTY(bool accountPlaylistsLoading READ accountPlaylistsLoading NOTIFY accountPlaylistsChanged)
    Q_PROPERTY(QVariantList accountPlaylists READ accountPlaylists NOTIFY accountPlaylistsChanged)
    Q_PROPERTY(QString accountPlaylistsError READ accountPlaylistsError NOTIFY accountPlaylistsChanged)
    /// Per-plugin cloud account errors (`[{ pluginId, pluginName, error }]`) so partial auth failures stay
    /// visible.
    Q_PROPERTY(QVariantList accountPlaylistErrors READ accountPlaylistErrors NOTIFY accountPlaylistsChanged)
    Q_PROPERTY(bool accountPlaylistTracksLoading READ accountPlaylistTracksLoading NOTIFY
                   accountPlaylistTracksChanged)
    Q_PROPERTY(
        QVariantList accountPlaylistTracks READ accountPlaylistTracks NOTIFY accountPlaylistTracksChanged)
    Q_PROPERTY(QString activeCloudPlaylistId READ activeCloudPlaylistId NOTIFY accountPlaylistTracksChanged)
    Q_PROPERTY(
        QString activeCloudPlaylistName READ activeCloudPlaylistName NOTIFY accountPlaylistTracksChanged)
    Q_PROPERTY(
        QString activeCloudPlaylistSource READ activeCloudPlaylistSource NOTIFY accountPlaylistTracksChanged)
    Q_PROPERTY(
        QString activeCloudPlaylistCover READ activeCloudPlaylistCover NOTIFY accountPlaylistTracksChanged)
    Q_PROPERTY(QString activeCloudPlaylistPluginId READ activeCloudPlaylistPluginId NOTIFY
                   accountPlaylistTracksChanged)
    Q_PROPERTY(
        bool activeCloudPlaylistEditable READ activeCloudPlaylistEditable NOTIFY accountPlaylistTracksChanged)
    /// Metadata of the currently streaming online plugin track (`{ pluginId, id, title, artist, ... }`),
    /// empty for local files.
    Q_PROPERTY(QVariantMap activeOnlineTrack READ activeOnlineTrack NOTIFY activeOnlineTrackChanged)
    /// Canonical `online://<pluginId>/<trackId>` key of `activeOnlineTrack` (for highlighting in History /
    /// Most Played).
    Q_PROPERTY(QString activeOnlineTrackKey READ activeOnlineTrackKey NOTIFY activeOnlineTrackChanged)
    /// Upcoming tracks in the active cloud/online playback queue (formatted for QueuePanel).
    Q_PROPERTY(QVariantList onlineUpNext READ onlineUpNext NOTIFY onlineQueueChanged)
    Q_PROPERTY(double onlineUpNextDurationSeconds READ onlineUpNextDurationSeconds NOTIFY onlineQueueChanged)
    Q_PROPERTY(int onlineQueueCount READ onlineQueueCount NOTIFY onlineQueueChanged)
    /// Monotonically incremented whenever cloud liked track IDs update so QML heart icons reactively refresh.
    Q_PROPERTY(int cloudLikesVersion READ cloudLikesVersion NOTIFY cloudLikesChanged)
    Q_PROPERTY(bool cloudActionRunning READ cloudActionRunning NOTIFY cloudActionChanged)
    Q_PROPERTY(bool cloudActionOk READ cloudActionOk NOTIFY cloudActionChanged)
    Q_PROPERTY(QString cloudActionMessage READ cloudActionMessage NOTIFY cloudActionChanged)
    /// Disk usage stats across all Opus caches (`thumbsBytes`, `remoteCoversBytes`, `streamsBytes`,
    /// `cloudBytes`, `mvBytes`, `totalBytes`, ...).
    Q_PROPERTY(QVariantMap cacheStats READ cacheStats NOTIFY cacheStatsChanged)
    /// True when at least one enabled plugin exports `resolveTrackMv(query)` for online MV video backdrops.
    Q_PROPERTY(bool hasOnlineMvPlugins READ hasOnlineMvPlugins NOTIFY pluginsChanged)
    Q_PROPERTY(bool onlineMvLoading READ onlineMvLoading NOTIFY onlineMvChanged)
    Q_PROPERTY(double onlineMvProgress READ onlineMvProgress NOTIFY onlineMvChanged)
    Q_PROPERTY(QString onlineMvStatus READ onlineMvStatus NOTIFY onlineMvChanged)
    Q_PROPERTY(QString onlineMvError READ onlineMvError NOTIFY onlineMvChanged)
    Q_PROPERTY(bool onlineMvActive READ onlineMvActive NOTIFY onlineMvChanged)

public:
    struct PluginInfo {
        QString id;
        QString name;
        QString version;
        QString author;
        QString description;
        QString entryFile;
        QString nativeContainer;
        QString dirPath;
        QStringList permissions;
        QStringList containerExtensions;
        QVariantList settingsSchema;
        QVariantList actionsSchema;
        bool enabled = false;
        bool loaded = false;
        QString error;
    };

    explicit PluginManager(QObject* parent = nullptr);
    ~PluginManager() override;

    /// Redirects plugin discovery & enabled-list persistence to a temporary directory (unit tests).
    static void setPluginsDirForTests(const QString& dirPath);

    /// Fast pre-scan loader for enabled native `audio.container` plugins (zero QJSEngine overhead),
    /// safe to call before initial LibraryModel rescan or headless playback restore.
    static void preloadEnabledContainerPlugins();

    /// Wires live app singletons for runtime plugin API calls and `onTrackChanged` events.
    void attachHost(PlaybackController* playback, LibraryModel* library, AppSettings* settings,
                    UserLibrary* userLibrary = nullptr, QObject* lyrics = nullptr);

    [[nodiscard]] QString pluginsDirectory() const;
    /// The same folder, for code without a PluginManager (PluginCatalog installs into it).
    [[nodiscard]] static QString directoryPath();
    [[nodiscard]] QVariantList plugins() const;
    [[nodiscard]] int enabledCount() const;
    [[nodiscard]] QStringList containerExtensions() const;
    [[nodiscard]] bool hasOnlineTrackPlugins() const;
    [[nodiscard]] QVariantList onlineTrackSources() const;
    [[nodiscard]] bool onlineTracksSearching() const { return m_onlineTracksSearching; }
    [[nodiscard]] bool onlineTrackResolving() const { return m_onlineTrackResolving; }
    [[nodiscard]] QVariantList onlineTrackResults() const { return m_onlineTrackResults; }
    [[nodiscard]] QString onlineTracksError() const { return m_onlineTracksError; }
    [[nodiscard]] QString onlineSearchType() const { return m_onlineSearchType; }
    [[nodiscard]] QString onlineSearchKeyword() const { return m_onlineSearchKeyword; }
    [[nodiscard]] bool onlineSearchCanLoadMore() const { return m_onlineSearchCanLoadMore; }
    [[nodiscard]] QVariantList onlineArtistResults() const { return m_onlineArtistResults; }
    [[nodiscard]] QVariantList onlineAlbumResults() const { return m_onlineAlbumResults; }
    [[nodiscard]] QVariantList onlinePlaylistResults() const { return m_onlinePlaylistResults; }
    [[nodiscard]] QStringList onlineSearchHistory() const { return m_onlineSearchHistory; }
    [[nodiscard]] QVariantList onlineSearchSuggestions() const { return m_onlineSearchSuggestions; }
    [[nodiscard]] QStringList onlineHotKeywords() const { return m_onlineHotKeywords; }
    [[nodiscard]] bool onlineArtistOpen() const { return m_onlineArtistOpen; }
    [[nodiscard]] bool onlineArtistLoading() const { return m_onlineArtistLoading; }
    [[nodiscard]] QVariantMap activeOnlineArtist() const { return m_activeOnlineArtist; }
    [[nodiscard]] QVariantList activeOnlineArtistTracks() const { return m_activeOnlineArtistTracks; }
    [[nodiscard]] QVariantList activeOnlineArtistAlbums() const { return m_activeOnlineArtistAlbums; }
    [[nodiscard]] QString onlineArtistError() const { return m_onlineArtistError; }
    [[nodiscard]] QString onlineArtistSongsOrder() const { return m_onlineArtistSongsOrder; }
    [[nodiscard]] bool onlineArtistSongsCanLoadMore() const { return m_onlineArtistSongsCanLoadMore; }
    [[nodiscard]] bool onlineArtistSongsLoadingMore() const { return m_onlineArtistSongsLoadingMore; }
    [[nodiscard]] bool onlineArtistAlbumsCanLoadMore() const { return m_onlineArtistAlbumsCanLoadMore; }
    [[nodiscard]] bool onlineArtistAlbumsLoadingMore() const { return m_onlineArtistAlbumsLoadingMore; }
    [[nodiscard]] QString onlineArtistSearchKeyword() const { return m_onlineArtistSearchKeyword; }
    [[nodiscard]] bool onlineArtistSearchLoading() const { return m_onlineArtistSearchLoading; }
    [[nodiscard]] QVariantList onlineArtistSearchResults() const { return m_onlineArtistSearchResults; }
    [[nodiscard]] bool onlineAlbumOpen() const { return m_onlineAlbumOpen; }
    [[nodiscard]] bool onlineAlbumLoading() const { return m_onlineAlbumLoading; }
    [[nodiscard]] QVariantMap activeOnlineAlbum() const { return m_activeOnlineAlbum; }
    [[nodiscard]] QVariantList activeOnlineAlbumTracks() const { return m_activeOnlineAlbumTracks; }
    [[nodiscard]] QString onlineAlbumError() const { return m_onlineAlbumError; }
    [[nodiscard]] bool pluginActionRunning() const { return m_pluginActionRunning; }
    [[nodiscard]] QString pluginActionPluginId() const { return m_pluginActionPluginId; }
    [[nodiscard]] bool pluginActionOk() const { return m_pluginActionOk; }
    [[nodiscard]] QString pluginActionMessage() const { return m_pluginActionMessage; }
    [[nodiscard]] bool onlineDownloading() const { return m_onlineDownloading; }
    [[nodiscard]] double onlineDownloadProgress() const { return m_onlineDownloadProgress; }
    [[nodiscard]] QString onlineDownloadTitle() const { return m_onlineDownloadTitle; }
    [[nodiscard]] QString onlineDownloadArtist() const { return m_onlineDownloadArtist; }
    [[nodiscard]] QString onlineDownloadStatus() const { return m_onlineDownloadStatus; }
    [[nodiscard]] QString onlineDownloadPath() const { return m_onlineDownloadPath; }
    [[nodiscard]] bool onlineDownloadOk() const { return m_onlineDownloadOk; }
    [[nodiscard]] int downloadedCatalogVersion() const { return m_downloadedCatalogVersion; }
    [[nodiscard]] bool hasAccountPlaylistPlugins() const;
    [[nodiscard]] bool accountPlaylistsLoading() const { return m_accountPlaylistsLoading; }
    [[nodiscard]] QVariantList accountPlaylists() const { return m_accountPlaylists; }
    [[nodiscard]] QString accountPlaylistsError() const { return m_accountPlaylistsError; }
    [[nodiscard]] QVariantList accountPlaylistErrors() const { return m_accountPlaylistErrors; }
    [[nodiscard]] bool accountPlaylistTracksLoading() const { return m_accountPlaylistTracksLoading; }
    [[nodiscard]] QVariantList accountPlaylistTracks() const { return m_accountPlaylistTracks; }
    [[nodiscard]] QString activeCloudPlaylistId() const { return m_activeCloudPlaylistId; }
    [[nodiscard]] QString activeCloudPlaylistName() const { return m_activeCloudPlaylistName; }
    [[nodiscard]] QString activeCloudPlaylistSource() const { return m_activeCloudPlaylistSource; }
    [[nodiscard]] QString activeCloudPlaylistCover() const { return m_activeCloudPlaylistCover; }
    [[nodiscard]] QString activeCloudPlaylistPluginId() const { return m_activeCloudPlaylistPluginId; }
    [[nodiscard]] bool activeCloudPlaylistEditable() const { return m_activeCloudPlaylistEditable; }
    [[nodiscard]] QVariantMap activeOnlineTrack() const { return m_activeOnlineTrack; }
    [[nodiscard]] QString activeOnlineTrackKey() const;
    [[nodiscard]] QVariantList onlineUpNext() const;
    [[nodiscard]] double onlineUpNextDurationSeconds() const;
    [[nodiscard]] int onlineQueueCount() const { return static_cast<int>(m_onlineQueue.size()); }
    [[nodiscard]] int cloudLikesVersion() const { return m_cloudLikesVersion; }
    [[nodiscard]] bool cloudActionRunning() const { return m_cloudActionRunning; }
    [[nodiscard]] bool cloudActionOk() const { return m_cloudActionOk; }
    [[nodiscard]] QString cloudActionMessage() const { return m_cloudActionMessage; }
    [[nodiscard]] QVariantMap cacheStats() const { return m_cacheStats; }
    [[nodiscard]] bool hasOnlineMvPlugins() const;
    [[nodiscard]] bool onlineMvLoading() const { return m_onlineMvLoading; }
    [[nodiscard]] double onlineMvProgress() const { return m_onlineMvProgress; }
    [[nodiscard]] QString onlineMvStatus() const { return m_onlineMvStatus; }
    [[nodiscard]] QString onlineMvError() const { return m_onlineMvError; }
    [[nodiscard]] bool onlineMvActive() const { return m_onlineMvActive; }
    /// True when a valid persisted online session exists on disk waiting to be restored.
    Q_INVOKABLE [[nodiscard]] bool hasSavedOnlineSession() const;

    /// Scans `pluginsDirectory` for `manifest.json` entries and loads enabled plugins.
    Q_INVOKABLE void reloadPlugins();
    /// Enables or disables plugin `id` (persisted in settings.ini) and loads/unloads it immediately.
    Q_INVOKABLE void setPluginEnabled(const QString& id, bool enabled);
    /// Opens the plugins directory in the OS file manager (creating it if absent).
    Q_INVOKABLE void openPluginsDirectory() const;
    /// Writes a clean, well-documented starter plugin into `plugins/hello-opus/` (disabled by default).
    Q_INVOKABLE bool installSamplePlugin();
    /// Installs an opt-in LRCLIB open-data online lyrics provider plugin (disabled by default; zero
    /// background traffic, strictly on-demand via `searchLyrics`).
    Q_INVOKABLE bool installLrclibPlugin();

    /// Queries all enabled plugins implementing `searchLyrics(query)` and returns merged candidates:
    /// `{ pluginId, pluginName, title, artist, synced, lyrics }`.
    Q_INVOKABLE [[nodiscard]] QVariantList queryPluginLyrics(const QString& title, const QString& artist);
    /// Queries all enabled plugins implementing `searchMetadata(query)` and returns merged candidates:
    /// `{ pluginId, pluginName, title, artist, album, bpm, coverArtUrl }`.
    Q_INVOKABLE [[nodiscard]] QVariantList queryPluginMetadata(const QString& title, const QString& artist);
    /// Queries all enabled plugins implementing `searchArtist(query)` and returns merged artist profiles:
    /// `{ pluginId, pluginName, name, bio, country, activeYears, tags, imageUrl, sourceUrl }`.
    Q_INVOKABLE [[nodiscard]] QVariantList queryPluginArtistInfo(const QString& artist);

    /// Non-blocking parallel worker dispatch for `searchLyrics` / `searchMetadata` / `searchArtist`.
    /// Each enabled plugin implementing the hook runs concurrently on a background thread; `onPluginHits`
    /// is invoked on the UI thread as each plugin finishes, followed by `onAllDone` once every task
    /// completes. Returns the number of plugin tasks started (0 means `onAllDone` is not called).
    int queryPluginLyricsAsync(const QString& title, const QString& artist,
                               std::function<void(const QVariantList& hits)> onPluginHits,
                               std::function<void()> onAllDone);
    int queryPluginMetadataAsync(const QString& title, const QString& artist,
                                 std::function<void(const QVariantList& hits)> onPluginHits,
                                 std::function<void()> onAllDone);
    int queryPluginArtistInfoAsync(const QString& artist,
                                   std::function<void(const QVariantList& hits)> onPluginHits,
                                   std::function<void()> onAllDone);
    /// Imports a playlist from a URL / ID (via enabled JS plugins implementing `importPlaylist(input)`)
    /// or from a pasted plain-text tracklist (`Artist - Title`), matches every entry against the local
    /// library, creates an Opus playlist, and returns `{ ok, playlistId, name, pluginName, totalCount,
    /// matchedCount, unmatchedCount, unmatched, error }`.
    Q_INVOKABLE [[nodiscard]] QVariantMap importPlaylistFromInput(const QString& input,
                                                                  const QString& fallbackName = QString());
    /// Imports a local playlist file (`.kgl`, `.txt`, `.m3u`, `.m3u8`, `.xspf`, `.pls`), fuzzy-matching
    /// metadata-only lists (`.kgl` / `.txt`) against the local library.
    Q_INVOKABLE [[nodiscard]] QVariantMap importPlaylistFile(const QUrl& fileUrl);

    /// Dispatches `onTrackChanged(track)` to all loaded plugins with `playback.read` permission.
    void notifyTrackChanged(const QVariantMap& trackInfo);

    /// Searches all enabled plugins (or a single `pluginFilterId` if non-empty) implementing
    /// `searchTracks(query)`.
    Q_INVOKABLE void searchOnlineTracks(const QString& keyword, const QString& pluginFilterId = {});
    /// Multi-entity commercial online search (`type`: "track", "artist", "album", "playlist") with
    /// pagination.
    Q_INVOKABLE void searchOnline(const QString& keyword, const QString& type = QStringLiteral("track"),
                                  const QString& pluginFilterId = {}, bool loadMore = false);
    Q_INVOKABLE void removeOnlineSearchHistory(const QString& keyword);
    Q_INVOKABLE void clearOnlineSearchHistory();
    Q_INVOKABLE void requestOnlineSearchSuggestions(const QString& keyword,
                                                    const QString& pluginFilterId = {});
    Q_INVOKABLE void clearOnlineSearchSuggestions();
    Q_INVOKABLE void loadOnlineHotKeywords(const QString& pluginFilterId = {});
    Q_INVOKABLE void openOnlineArtist(const QVariantMap& artist);
    Q_INVOKABLE void openOnlineArtistByName(const QString& artistName, const QString& pluginId = {});
    Q_INVOKABLE void closeOnlineArtist();
    Q_INVOKABLE void setOnlineArtistSongsOrder(const QString& order);
    Q_INVOKABLE void loadMoreOnlineArtistSongs();
    Q_INVOKABLE void loadMoreOnlineArtistAlbums();
    Q_INVOKABLE void searchOnlineArtistSongs(const QString& keyword);
    Q_INVOKABLE void clearOnlineArtistSearch();
    Q_INVOKABLE void restoreOnlineSession(opus::ui::LyricsModel* lyrics = nullptr);
    Q_INVOKABLE void saveOnlineSession();
    Q_INVOKABLE void openOnlineAlbum(const QVariantMap& album);
    Q_INVOKABLE void closeOnlineAlbum();
    /// Clears online track search results and errors.
    Q_INVOKABLE void clearOnlineTracks();
    /// Dismisses the current online playback error message without clearing search results.
    Q_INVOKABLE void clearOnlineTracksError();
    /// Resolves (if needed via `resolveTrackStream(track)`) and streams an online track result through
    /// `PlaybackController::playOnlineTrack`, optionally loading plugin-returned lyrics into `LyricsModel`.
    Q_INVOKABLE void playOnlineTrackResult(const QVariantMap& track, opus::ui::PlaybackController* playback,
                                           opus::ui::LyricsModel* lyrics = nullptr,
                                           const QString& proxyUrl = {});
    /// Plays item `startIndex` from an online track list (cloud playlist or search results) and keeps
    /// the list active for Next/Previous navigation and automatic end-of-track advance.
    Q_INVOKABLE void playOnlineTrackList(const QVariantList& tracks, int startIndex,
                                         opus::ui::PlaybackController* playback,
                                         opus::ui::LyricsModel* lyrics = nullptr,
                                         const QString& proxyUrl = {});
    /// Jumps immediately to entry `index` in the active online/cloud playback queue.
    Q_INVOKABLE void playOnlineQueueIndex(int index);
    /// Removes entry `index` from the active online/cloud playback queue.
    Q_INVOKABLE void removeOnlineQueueIndex(int index);
    /// Moves entry `index` by `delta` positions in the active online/cloud playback queue.
    Q_INVOKABLE void moveOnlineQueueEntry(int index, int delta);
    /// Shuffles upcoming tracks after the currently playing entry in the online queue.
    Q_INVOKABLE void shuffleOnlineUpNext();
    /// Reverses upcoming tracks after the currently playing entry in the online queue.
    Q_INVOKABLE void reverseOnlineUpNext();
    /// Clears all upcoming tracks after the currently playing entry in the online queue.
    Q_INVOKABLE void clearOnlineQueue();
    /// Appends an online track to the end of the active online queue (or starts playing it if idle).
    Q_INVOKABLE void enqueueOnlineTrack(const QVariantMap& track);
    /// Inserts an online track right after the currently playing entry in the active online queue.
    Q_INVOKABLE void playNextOnlineTrack(const QVariantMap& track);
    /// Refreshes the currently open cloud playlist's tracks from its platform.
    Q_INVOKABLE void refreshActiveCloudPlaylist();
    /// Scans all persistent cache directories asynchronously and updates `cacheStats`.
    Q_INVOKABLE void refreshCacheStats();
    /// Clears the online audio stream LRU cache (`cache/streams`).
    Q_INVOKABLE void clearStreamCache();
    /// Clears the remote cover art disk cache (`cache/remote_covers`).
    Q_INVOKABLE void clearRemoteCoverCache();
    /// Clears cached cloud playlist metadata & tracklists (`cache/cloud`).
    Q_INVOKABLE void clearCloudCache();
    /// Clears cached online MV backdrop videos (`cache/mv`).
    Q_INVOKABLE void clearMvCache();
    /// Clears remote covers, online audio streams, MV backdrops, and cloud playlist caches together.
    Q_INVOKABLE void clearAllOnlineCaches();
    /// Fetches (or loads from disk cache) an online MV for the currently playing track and binds it as
    /// the synchronized video backdrop in `PlaybackController`.
    Q_INVOKABLE void loadOnlineMvForCurrentTrack();
    /// Cancels an in-flight online MV download.
    Q_INVOKABLE void cancelOnlineMvLoad();
    /// Returns the existing downloaded local file path in `Music/Opus Downloads/` if already saved, or "".
    Q_INVOKABLE [[nodiscard]] QString findDownloadedTrackPath(const QString& title,
                                                              const QString& artist) const;
    /// Searches the entire scanned local library (plus `Music/Opus Downloads/`) for an already-present
    /// local file matching `(title, artist, durationSec)`, preferring lossless copies.
    Q_INVOKABLE [[nodiscard]] QString findLocalLibraryTrackPath(const QString& title, const QString& artist,
                                                                double durationSec = 0.0) const;
    /// True if a matching audio file for `(title, artist)` already exists in `Music/Opus Downloads/`.
    Q_INVOKABLE [[nodiscard]] bool isOnlineTrackDownloaded(const QString& title, const QString& artist) const;
    /// Downloads an online track search result (resolving stream + lyrics if needed) into
    /// `Music/Opus Downloads/` off the UI thread with live progress and optional `.lrc` sidecar.
    Q_INVOKABLE void downloadOnlineTrack(const QVariantMap& track, const QString& proxyUrl = {});
    /// Downloads the currently playing online HTTP/HTTPS track (plus current lyrics if loaded) into
    /// `Music/Opus Downloads/` off the UI thread.
    Q_INVOKABLE void downloadCurrentOnlineTrack(opus::ui::PlaybackController* playback,
                                                opus::ui::LyricsModel* lyrics = nullptr,
                                                const QString& proxyUrl = {});
    /// Opens `Music/Opus Downloads/` in the OS file manager (creating it if needed).
    Q_INVOKABLE void openDownloadsDirectory() const;
    /// Clears the last online download status banner.
    Q_INVOKABLE void clearOnlineDownloadStatus();
    /// Fetches cloud account playlists across all enabled plugins exporting `listAccountPlaylists()`.
    Q_INVOKABLE void loadAccountPlaylists();
    /// Loads tracks for a selected cloud playlist via the owning plugin's `loadAccountPlaylistTracks(pl)`.
    Q_INVOKABLE void openAccountPlaylist(const QVariantMap& playlist);
    /// Closes the currently open cloud playlist track view.
    Q_INVOKABLE void closeAccountPlaylist();
    /// True if plugin `pluginId` exports `toggleAccountLike(req)`.
    Q_INVOKABLE [[nodiscard]] bool pluginSupportsCloudLike(const QString& pluginId) const;
    /// True if plugin `pluginId` exports `modifyAccountPlaylistTrack(req)`.
    Q_INVOKABLE [[nodiscard]] bool pluginSupportsCloudPlaylistEdit(const QString& pluginId) const;
    /// True if `(pluginId, trackId)` is currently in the cached cloud account liked set.
    Q_INVOKABLE [[nodiscard]] bool isCloudTrackLiked(const QString& pluginId, const QString& trackId) const;
    /// Returns editable cloud playlists owned by `pluginId` (favorite playlist first).
    Q_INVOKABLE [[nodiscard]] QVariantList editableAccountPlaylists(const QString& pluginId) const;
    /// Likes or unlikes a cloud track in its owning plugin account (`toggleAccountLike`).
    Q_INVOKABLE void toggleCloudTrackLike(const QVariantMap& track);
    /// Adds a cloud track to one of the user's editable cloud playlists (`modifyAccountPlaylistTrack`).
    Q_INVOKABLE void addTrackToCloudPlaylist(const QVariantMap& track, const QVariantMap& playlist);
    /// Removes a cloud track from an editable cloud playlist (`modifyAccountPlaylistTrack`).
    Q_INVOKABLE void removeTrackFromCloudPlaylist(const QVariantMap& track, const QString& playlistId);
    /// Clears the last cloud like / playlist-edit status message.
    Q_INVOKABLE void clearCloudActionStatus();

    /// Reads all key/value string entries from the plugin's private `storage.json`.
    Q_INVOKABLE [[nodiscard]] QVariantMap pluginStorageValues(const QString& pluginId) const;
    /// Merges @p values into the plugin's private `storage.json` (used by generic manifest `settings` UI).
    Q_INVOKABLE bool savePluginStorageValues(const QString& pluginId, const QVariantMap& values);
    /// Executes an optional `onConfigAction(actionId)` hook in the plugin off the UI thread (e.g. test
    /// connection or verify account status) and publishes the result on `pluginAction*` properties.
    Q_INVOKABLE void runPluginAction(const QString& pluginId, const QString& actionId);
    /// Clears the last `runPluginAction` status message.
    Q_INVOKABLE void clearPluginActionStatus();

signals:
    void pluginsChanged();
    void onlineTracksChanged();
    void pluginActionChanged();
    void onlineDownloadChanged();
    void accountPlaylistsChanged();
    void accountPlaylistTracksChanged();
    void activeOnlineTrackChanged();
    void onlineQueueChanged();
    void cloudLikesChanged();
    void cloudActionChanged();
    void cacheStatsChanged();
    void onlineSearchHistoryChanged();
    void onlineSuggestionsChanged();
    void onlineHotKeywordsChanged();
    void onlineArtistChanged();
    void onlineAlbumChanged();
    void onlineMvChanged();

private:
    struct LoadedRuntime {
        QString id;
        QString name;
        QString scriptPath;
        QString scriptSource;
        QSet<QString> permissions;
        std::unique_ptr<QJSEngine> engine;
        QString storagePath;
        bool hasLyricsFn = false;
        bool hasMetadataFn = false;
        bool hasArtistFn = false;
        bool hasTracksFn = false;
        bool hasResolveStreamFn = false;
        bool hasAccountPlaylistsFn = false;
        bool hasAccountPlaylistTracksFn = false;
        bool hasAccountLikeFn = false;
        bool hasAccountPlaylistEditFn = false;
        bool hasSearchArtistsFn = false;
        bool hasSearchAlbumsFn = false;
        bool hasSearchPlaylistsFn = false;
        bool hasArtistDetailFn = false;
        bool hasAlbumTracksFn = false;
        bool hasSearchSuggestionsFn = false;
        bool hasHotSearchFn = false;
        bool hasResolveMvFn = false;
    };

    int runPluginHookAsync(
        const QString& hookName, const QVariantMap& query,
        std::function<void(const QString& pluginId, const QString& pluginName, const QVariant& result)>
            onEachPlugin,
        std::function<void()> onAllDone, const QString& pluginFilterId = {});
    void loadOnlineSearchHistory();
    void saveOnlineSearchHistory() const;
    void recordOnlineSearchHistory(const QString& keyword);

    void loadEnabledSet();
    void saveEnabledSet() const;
    void loadPluginRuntime(PluginInfo& info);
    void unloadPluginRuntime(const QString& id);
    void unloadAllRuntimes();
    void syncDownloadsIntoLibrary();
    void ensureDownloadedIndex() const;
    [[nodiscard]] QString findLocalLibraryTrackPathFast(const QString& title, const QString& artist,
                                                        double durationSec = 0.0) const;
    void resetOnlinePlaybackContext(bool clearPersistedSession = true);
    void syncOnlineOrderModes();
    void advanceOnlineQueue(int delta, bool fromAutoEnd);
    void handleOnlineTrackFailure(const QString& reason, bool allowRetry);
    void playOnlineTrackInternal(const QVariantMap& track, PlaybackController* playback, LyricsModel* lyrics,
                                 const QString& proxyUrl, double startPosition, bool recordHistory);
    void fetchOnlineArtistSongsPage(bool append);
    void fetchOnlineArtistAlbumsPage();
    [[nodiscard]] QString onlineSessionFilePath() const;
    void loadCloudPlaylistsCache();
    void saveCloudPlaylistsCache() const;
    QVariantList loadCloudPlaylistTracksCache(const QString& pluginId, const QString& playlistId) const;
    void saveCloudPlaylistTracksCache(const QString& pluginId, const QString& playlistId,
                                      const QVariantList& tracks) const;
    [[nodiscard]] QString pluginQualityTag(const QString& pluginId) const;
    [[nodiscard]] QString findCachedStreamPath(const QString& pluginId, const QString& trackId) const;
    void cacheOnlineStreamInBackground(const QString& pluginId, const QString& trackId,
                                       const QString& streamUrl, const QString& lyricsText,
                                       const QString& proxyUrl, const QVariantMap& streamHeaders = {},
                                       const QString& formatHint = {}, double expectedDurationSec = 0.0,
                                       bool isTrial = false);

    QPointer<PlaybackController> m_playback;
    QPointer<LibraryModel> m_library;
    QPointer<AppSettings> m_settings;
    QPointer<UserLibrary> m_userLibrary;
    QPointer<LyricsModel> m_lyricsModel;
    QPointer<LyricsModel> m_pendingRestoreLyrics;
    bool m_restoreRequestedBeforeAttach = false;
    QSet<QString> m_enabledIds;
    std::vector<PluginInfo> m_plugins;
    std::vector<LoadedRuntime> m_runtimes;

    std::uint64_t m_onlineTracksGen = 0;
    std::uint64_t m_onlineResolveGen = 0;
    std::uint64_t m_pluginActionGen = 0;
    bool m_onlineTracksSearching = false;
    bool m_onlineTrackResolving = false;
    QVariantList m_onlineTrackResults;
    QString m_onlineTracksError;
    QString m_onlineSearchType = QStringLiteral("track");
    QString m_onlineSearchKeyword;
    QString m_onlineSearchFilterId;
    int m_onlineSearchOffset = 0;
    bool m_onlineSearchCanLoadMore = false;
    QVariantList m_onlineArtistResults;
    QVariantList m_onlineAlbumResults;
    QVariantList m_onlinePlaylistResults;
    QStringList m_onlineSearchHistory;
    std::uint64_t m_onlineSuggestGen = 0;
    QVariantList m_onlineSearchSuggestions;
    std::uint64_t m_onlineHotGen = 0;
    QStringList m_onlineHotKeywords;
    std::uint64_t m_onlineArtistGen = 0;
    bool m_onlineArtistOpen = false;
    bool m_onlineArtistLoading = false;
    QVariantMap m_activeOnlineArtist;
    QVariantList m_activeOnlineArtistTracks;
    QVariantList m_activeOnlineArtistAlbums;
    QString m_onlineArtistError;
    QString m_onlineArtistSongsOrder = QStringLiteral("hot");
    int m_onlineArtistSongsOffset = 0;
    bool m_onlineArtistSongsCanLoadMore = false;
    bool m_onlineArtistSongsLoadingMore = false;
    std::uint64_t m_onlineArtistSongsGen = 0;
    int m_onlineArtistAlbumsOffset = 0;
    bool m_onlineArtistAlbumsCanLoadMore = false;
    bool m_onlineArtistAlbumsLoadingMore = false;
    std::uint64_t m_onlineArtistAlbumsGen = 0;
    QString m_onlineArtistSearchKeyword;
    bool m_onlineArtistSearchLoading = false;
    QVariantList m_onlineArtistSearchResults;
    std::uint64_t m_onlineArtistSearchGen = 0;
    bool m_onlineSessionRestored = false;
    bool m_quitHookConnected = false;
    std::uint64_t m_onlineAlbumGen = 0;
    bool m_onlineAlbumOpen = false;
    bool m_onlineAlbumLoading = false;
    QVariantMap m_activeOnlineAlbum;
    QVariantList m_activeOnlineAlbumTracks;
    QString m_onlineAlbumError;
    bool m_pluginActionRunning = false;
    QString m_pluginActionPluginId;
    bool m_pluginActionOk = false;
    QString m_pluginActionMessage;
    std::uint64_t m_onlineDownloadGen = 0;
    bool m_onlineDownloading = false;
    double m_onlineDownloadProgress = 0.0;
    QString m_onlineDownloadTitle;
    QString m_onlineDownloadArtist;
    QString m_onlineDownloadStatus;
    QString m_onlineDownloadPath;
    bool m_onlineDownloadOk = false;
    int m_downloadedCatalogVersion = 0;
    mutable int m_downloadedIndexVersion = -1;
    mutable QHash<QString, QString> m_downloadedFilesByBase;

    QVariantList m_onlineQueue;
    int m_onlineQueueIndex = -1;
    std::unique_ptr<audio::PlayOrder> m_onlineOrder;
    std::vector<int> m_onlineHistory;
    QPointer<LyricsModel> m_onlineQueueLyrics;
    QString m_onlineQueueProxy;
    QString m_playingCloudQueueLocalPath;
    std::shared_ptr<std::atomic_bool> m_onlineResolveCancel;
    std::shared_ptr<std::atomic_bool> m_cacheCancel;
    int m_onlineAutoSkipStreak = 0;
    bool m_retriedCurrentStream = false;
    QSet<QString> m_cachingStreamKeys;
    QThreadPool m_resolvePool;
    QThreadPool m_cachePool;

    std::uint64_t m_accountPlaylistsGen = 0;
    std::uint64_t m_accountPlaylistTracksGen = 0;
    bool m_accountPlaylistsLoading = false;
    QVariantList m_accountPlaylists;
    QString m_accountPlaylistsError;
    QVariantList m_accountPlaylistErrors;
    bool m_accountPlaylistTracksLoading = false;
    QVariantList m_accountPlaylistTracks;
    QVariantMap m_activeCloudPlaylistObj;
    QString m_activeCloudPlaylistId;
    QString m_activeCloudPlaylistName;
    QString m_activeCloudPlaylistSource;
    QString m_activeCloudPlaylistCover;
    QString m_activeCloudPlaylistPluginId;
    bool m_activeCloudPlaylistEditable = false;

    QVariantMap m_activeOnlineTrack;
    QHash<QString, QSet<QString>> m_cloudLikedIds;
    int m_cloudLikesVersion = 0;
    std::uint64_t m_cloudActionGen = 0;
    bool m_cloudActionRunning = false;
    bool m_cloudActionOk = false;
    QString m_cloudActionMessage;
    QHash<QString, std::uint64_t> m_cloudLikeOpGen;
    QVariantMap m_cacheStats;
    std::uint64_t m_onlineMvGen = 0;
    std::shared_ptr<std::atomic_bool> m_onlineMvCancel;
    bool m_onlineMvLoading = false;
    double m_onlineMvProgress = 0.0;
    QString m_onlineMvStatus;
    QString m_onlineMvError;
    bool m_onlineMvActive = false;
    QString m_onlineMvForTrackPath;
};

} // namespace opus::ui
