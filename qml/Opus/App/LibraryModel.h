// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtCore/QAbstractListModel>
#include <QtCore/QFileSystemWatcher>
#include <QtCore/QPointer>
#include <QtCore/QStringList>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtCore/QVariantList>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace opus::library {
struct SmartQuery;
}

namespace opus::ui {

/// The song list and the folders it comes from (Songs page, search).
///
/// - Folders are either rhythm-game song folders (osu! "Songs", Malody "beatmap") or plain music
///   folders; the kind is detected when a folder is added. Settings live in settings.ini.
/// - The list from the last scan is cached, so it is there at once on the next start; a fresh
///   scan then runs on a worker thread and replaces it (LIBRARY_MODEL: library.db comes later).
/// - Reads the user's folders only; never writes to them.
/// [thread: ui]
class LibraryModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(int totalCount READ totalCount NOTIFY countChanged)
    Q_PROPERTY(double totalDurationSeconds READ totalDurationSeconds NOTIFY countChanged)
    Q_PROPERTY(int visibleLosslessPercent READ visibleLosslessPercent NOTIFY countChanged)
    Q_PROPERTY(int visibleAverageBpm READ visibleAverageBpm NOTIFY countChanged)
    Q_PROPERTY(bool scanning READ scanning NOTIFY scanningChanged)
    Q_PROPERTY(bool scanningLoudness READ scanningLoudness NOTIFY loudnessScanChanged)
    Q_PROPERTY(int loudnessScanned READ loudnessScanned NOTIFY loudnessScanChanged)
    Q_PROPERTY(int loudnessTotal READ loudnessTotal NOTIFY loudnessScanChanged)
    Q_PROPERTY(QString loudnessEtaText READ loudnessEtaText NOTIFY loudnessScanChanged)
    Q_PROPERTY(bool scanningAudioHash READ scanningAudioHash NOTIFY audioHashScanChanged)
    Q_PROPERTY(int audioHashScanned READ audioHashScanned NOTIFY audioHashScanChanged)
    Q_PROPERTY(int audioHashTotal READ audioHashTotal NOTIFY audioHashScanChanged)
    Q_PROPERTY(bool scanningBeatGrid READ scanningBeatGrid NOTIFY beatGridScanChanged)
    Q_PROPERTY(int beatGridScanned READ beatGridScanned NOTIFY beatGridScanChanged)
    Q_PROPERTY(int beatGridTotal READ beatGridTotal NOTIFY beatGridScanChanged)
    Q_PROPERTY(bool ready READ ready NOTIFY readyChanged)
    Q_PROPERTY(QString filter READ filter WRITE setFilter NOTIFY filterChanged)
    /// Quick smart filter on Songs view: "", "osu", "malody", "folder", "lossless", "highBpm", "visuals".
    Q_PROPERTY(QString quickFilter READ quickFilter WRITE setQuickFilter NOTIFY quickFilterChanged)
    /// Read-only duplicate collapse on Songs view: hides lower-quality copies in each duplicate group.
    Q_PROPERTY(bool hideDuplicates READ hideDuplicates WRITE setHideDuplicates NOTIFY hideDuplicatesChanged)
    /// Sort column for Songs / Loved / Artist / osu! Collection: "title", "artist", "duration", "added".
    Q_PROPERTY(QString sortBy READ sortBy WRITE setSortBy NOTIFY sortChanged)
    Q_PROPERTY(bool sortDescending READ sortDescending WRITE setSortDescending NOTIFY sortChanged)
    Q_PROPERTY(QStringList folders READ folders NOTIFY foldersChanged)
    /// Each configured folder as a map: { path, displayPath, kind ("charts" or "music") }.
    Q_PROPERTY(QVariantList folderEntries READ folderEntries NOTIFY foldersChanged)
    Q_PROPERTY(bool watchingFolders READ watchingFolders NOTIFY foldersChanged)
    /// The list can be narrowed to one artist or album (their detail pages): "" (everything),
    /// "artist" or "album", with the group's key and display name.
    Q_PROPERTY(QString scopeKind READ scopeKind NOTIFY scopeChanged)
    Q_PROPERTY(QString scopeKey READ scopeKey NOTIFY scopeChanged)
    Q_PROPERTY(QString scopeName READ scopeName NOTIFY scopeChanged)
    /// Read-only osu! stable collections matched against the scanned library: { name, count }.
    Q_PROPERTY(QVariantList osuCollections READ osuCollections NOTIFY osuCollectionsChanged)
    /// Live library health telemetry (lossless ratio, missing artwork, R128 coverage, duplicates, sources).
    Q_PROPERTY(QVariantMap libraryHealth READ libraryHealth NOTIFY libraryHealthChanged)
    /// Named library profiles for switching independent folder sets & SQLite caches (FEATURE_MATRIX §5).
    Q_PROPERTY(QString activeProfile READ activeProfile NOTIFY profilesChanged)
    /// Available profiles as maps: { id, name, isDefault }.
    Q_PROPERTY(QVariantList profiles READ profiles NOTIFY profilesChanged)

public:
    enum Role {
        TitleRole = Qt::UserRole + 1,
        ArtistRole,
        AlbumRole,
        SourceRole, ///< "folder", "osu" or "malody"
        ArtworkRole,
        MapperRole,
        BpmRole,
        SpeedVersionsRole,
        HasVideoRole,
        DurationRole,
        TitleFontRole,
        ArtistFontRole,
        PathRole,
        StarRatingRole,
        GameModeRole,
    };

    struct Entry {
        QString title;
        QString artist;
        QString album;
        QString rawTitle;  ///< Original scanned title before user.db overrides.
        QString rawArtist; ///< Original scanned artist before user.db overrides.
        QString rawAlbum;  ///< Original scanned album before user.db overrides.
        QString mapper;
        QString path;
        QString parentDir;
        QString source;
        QString searchKey; ///< Normalized metadata + Pinyin + Kana-Romaji tokens.
        QString phonetic;  ///< Phonetic-only tokens stored for SQLite FTS5.
        QString artwork;   ///< Image file, or the audio file itself when the picture is embedded.
        bool embeddedArtwork = false;
        QString rawArtwork; ///< Original scanned artwork path before user.db custom artwork overrides.
        bool rawEmbeddedArtwork = false;
        double bpm = 0.0;
        double rawBpm = 0.0; ///< Original scanned BPM before user.db overrides.
        double starRating = 0.0;
        int gameMode = -1;
        int previewTimeMs = -1;
        QString originSource;
        QString beatmapTags;
        double duration = 0.0;
        double cueStart = 0.0;
        double cueEnd = -1.0;
        int trackNumber = 0;
        int discNumber = 0;
        int speedVersions = 0;
        bool hasVideo = false;
        bool isDuplicate = false;
        bool isPreferredCopy = true;
        QString audioHash;
        QString videoPath;
        int videoOffsetMs = 0;
        QString storyboardPath;
        std::int64_t addedAt = 0;
        std::int64_t fileMtime = 0;
        std::int64_t fileSize = 0;
        QStringList beatmapHashes;
    };

    struct OsuCollectionEntry {
        QString name;
        QStringList trackKeys; ///< Normalized paths of matching songs in m_entries.
    };

    struct LibraryProfile {
        QString id;
        QString name;
    };

    explicit LibraryModel(QObject* parent = nullptr);
    ~LibraryModel() override;

    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

    [[nodiscard]] int count() const { return static_cast<int>(m_visible.size()); }
    [[nodiscard]] int totalCount() const { return static_cast<int>(m_entries.size()); }
    [[nodiscard]] double totalDurationSeconds() const { return m_totalDurationSeconds; }
    [[nodiscard]] int visibleLosslessPercent() const { return m_visibleLosslessPercent; }
    [[nodiscard]] int visibleAverageBpm() const { return m_visibleAverageBpm; }
    [[nodiscard]] bool scanning() const { return m_scanThread != nullptr; }
    [[nodiscard]] bool scanningLoudness() const { return m_loudnessThread != nullptr; }
    [[nodiscard]] int loudnessScanned() const { return m_loudnessScanned; }
    [[nodiscard]] int loudnessTotal() const { return m_loudnessTotal; }
    [[nodiscard]] QString loudnessEtaText() const { return m_loudnessEtaText; }
    [[nodiscard]] bool scanningAudioHash() const { return m_audioHashThread != nullptr; }
    [[nodiscard]] int audioHashScanned() const { return m_audioHashScanned; }
    [[nodiscard]] int audioHashTotal() const { return m_audioHashTotal; }
    [[nodiscard]] bool scanningBeatGrid() const { return m_beatGridThread != nullptr; }
    [[nodiscard]] int beatGridScanned() const { return m_beatGridScanned; }
    [[nodiscard]] int beatGridTotal() const { return m_beatGridTotal; }
    [[nodiscard]] bool ready() const { return m_ready; }
    /// Called by main.cpp once the first window frame is presented so initial catalog hydration
    /// never delays Frame 1 while still running the SQLite read concurrently on a worker thread.
    void notifyFirstFrameRendered();
    [[nodiscard]] QString filter() const { return m_filter; }
    void setFilter(const QString& filter);
    [[nodiscard]] QString quickFilter() const { return m_quickFilter; }
    void setQuickFilter(const QString& quickFilter);
    Q_INVOKABLE void refreshQuickFilter();
    [[nodiscard]] bool hideDuplicates() const { return m_hideDuplicates; }
    void setHideDuplicates(bool hide);
    [[nodiscard]] QString sortBy() const { return m_sortBy; }
    void setSortBy(const QString& field);
    [[nodiscard]] bool sortDescending() const { return m_sortDescending; }
    void setSortDescending(bool descending);
    [[nodiscard]] QStringList folders() const;
    [[nodiscard]] QVariantList folderEntries() const;
    [[nodiscard]] bool watchingFolders() const { return !m_watcher.directories().isEmpty(); }

    /// Adds a folder chosen by the user and rescans.
    Q_INVOKABLE void addFolder(const QUrl& folder);
    Q_INVOKABLE void removeFolder(const QString& folder);
    /// Looks for osu! and Malody song folders in the usual places. Returns how many it added.
    Q_INVOKABLE int findRhythmGameFolders();
    Q_INVOKABLE void rescan();
    /// Moves a local audio file (and its matching `.lrc` sidecar for plain music-folder tracks) to the
    /// OS Recycle Bin (`QFile::moveToTrash`) and removes it from the library immediately. Refuses CUE
    /// virtual subtracks that share a backing album image. Returns `{ ok, error, trashedPath }`.
    Q_INVOKABLE [[nodiscard]] QVariantMap moveTrackToTrash(const QString& path);
    /// Clears cached folder mtimes & track index (preserving loudness_cache) and runs a fresh full scan.
    Q_INVOKABLE void rebuildLibrary();
    /// Clears disk cover thumbnails in `%LOCALAPPDATA%/Opus/cache/thumbs` asynchronously.
    Q_INVOKABLE void clearCoverCache();
    /// Background EBU R128 loudness scan for untagged tracks (results cached in library.db).
    Q_INVOKABLE void startLoudnessScan();
    Q_INVOKABLE void stopLoudnessScan();
    /// Background demuxed audioHash fingerprint scan for exact cross-folder deduplication (ADR-0003).
    Q_INVOKABLE void startAudioHashScan();
    Q_INVOKABLE void stopAudioHashScan();
    /// Background BeatGridEstimator analysis for local tracks without BPM (cached in library.db v13).
    Q_INVOKABLE void startBeatGridScan();
    Q_INVOKABLE void stopBeatGridScan();
    /// Fast in-memory Pinyin/Romaji/text search returning up to `maxResults` song maps for CommandPalette.
    Q_INVOKABLE [[nodiscard]] QVariantList quickSearch(const QString& query, int maxResults = 8) const;
    /// Visible rows' `{ path, title, artist, duration }` metadata for M3U8 export.
    Q_INVOKABLE [[nodiscard]] QVariantList visibleTrackMetadata() const;
    /// Visible rows' paths sorted by `field` ("bpm", "title", "artist", "duration") for permanent
    /// playlist reordering.
    Q_INVOKABLE [[nodiscard]] QStringList sortedVisiblePaths(const QString& field,
                                                             bool descending = false) const;
    /// Resolves the exact group scope `{ key, name }` for a track's `"album"` or `"artist"` detail page.
    Q_INVOKABLE [[nodiscard]] QVariantMap groupInfoForPath(const QString& path, const QString& kind) const;
    /// Returns the visible row index of `path` in the current list/scope, or -1 if not present.
    Q_INVOKABLE [[nodiscard]] int rowOfPath(const QString& path) const;
    Q_INVOKABLE [[nodiscard]] QString pathAt(int row) const;

    [[nodiscard]] QString scopeKind() const { return m_scopeKind; }
    [[nodiscard]] QString scopeKey() const { return m_scopeKey; }
    [[nodiscard]] QString scopeName() const { return m_scopeName; }
    [[nodiscard]] QVariantList osuCollections() const;
    [[nodiscard]] QVariantMap libraryHealth() const { return m_libraryHealth; }
    [[nodiscard]] QString activeProfile() const { return m_activeProfile; }
    [[nodiscard]] QVariantList profiles() const;
    Q_INVOKABLE QString createProfile(const QString& name);
    Q_INVOKABLE void switchProfile(const QString& profileId);
    Q_INVOKABLE void deleteProfile(const QString& profileId);
    /// Deterministic SQLite cache filename for a profile (`library.db` for default, `library_<id>.db`
    /// otherwise). Pure helper for unit tests.
    [[nodiscard]] static QString profileDbFileName(const QString& profileId);
    Q_INVOKABLE void copyLibraryHealthReport() const;
    /// Exports a full Markdown ("markdown") or RFC 4180 CSV ("csv") library audio quality audit
    /// report to the user-selected file path (writes strictly to the chosen target, never music folders).
    Q_INVOKABLE bool exportHealthReport(const QUrl& fileUrl, const QString& format) const;
    /// Returns up to `limit` read-only duplicate groups sorted by exact hash & quality delta so users
    /// can compare lossless vs lossy copies side-by-side without ever mutating music folders.
    Q_INVOKABLE [[nodiscard]] QVariantList duplicateGroups(int limit = 20) const;
    /// Track paths of the named osu! collection (for one-click "Copy to Playlist").
    Q_INVOKABLE [[nodiscard]] QStringList osuCollectionTrackPaths(const QString& name) const;
    /// Explicitly exports an Opus playlist's matched osu! beatmaps into `dbFileUrl` (`collection.db`).
    /// Strictly user-triggered; always creates a `.bak.<timestamp>` copy before overwriting an existing
    /// file (explicit user-triggered export with backup). Returns `{ ok, exportedBeatmaps, totalCollections,
    /// backupPath, error }`.
    Q_INVOKABLE [[nodiscard]] QVariantMap exportPlaylistToOsuCollectionDb(const QString& collectionName,
                                                                          const QStringList& trackPaths,
                                                                          const QUrl& dbFileUrl) const;
    /// Narrows the list to "recent", "loved", "artist" or "album"; see groupKey().
    Q_INVOKABLE void setScope(const QString& kind, const QString& key, const QString& name);
    Q_INVOKABLE void clearScope();
    /// Re-applies the active scope (e.g. after toggling Loved while on the Loved page).
    Q_INVOKABLE void refreshScope();
    /// Re-applies only play-count-driven scopes ("history" / "mostPlayed") so switching tracks
    /// inside a Playlist or Loved view never triggers a full model reset on the UI thread.
    Q_INVOKABLE void refreshPlayCountScope();
    /// Re-overlays read-only user.db metadata overrides onto every loaded entry.
    Q_INVOKABLE void applyMetadataOverrides();
    /// Backfills an analyzed BeatGridEstimator BPM onto an untagged track (`rawBpm <= 0.5`) live.
    void updateTrackBpm(const QString& path, double cueStart, double bpm);
    /// Returns the effective { title, artist, album, bpm } of the entry at `path` (empty if absent).
    Q_INVOKABLE [[nodiscard]] QVariantMap entryMetadata(const QString& path) const;
    /// Returns the effective { artworkFile, embeddedArtwork } of the entry at `path`.
    Q_INVOKABLE [[nodiscard]] QVariantMap entryArtwork(const QString& path) const;
    /// Returns every loaded track's path (for UserLibrary::relinkMissingTracks).
    Q_INVOKABLE [[nodiscard]] QStringList allTrackPaths() const;

    /// Entries in the order the list shows them (after the filter). For the play queue.
    [[nodiscard]] std::vector<Entry> visibleEntries() const;
    /// Every entry, in display order, whatever the filter and scope.
    [[nodiscard]] const std::vector<Entry>& entries() const { return m_entries; }

    /// Cross-source rhythm-game companion chart matched to a local music/lossless file so Opus can
    /// play the local lossless audio while borrowing exact timing points, Kiai, storyboard & video.
    struct CompanionChart {
        QString source;         ///< "osu", "osu_lazer", or "malody"
        QString audioPath;      ///< Companion chart audio path (read-only lookup for timing/kiai/hitsounds)
        QString videoPath;      ///< Optional beatmap background video
        int videoOffsetMs = 0;  ///< Video offset in milliseconds
        QString storyboardPath; ///< Optional .osu / .osb storyboard path
        int previewTimeMs = -1;
    };

    /// Pure match scoring helper (returns > 0 on confident cross-source match, 0 otherwise).
    [[nodiscard]] static int companionMatchScore(const QString& localTitle, const QString& localArtist,
                                                 double localDurationSec, const QString& chartSource,
                                                 const QString& chartTitle, const QString& chartArtist,
                                                 double chartDurationSec, bool hasStoryboard, bool hasVideo);

    /// Finds the highest-value rhythm-game companion chart for a local folder track (strictly read-only).
    [[nodiscard]] std::optional<CompanionChart> findCompanionChartFor(const QString& localPath,
                                                                      const QString& title,
                                                                      const QString& artist,
                                                                      double durationSec) const;
    /// Fuzzy-matches an imported track hint (`title`, `artist`, optional `durationSec`) against the
    /// loaded local library, preferring lossless / highest-quality copies. Returns empty if no match.
    [[nodiscard]] QString matchTrackHint(const QString& title, const QString& artist,
                                         double durationSec = 0.0, bool allowSwappedOrder = false,
                                         bool allowSubstringFallback = true) const;
    /// Searches other local library tracks matching `title` (ignoring rhythm-game version suffixes,
    /// spacing, and punctuation) for existing bound, sidecar (.ttml/.yrc/.lrc), or embedded lyrics.
    /// Strictly read-only & 100% offline.
    Q_INVOKABLE [[nodiscard]] QVariantList findLocalLyricsMatches(const QString& title,
                                                                  const QString& artist = {},
                                                                  const QString& excludePath = {},
                                                                  double targetDurationSec = 0.0) const;
    /// Non-blocking variant for automatic local lyric sharing on track switch: looks up candidates
    /// in an O(1) title index and reads sidecar/embedded lyrics strictly on a worker thread, emitting
    /// `sharedLocalLyricsReady(forTrackPath, lyricsText)` on the UI thread when a match is found.
    Q_INVOKABLE void requestSharedLocalLyricsAsync(const QString& title,
                                                   const QString& artist,
                                                   const QString& excludePath,
                                                   double targetDurationSec = 0.0);
    /// Test hook: populates in-memory entries directly without disk/SQLite scanning.
    void setEntriesForTests(std::vector<Entry> entries);
    /// Whether `entry` matches the search text (the scope is not considered).
    [[nodiscard]] bool matchesFilter(const Entry& entry) const;
    [[nodiscard]] static bool matchesParsedQuery(const Entry& entry, const library::SmartQuery& query);

    /// Grouping key of `entry` for `kind`: case-folded artist, or album + artist. Empty when the
    /// entry belongs to no such group (no album tag, say).
    [[nodiscard]] static QString groupKey(const Entry& entry, const QString& kind);
    /// Splits collaborating artists (e.g. "Camellia feat. Nanahira", "Yooh vs siromaru") and skips
    /// placeholder names ("Various Artists", "VA", "-").
    [[nodiscard]] static QStringList artistNames(const Entry& entry);
    /// Case-folded keys corresponding to `artistNames(entry)`.
    [[nodiscard]] static QStringList artistKeys(const Entry& entry);
    /// "image://cover/..." URL for an entry's artwork, or an empty URL.
    [[nodiscard]] static QUrl artworkUrl(const Entry& entry);
    /// Marks `isDuplicate` and selects one highest-quality `isPreferredCopy` per duplicate group.
    static void markDuplicatePreferences(std::vector<Entry>& entries);

signals:
    void countChanged();
    void scanningChanged();
    void loudnessScanChanged();
    void audioHashScanChanged();
    void beatGridScanChanged();
    void readyChanged();
    void filterChanged();
    void quickFilterChanged();
    void hideDuplicatesChanged();
    void sortChanged();
    void foldersChanged();
    void scopeChanged();
    void entriesChanged();
    void osuCollectionsChanged();
    void libraryHealthChanged();
    void profilesChanged();
    void sharedLocalLyricsReady(const QString& forTrackPath, const QString& lyricsText);

private:
    void saveSettings() const;
    void updateWatchedFolders();
    void applyEntries(std::vector<Entry> entries);
    void invalidateLookupIndexes() const;
    void ensureCompanionIndex() const;
    void ensureLyricTitleIndex() const;
    void ensureTrackMatchIndex() const;
    void rebuildOsuCollections(const std::vector<std::pair<QString, QStringList>>& rawCollections);
    void rebuildLibraryHealth();
    void refreshLoudnessCountAsync();
    void refilter();
    [[nodiscard]] const Entry& visibleEntryAt(int idx) const;

    std::vector<Entry> m_entries;
    std::vector<Entry> m_syntheticOnlineEntries;
    std::vector<int> m_visible;
    double m_totalDurationSeconds = 0.0;
    int m_visibleLosslessPercent = 0;
    int m_visibleAverageBpm = 0;
    std::vector<std::pair<QString, QStringList>> m_rawOsuCollections;
    std::vector<OsuCollectionEntry> m_osuCollections;
    QString m_filter;
    std::unique_ptr<library::SmartQuery> m_parsedQuery;
    QString m_quickFilter;
    std::unique_ptr<library::SmartQuery> m_parsedQuickQuery;
    QString m_quickDirPrefix;
    bool m_hideDuplicates = false;
    QString m_sortBy = QStringLiteral("title");
    bool m_sortDescending = false;
    QString m_scopeKind;
    QString m_scopeKey;
    QString m_scopeName;
    QStringList m_chartFolders;
    QStringList m_musicFolders;
    QString m_activeProfile = QStringLiteral("default");
    std::vector<LibraryProfile> m_profiles;
    std::uint64_t m_profileEpoch = 0;
    QFileSystemWatcher m_watcher;
    QTimer m_watchDebounce;
    bool m_ready = false;
    bool m_firstFrameRendered = false;
    bool m_rescanPending = false;
    std::function<void()> m_pendingInitialDelivery;
    QPointer<QThread> m_scanThread;
    QPointer<QThread> m_loudnessThread;
    int m_loudnessScanned = 0;
    int m_loudnessTotal = 0;
    QString m_loudnessEtaText;
    int m_loudnessCachedCount = 0;
    QPointer<QThread> m_audioHashThread;
    int m_audioHashScanned = 0;
    int m_audioHashTotal = 0;
    QPointer<QThread> m_beatGridThread;
    int m_beatGridScanned = 0;
    int m_beatGridTotal = 0;
    QVariantMap m_libraryHealth;
    std::shared_ptr<std::atomic_bool> m_loudnessCancel;
    std::shared_ptr<std::atomic_bool> m_audioHashCancel;
    std::shared_ptr<std::atomic_bool> m_beatGridCancel;
    mutable bool m_companionIndexBuilt = false;
    mutable QHash<QString, std::vector<std::size_t>> m_companionByNormTitle;
    mutable bool m_lyricTitleIndexBuilt = false;
    mutable QHash<QString, std::vector<std::size_t>> m_entriesByLyricTitle;
    struct TrackMatchMeta {
        QString normTitle;
        QString normArtist;
        unsigned qualMask = 0;
    };
    mutable bool m_trackMatchIndexBuilt = false;
    mutable std::vector<TrackMatchMeta> m_trackMatchMeta;
    mutable QHash<QString, std::vector<std::size_t>> m_entriesByMatchTitle;
    std::uint64_t m_sharedLyricsGeneration = 0;
    /// Set on destruction: a scan in flight stops at the next file instead of holding up exit.
    std::shared_ptr<std::atomic_bool> m_cancel = std::make_shared<std::atomic_bool>(false);
};

} // namespace opus::ui
