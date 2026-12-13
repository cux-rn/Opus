// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/library/UserDatabase.h"

#include <sqlite3.h>

#include <system_error>

namespace opus::library {

namespace {

struct Stmt {
    sqlite3_stmt* ptr = nullptr;
    ~Stmt() {
        if (ptr != nullptr) {
            sqlite3_finalize(ptr);
        }
    }
    Stmt() = default;
    Stmt(const Stmt&) = delete;
    Stmt& operator=(const Stmt&) = delete;
};

std::string toUtf8(const std::filesystem::path& path) {
    const std::u8string u8 = path.u8string();
    return {u8.begin(), u8.end()};
}

Error sqliteError(sqlite3* db, const char* context) {
    const char* msg = db != nullptr ? sqlite3_errmsg(db) : "null database handle";
    return Error{ErrorCode::IoError, std::string(context) + ": " + (msg != nullptr ? msg : "unknown")};
}

Result<void> execSql(sqlite3* db, const char* sql) {
    char* err = nullptr;
    const int rc = sqlite3_exec(db, sql, nullptr, nullptr, &err);
    if (rc != SQLITE_OK) {
        std::string msg = err != nullptr ? err : sqlite3_errmsg(db);
        if (err != nullptr) {
            sqlite3_free(err);
        }
        return makeError(ErrorCode::IoError, "sqlite3_exec failed: " + msg);
    }
    return {};
}

std::string colText(sqlite3_stmt* stmt, int col) {
    const auto* raw = sqlite3_column_text(stmt, col);
    if (raw == nullptr) {
        return {};
    }
    const int len = sqlite3_column_bytes(stmt, col);
    return std::string(reinterpret_cast<const char*>(raw), static_cast<std::size_t>(len));
}

void bindText(sqlite3_stmt* stmt, int idx, const std::string& value) {
    sqlite3_bind_text(stmt, idx, value.c_str(), static_cast<int>(value.size()), SQLITE_TRANSIENT);
}

} // namespace

UserDatabase::~UserDatabase() {
    if (m_db != nullptr) {
        sqlite3_close(m_db);
        m_db = nullptr;
    }
}

UserDatabase::UserDatabase(UserDatabase&& other) noexcept
    : m_db(other.m_db) {
    other.m_db = nullptr;
}

UserDatabase& UserDatabase::operator=(UserDatabase&& other) noexcept {
    if (this != &other) {
        if (m_db != nullptr) {
            sqlite3_close(m_db);
        }
        m_db = other.m_db;
        other.m_db = nullptr;
    }
    return *this;
}

Result<UserDatabase> UserDatabase::open(const std::filesystem::path& dbPath) {
    if (dbPath.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(dbPath.parent_path(), ec);
    }
    sqlite3* raw = nullptr;
    const std::string utf8Path = toUtf8(dbPath);
    const int rc = sqlite3_open_v2(
        utf8Path.c_str(), &raw, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr);
    if (rc != SQLITE_OK) {
        const auto err = sqliteError(raw, "sqlite3_open_v2");
        if (raw != nullptr) {
            sqlite3_close(raw);
        }
        return tl::unexpected(err);
    }
    UserDatabase db(raw);
    sqlite3_busy_timeout(db.m_db, 5000);
    if (auto r = db.initSchema(); !r) {
        return tl::unexpected(r.error());
    }
    return db;
}

Result<void> UserDatabase::initSchema() {
    static constexpr const char* kSchemaSql = R"sql(
PRAGMA journal_mode = WAL;
PRAGMA synchronous = NORMAL;
PRAGMA foreign_keys = ON;

CREATE TABLE IF NOT EXISTS meta (
    key TEXT PRIMARY KEY,
    value TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS loved (
    track_key TEXT PRIMARY KEY
);

CREATE TABLE IF NOT EXISTS track_stats (
    track_key TEXT PRIMARY KEY,
    play_count INTEGER NOT NULL DEFAULT 0,
    last_played_ms INTEGER NOT NULL DEFAULT 0
);

CREATE TABLE IF NOT EXISTS track_lyrics (
    track_key TEXT PRIMARY KEY,
    offset_ms INTEGER NOT NULL DEFAULT 0,
    custom_path TEXT NOT NULL DEFAULT ''
);

CREATE TABLE IF NOT EXISTS playlists (
    id TEXT PRIMARY KEY,
    name TEXT NOT NULL,
    position INTEGER NOT NULL
);

CREATE TABLE IF NOT EXISTS playlist_tracks (
    playlist_id TEXT NOT NULL,
    position INTEGER NOT NULL,
    track_key TEXT NOT NULL,
    PRIMARY KEY (playlist_id, position),
    FOREIGN KEY (playlist_id) REFERENCES playlists(id) ON DELETE CASCADE
);

CREATE TABLE IF NOT EXISTS saved_views (
    id TEXT PRIMARY KEY,
    name TEXT NOT NULL,
    filter TEXT NOT NULL DEFAULT '',
    quick_filter TEXT NOT NULL DEFAULT '',
    sort_by TEXT NOT NULL DEFAULT 'title',
    sort_desc INTEGER NOT NULL DEFAULT 0,
    position INTEGER NOT NULL
);

CREATE TABLE IF NOT EXISTS track_playback (
    track_key TEXT PRIMARY KEY,
    speed REAL NOT NULL DEFAULT 1.0,
    pitch_semitones REAL NOT NULL DEFAULT 0.0
);

CREATE TABLE IF NOT EXISTS track_media (
    track_key TEXT PRIMARY KEY,
    video_path TEXT NOT NULL DEFAULT '',
    video_offset_ms INTEGER NOT NULL DEFAULT 0
);

CREATE TABLE IF NOT EXISTS track_ratings (
    track_key TEXT PRIMARY KEY,
    rating INTEGER NOT NULL DEFAULT 0
);

CREATE TABLE IF NOT EXISTS loved_groups (
    group_id TEXT PRIMARY KEY
);

CREATE TABLE IF NOT EXISTS track_meta_overrides (
    track_key TEXT PRIMARY KEY,
    title TEXT NOT NULL DEFAULT '',
    artist TEXT NOT NULL DEFAULT '',
    album TEXT NOT NULL DEFAULT '',
    bpm REAL NOT NULL DEFAULT 0.0
);

CREATE TABLE IF NOT EXISTS play_events (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    track_key TEXT NOT NULL,
    played_at_ms INTEGER NOT NULL
);

CREATE INDEX IF NOT EXISTS idx_play_events_time ON play_events(played_at_ms);

CREATE TABLE IF NOT EXISTS radio_stations (
    id TEXT PRIMARY KEY,
    name TEXT NOT NULL,
    url TEXT NOT NULL,
    genre TEXT NOT NULL DEFAULT '',
    position INTEGER NOT NULL DEFAULT 0
);

CREATE TABLE IF NOT EXISTS podcast_feeds (
    id TEXT PRIMARY KEY,
    title TEXT NOT NULL,
    url TEXT NOT NULL,
    author TEXT NOT NULL DEFAULT '',
    position INTEGER NOT NULL DEFAULT 0
);

CREATE TABLE IF NOT EXISTS network_sources (
    id TEXT PRIMARY KEY,
    name TEXT NOT NULL,
    kind TEXT NOT NULL,
    url TEXT NOT NULL,
    username TEXT NOT NULL DEFAULT '',
    secret TEXT NOT NULL DEFAULT '',
    position INTEGER NOT NULL DEFAULT 0
);

CREATE TABLE IF NOT EXISTS track_tags (
    track_key TEXT NOT NULL,
    tag TEXT NOT NULL,
    PRIMARY KEY (track_key, tag)
);
CREATE INDEX IF NOT EXISTS idx_track_tags_tag ON track_tags(tag);

CREATE TABLE IF NOT EXISTS track_bookmarks (
    track_key TEXT NOT NULL,
    position_sec REAL NOT NULL,
    label TEXT NOT NULL DEFAULT '',
    PRIMARY KEY (track_key, position_sec)
);

CREATE TABLE IF NOT EXISTS track_kiai (
    track_key TEXT NOT NULL,
    start_sec REAL NOT NULL,
    end_sec REAL NOT NULL,
    PRIMARY KEY (track_key, start_sec)
);

CREATE TABLE IF NOT EXISTS eq_presets (
    name TEXT PRIMARY KEY,
    apo_text TEXT NOT NULL,
    position INTEGER NOT NULL DEFAULT 0
);

CREATE TABLE IF NOT EXISTS track_custom_artwork (
    track_key TEXT PRIMARY KEY,
    cover_path TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS artist_info_cache (
    artist_key TEXT PRIMARY KEY,
    name TEXT NOT NULL DEFAULT '',
    bio TEXT NOT NULL DEFAULT '',
    country TEXT NOT NULL DEFAULT '',
    active_years TEXT NOT NULL DEFAULT '',
    tags TEXT NOT NULL DEFAULT '',
    image_path TEXT NOT NULL DEFAULT '',
    source TEXT NOT NULL DEFAULT '',
    source_url TEXT NOT NULL DEFAULT '',
    updated_at_ms INTEGER NOT NULL DEFAULT 0
);

CREATE TABLE IF NOT EXISTS online_tracks (
    track_key TEXT PRIMARY KEY,
    plugin_id TEXT NOT NULL DEFAULT '',
    track_id TEXT NOT NULL DEFAULT '',
    title TEXT NOT NULL DEFAULT '',
    artist TEXT NOT NULL DEFAULT '',
    album TEXT NOT NULL DEFAULT '',
    cover_url TEXT NOT NULL DEFAULT '',
    source TEXT NOT NULL DEFAULT '',
    duration REAL NOT NULL DEFAULT 0.0,
    meta_json TEXT NOT NULL DEFAULT ''
);
)sql";

    if (auto r = execSql(m_db, kSchemaSql); !r) {
        return r;
    }

    Stmt stmt;
    if (sqlite3_prepare_v2(m_db, "INSERT OR REPLACE INTO meta(key, value) VALUES('schema_version', ?1);", -1,
                           &stmt.ptr, nullptr) != SQLITE_OK) {
        return tl::unexpected(sqliteError(m_db, "prepare meta"));
    }
    const std::string ver = std::to_string(kSchemaVersion);
    bindText(stmt.ptr, 1, ver);
    if (sqlite3_step(stmt.ptr) != SQLITE_DONE) {
        return tl::unexpected(sqliteError(m_db, "write schema_version"));
    }
    return {};
}

bool UserDatabase::isEmpty() const {
    static constexpr const char* kCheckSql = R"sql(
SELECT (SELECT COUNT(*) FROM loved)
     + (SELECT COUNT(*) FROM track_stats)
     + (SELECT COUNT(*) FROM track_lyrics)
     + (SELECT COUNT(*) FROM playlists)
     + (SELECT COUNT(*) FROM saved_views)
     + (SELECT COUNT(*) FROM track_playback)
     + (SELECT COUNT(*) FROM track_media)
     + (SELECT COUNT(*) FROM track_ratings)
     + (SELECT COUNT(*) FROM loved_groups)
     + (SELECT COUNT(*) FROM track_meta_overrides)
     + (SELECT COUNT(*) FROM play_events)
     + (SELECT COUNT(*) FROM radio_stations)
     + (SELECT COUNT(*) FROM podcast_feeds)
     + (SELECT COUNT(*) FROM network_sources)
     + (SELECT COUNT(*) FROM track_tags)
     + (SELECT COUNT(*) FROM track_bookmarks)
     + (SELECT COUNT(*) FROM track_kiai)
     + (SELECT COUNT(*) FROM eq_presets)
     + (SELECT COUNT(*) FROM track_custom_artwork)
     + (SELECT COUNT(*) FROM artist_info_cache)
     + (SELECT COUNT(*) FROM online_tracks);
)sql";
    Stmt stmt;
    if (sqlite3_prepare_v2(m_db, kCheckSql, -1, &stmt.ptr, nullptr) != SQLITE_OK) {
        return true;
    }
    return sqlite3_step(stmt.ptr) != SQLITE_ROW || sqlite3_column_int64(stmt.ptr, 0) == 0;
}

Result<UserSnapshot> UserDatabase::load() const {
    UserSnapshot out;

    {
        Stmt stmt;
        if (sqlite3_prepare_v2(m_db, "SELECT track_key FROM loved;", -1, &stmt.ptr, nullptr) != SQLITE_OK) {
            return tl::unexpected(sqliteError(m_db, "prepare load loved"));
        }
        while (sqlite3_step(stmt.ptr) == SQLITE_ROW) {
            out.loved.insert(colText(stmt.ptr, 0));
        }
    }

    {
        Stmt stmt;
        if (sqlite3_prepare_v2(m_db, "SELECT track_key, play_count, last_played_ms FROM track_stats;", -1,
                               &stmt.ptr, nullptr) != SQLITE_OK) {
            return tl::unexpected(sqliteError(m_db, "prepare load track_stats"));
        }
        while (sqlite3_step(stmt.ptr) == SQLITE_ROW) {
            const std::string key = colText(stmt.ptr, 0);
            const int cnt = sqlite3_column_int(stmt.ptr, 1);
            const std::int64_t ts = sqlite3_column_int64(stmt.ptr, 2);
            if (cnt > 0) {
                out.playCounts[key] = cnt;
            }
            if (ts > 0) {
                out.lastPlayedMs[key] = ts;
            }
        }
    }

    {
        Stmt stmt;
        if (sqlite3_prepare_v2(m_db, "SELECT track_key, offset_ms, custom_path FROM track_lyrics;", -1,
                               &stmt.ptr, nullptr) != SQLITE_OK) {
            return tl::unexpected(sqliteError(m_db, "prepare load track_lyrics"));
        }
        while (sqlite3_step(stmt.ptr) == SQLITE_ROW) {
            const std::string key = colText(stmt.ptr, 0);
            const int offset = sqlite3_column_int(stmt.ptr, 1);
            const std::string custom = colText(stmt.ptr, 2);
            if (offset != 0) {
                out.lyricOffsetsMs[key] = offset;
            }
            if (!custom.empty()) {
                out.customLyrics[key] = custom;
            }
        }
    }

    {
        Stmt plStmt;
        if (sqlite3_prepare_v2(m_db, "SELECT id, name FROM playlists ORDER BY position ASC;", -1, &plStmt.ptr,
                               nullptr) != SQLITE_OK) {
            return tl::unexpected(sqliteError(m_db, "prepare load playlists"));
        }
        Stmt trStmt;
        if (sqlite3_prepare_v2(
                m_db, "SELECT track_key FROM playlist_tracks WHERE playlist_id = ?1 ORDER BY position ASC;",
                -1, &trStmt.ptr, nullptr) != SQLITE_OK) {
            return tl::unexpected(sqliteError(m_db, "prepare load playlist_tracks"));
        }
        while (sqlite3_step(plStmt.ptr) == SQLITE_ROW) {
            UserPlaylist pl;
            pl.id = colText(plStmt.ptr, 0);
            pl.name = colText(plStmt.ptr, 1);
            sqlite3_reset(trStmt.ptr);
            sqlite3_clear_bindings(trStmt.ptr);
            bindText(trStmt.ptr, 1, pl.id);
            while (sqlite3_step(trStmt.ptr) == SQLITE_ROW) {
                pl.tracks.push_back(colText(trStmt.ptr, 0));
            }
            out.playlists.push_back(std::move(pl));
        }
    }

    {
        Stmt svStmt;
        if (sqlite3_prepare_v2(m_db,
                               "SELECT id, name, filter, quick_filter, sort_by, sort_desc FROM saved_views "
                               "ORDER BY position ASC;",
                               -1, &svStmt.ptr, nullptr) != SQLITE_OK) {
            return tl::unexpected(sqliteError(m_db, "prepare load saved_views"));
        }
        while (sqlite3_step(svStmt.ptr) == SQLITE_ROW) {
            SavedView view;
            view.id = colText(svStmt.ptr, 0);
            view.name = colText(svStmt.ptr, 1);
            view.filter = colText(svStmt.ptr, 2);
            view.quickFilter = colText(svStmt.ptr, 3);
            view.sortBy = colText(svStmt.ptr, 4);
            view.sortDescending = sqlite3_column_int(svStmt.ptr, 5) != 0;
            out.savedViews.push_back(std::move(view));
        }
    }

    {
        Stmt pbStmt;
        if (sqlite3_prepare_v2(m_db, "SELECT track_key, speed, pitch_semitones FROM track_playback;", -1,
                               &pbStmt.ptr, nullptr) != SQLITE_OK) {
            return tl::unexpected(sqliteError(m_db, "prepare load track_playback"));
        }
        while (sqlite3_step(pbStmt.ptr) == SQLITE_ROW) {
            const std::string key = colText(pbStmt.ptr, 0);
            TrackPlaybackPrefs prefs;
            prefs.speed = sqlite3_column_double(pbStmt.ptr, 1);
            prefs.pitchSemitones = sqlite3_column_double(pbStmt.ptr, 2);
            if (!key.empty()) {
                out.trackPlayback[key] = prefs;
            }
        }
    }

    {
        Stmt medStmt;
        if (sqlite3_prepare_v2(m_db, "SELECT track_key, video_path, video_offset_ms FROM track_media;", -1,
                               &medStmt.ptr, nullptr) != SQLITE_OK) {
            return tl::unexpected(sqliteError(m_db, "prepare load track_media"));
        }
        while (sqlite3_step(medStmt.ptr) == SQLITE_ROW) {
            const std::string key = colText(medStmt.ptr, 0);
            TrackMediaBinding binding;
            binding.videoPath = colText(medStmt.ptr, 1);
            binding.videoOffsetMs = sqlite3_column_int(medStmt.ptr, 2);
            if (!key.empty() && !binding.videoPath.empty()) {
                out.trackMedia[key] = std::move(binding);
            }
        }
    }

    {
        Stmt ratStmt;
        if (sqlite3_prepare_v2(m_db, "SELECT track_key, rating FROM track_ratings;", -1, &ratStmt.ptr,
                               nullptr) != SQLITE_OK) {
            return tl::unexpected(sqliteError(m_db, "prepare load track_ratings"));
        }
        while (sqlite3_step(ratStmt.ptr) == SQLITE_ROW) {
            const std::string key = colText(ratStmt.ptr, 0);
            const int rating = sqlite3_column_int(ratStmt.ptr, 1);
            if (!key.empty() && rating >= 1 && rating <= 5) {
                out.trackRatings[key] = rating;
            }
        }
    }

    {
        Stmt grpStmt;
        if (sqlite3_prepare_v2(m_db, "SELECT group_id FROM loved_groups;", -1, &grpStmt.ptr, nullptr) !=
            SQLITE_OK) {
            return tl::unexpected(sqliteError(m_db, "prepare load loved_groups"));
        }
        while (sqlite3_step(grpStmt.ptr) == SQLITE_ROW) {
            const std::string id = colText(grpStmt.ptr, 0);
            if (!id.empty()) {
                out.lovedGroups.insert(id);
            }
        }
    }

    {
        Stmt metaStmt;
        if (sqlite3_prepare_v2(m_db, "SELECT track_key, title, artist, album, bpm FROM track_meta_overrides;",
                               -1, &metaStmt.ptr, nullptr) != SQLITE_OK) {
            return tl::unexpected(sqliteError(m_db, "prepare load track_meta_overrides"));
        }
        while (sqlite3_step(metaStmt.ptr) == SQLITE_ROW) {
            const std::string key = colText(metaStmt.ptr, 0);
            TrackMetadataOverride ov;
            ov.title = colText(metaStmt.ptr, 1);
            ov.artist = colText(metaStmt.ptr, 2);
            ov.album = colText(metaStmt.ptr, 3);
            ov.bpm = sqlite3_column_double(metaStmt.ptr, 4);
            if (!key.empty() &&
                (!ov.title.empty() || !ov.artist.empty() || !ov.album.empty() || ov.bpm > 0.0)) {
                out.trackMetaOverrides[key] = std::move(ov);
            }
        }
    }

    {
        Stmt evStmt;
        if (sqlite3_prepare_v2(m_db,
                               "SELECT track_key, played_at_ms FROM play_events ORDER BY played_at_ms ASC;",
                               -1, &evStmt.ptr, nullptr) != SQLITE_OK) {
            return tl::unexpected(sqliteError(m_db, "prepare load play_events"));
        }
        while (sqlite3_step(evStmt.ptr) == SQLITE_ROW) {
            const std::string key = colText(evStmt.ptr, 0);
            const std::int64_t ts = sqlite3_column_int64(evStmt.ptr, 1);
            if (!key.empty() && ts > 0) {
                out.playEvents.push_back({key, ts});
            }
        }
    }

    {
        Stmt radStmt;
        if (sqlite3_prepare_v2(m_db, "SELECT id, name, url, genre FROM radio_stations ORDER BY position ASC;",
                               -1, &radStmt.ptr, nullptr) != SQLITE_OK) {
            return tl::unexpected(sqliteError(m_db, "prepare load radio_stations"));
        }
        while (sqlite3_step(radStmt.ptr) == SQLITE_ROW) {
            RadioStation st;
            st.id = colText(radStmt.ptr, 0);
            st.name = colText(radStmt.ptr, 1);
            st.url = colText(radStmt.ptr, 2);
            st.genre = colText(radStmt.ptr, 3);
            if (!st.id.empty() && !st.url.empty()) {
                out.radioStations.push_back(std::move(st));
            }
        }
    }

    {
        Stmt podStmt;
        if (sqlite3_prepare_v2(m_db,
                               "SELECT id, title, url, author FROM podcast_feeds ORDER BY position ASC;", -1,
                               &podStmt.ptr, nullptr) != SQLITE_OK) {
            return tl::unexpected(sqliteError(m_db, "prepare load podcast_feeds"));
        }
        while (sqlite3_step(podStmt.ptr) == SQLITE_ROW) {
            PodcastFeed feed;
            feed.id = colText(podStmt.ptr, 0);
            feed.title = colText(podStmt.ptr, 1);
            feed.url = colText(podStmt.ptr, 2);
            feed.author = colText(podStmt.ptr, 3);
            if (!feed.id.empty() && !feed.url.empty()) {
                out.podcastFeeds.push_back(std::move(feed));
            }
        }
    }

    {
        Stmt netStmt;
        if (sqlite3_prepare_v2(
                m_db,
                "SELECT id, name, kind, url, username, secret FROM network_sources ORDER BY position ASC;",
                -1, &netStmt.ptr, nullptr) != SQLITE_OK) {
            return tl::unexpected(sqliteError(m_db, "prepare load network_sources"));
        }
        while (sqlite3_step(netStmt.ptr) == SQLITE_ROW) {
            NetworkSource src;
            src.id = colText(netStmt.ptr, 0);
            src.name = colText(netStmt.ptr, 1);
            src.kind = colText(netStmt.ptr, 2);
            src.url = colText(netStmt.ptr, 3);
            src.username = colText(netStmt.ptr, 4);
            src.secret = colText(netStmt.ptr, 5);
            if (!src.id.empty() && !src.url.empty()) {
                out.networkSources.push_back(std::move(src));
            }
        }
    }

    {
        Stmt tagStmt;
        if (sqlite3_prepare_v2(m_db, "SELECT track_key, tag FROM track_tags ORDER BY track_key ASC, tag ASC;",
                               -1, &tagStmt.ptr, nullptr) != SQLITE_OK) {
            return tl::unexpected(sqliteError(m_db, "prepare load track_tags"));
        }
        while (sqlite3_step(tagStmt.ptr) == SQLITE_ROW) {
            const std::string key = colText(tagStmt.ptr, 0);
            const std::string tag = colText(tagStmt.ptr, 1);
            if (!key.empty() && !tag.empty()) {
                out.trackTags[key].push_back(tag);
            }
        }
    }

    {
        Stmt bmStmt;
        if (sqlite3_prepare_v2(
                m_db,
                "SELECT track_key, position_sec, label FROM track_bookmarks ORDER BY track_key ASC, "
                "position_sec ASC;",
                -1, &bmStmt.ptr, nullptr) != SQLITE_OK) {
            return tl::unexpected(sqliteError(m_db, "prepare load track_bookmarks"));
        }
        while (sqlite3_step(bmStmt.ptr) == SQLITE_ROW) {
            const std::string key = colText(bmStmt.ptr, 0);
            const double pos = sqlite3_column_double(bmStmt.ptr, 1);
            const std::string label = colText(bmStmt.ptr, 2);
            if (!key.empty() && pos >= 0.0) {
                out.trackBookmarks[key].push_back({pos, label});
            }
        }
    }

    {
        Stmt kiaiStmt;
        if (sqlite3_prepare_v2(
                m_db,
                "SELECT track_key, start_sec, end_sec FROM track_kiai ORDER BY track_key ASC, start_sec ASC;",
                -1, &kiaiStmt.ptr, nullptr) != SQLITE_OK) {
            return tl::unexpected(sqliteError(m_db, "prepare load track_kiai"));
        }
        while (sqlite3_step(kiaiStmt.ptr) == SQLITE_ROW) {
            const std::string key = colText(kiaiStmt.ptr, 0);
            const double startSec = sqlite3_column_double(kiaiStmt.ptr, 1);
            const double endSec = sqlite3_column_double(kiaiStmt.ptr, 2);
            if (!key.empty() && startSec >= 0.0 && endSec > startSec) {
                out.trackKiai[key].push_back({startSec, endSec});
            }
        }
    }

    {
        Stmt eqStmt;
        if (sqlite3_prepare_v2(m_db, "SELECT name, apo_text FROM eq_presets ORDER BY position ASC, name ASC;",
                               -1, &eqStmt.ptr, nullptr) != SQLITE_OK) {
            return tl::unexpected(sqliteError(m_db, "prepare load eq_presets"));
        }
        while (sqlite3_step(eqStmt.ptr) == SQLITE_ROW) {
            const std::string name = colText(eqStmt.ptr, 0);
            const std::string apo = colText(eqStmt.ptr, 1);
            if (!name.empty() && !apo.empty()) {
                out.eqPresets.push_back({name, apo});
            }
        }
    }

    {
        Stmt artStmt;
        if (sqlite3_prepare_v2(m_db, "SELECT track_key, cover_path FROM track_custom_artwork;", -1,
                               &artStmt.ptr, nullptr) != SQLITE_OK) {
            return tl::unexpected(sqliteError(m_db, "prepare load track_custom_artwork"));
        }
        while (sqlite3_step(artStmt.ptr) == SQLITE_ROW) {
            const std::string key = colText(artStmt.ptr, 0);
            const std::string path = colText(artStmt.ptr, 1);
            if (!key.empty() && !path.empty()) {
                out.customArtwork[key] = path;
            }
        }
    }

    {
        Stmt artistStmt;
        if (sqlite3_prepare_v2(m_db,
                               "SELECT artist_key, name, bio, country, active_years, tags, image_path, "
                               "source, source_url, updated_at_ms FROM artist_info_cache;",
                               -1, &artistStmt.ptr, nullptr) != SQLITE_OK) {
            return tl::unexpected(sqliteError(m_db, "prepare load artist_info_cache"));
        }
        while (sqlite3_step(artistStmt.ptr) == SQLITE_ROW) {
            const std::string key = colText(artistStmt.ptr, 0);
            if (key.empty()) {
                continue;
            }
            ArtistInfoRecord rec;
            rec.name = colText(artistStmt.ptr, 1);
            rec.bio = colText(artistStmt.ptr, 2);
            rec.country = colText(artistStmt.ptr, 3);
            rec.activeYears = colText(artistStmt.ptr, 4);
            rec.tags = colText(artistStmt.ptr, 5);
            rec.imagePath = colText(artistStmt.ptr, 6);
            rec.source = colText(artistStmt.ptr, 7);
            rec.sourceUrl = colText(artistStmt.ptr, 8);
            rec.updatedAtMs = sqlite3_column_int64(artistStmt.ptr, 9);
            out.artistInfo[key] = std::move(rec);
        }
    }

    {
        Stmt onlineStmt;
        if (sqlite3_prepare_v2(m_db,
                               "SELECT track_key, plugin_id, track_id, title, artist, album, cover_url, "
                               "source, duration, meta_json FROM online_tracks;",
                               -1, &onlineStmt.ptr, nullptr) != SQLITE_OK) {
            return tl::unexpected(sqliteError(m_db, "prepare load online_tracks"));
        }
        while (sqlite3_step(onlineStmt.ptr) == SQLITE_ROW) {
            const std::string key = colText(onlineStmt.ptr, 0);
            if (key.empty()) {
                continue;
            }
            OnlineTrackRecord rec;
            rec.pluginId = colText(onlineStmt.ptr, 1);
            rec.trackId = colText(onlineStmt.ptr, 2);
            rec.title = colText(onlineStmt.ptr, 3);
            rec.artist = colText(onlineStmt.ptr, 4);
            rec.album = colText(onlineStmt.ptr, 5);
            rec.coverUrl = colText(onlineStmt.ptr, 6);
            rec.source = colText(onlineStmt.ptr, 7);
            rec.duration = sqlite3_column_double(onlineStmt.ptr, 8);
            rec.metaJson = colText(onlineStmt.ptr, 9);
            out.onlineTracks[key] = std::move(rec);
        }
    }

    return out;
}

Result<void> UserDatabase::save(const UserSnapshot& s) {
    if (auto r = execSql(m_db, "BEGIN IMMEDIATE;"); !r) {
        return r;
    }
    auto rollback = [&] {
        (void)execSql(m_db, "ROLLBACK;");
    };

    if (auto r = execSql(m_db, "DELETE FROM loved; DELETE FROM track_stats; DELETE FROM track_lyrics; "
                               "DELETE FROM playlist_tracks; DELETE FROM playlists; DELETE FROM saved_views; "
                               "DELETE FROM track_playback; DELETE FROM track_media; "
                               "DELETE FROM track_ratings; DELETE FROM loved_groups; "
                               "DELETE FROM track_meta_overrides; DELETE FROM play_events; "
                               "DELETE FROM radio_stations; DELETE FROM podcast_feeds; "
                               "DELETE FROM network_sources; DELETE FROM track_tags; "
                               "DELETE FROM track_bookmarks; DELETE FROM track_kiai; DELETE FROM eq_presets; "
                               "DELETE FROM track_custom_artwork; DELETE FROM artist_info_cache; "
                               "DELETE FROM online_tracks;");
        !r) {
        rollback();
        return r;
    }

    {
        Stmt stmt;
        if (sqlite3_prepare_v2(m_db, "INSERT INTO loved(track_key) VALUES(?1);", -1, &stmt.ptr, nullptr) !=
            SQLITE_OK) {
            const auto err = sqliteError(m_db, "prepare insert loved");
            rollback();
            return tl::unexpected(err);
        }
        for (const std::string& key : s.loved) {
            sqlite3_reset(stmt.ptr);
            sqlite3_clear_bindings(stmt.ptr);
            bindText(stmt.ptr, 1, key);
            if (sqlite3_step(stmt.ptr) != SQLITE_DONE) {
                const auto err = sqliteError(m_db, "insert loved");
                rollback();
                return tl::unexpected(err);
            }
        }
    }

    {
        std::unordered_set<std::string> statKeys;
        for (const auto& [k, _] : s.playCounts) {
            statKeys.insert(k);
        }
        for (const auto& [k, _] : s.lastPlayedMs) {
            statKeys.insert(k);
        }
        Stmt stmt;
        if (sqlite3_prepare_v2(
                m_db, "INSERT INTO track_stats(track_key, play_count, last_played_ms) VALUES(?1, ?2, ?3);",
                -1, &stmt.ptr, nullptr) != SQLITE_OK) {
            const auto err = sqliteError(m_db, "prepare insert track_stats");
            rollback();
            return tl::unexpected(err);
        }
        for (const std::string& key : statKeys) {
            const auto cIt = s.playCounts.find(key);
            const auto tIt = s.lastPlayedMs.find(key);
            sqlite3_reset(stmt.ptr);
            sqlite3_clear_bindings(stmt.ptr);
            bindText(stmt.ptr, 1, key);
            sqlite3_bind_int(stmt.ptr, 2, cIt != s.playCounts.end() ? cIt->second : 0);
            sqlite3_bind_int64(stmt.ptr, 3, tIt != s.lastPlayedMs.end() ? tIt->second : 0);
            if (sqlite3_step(stmt.ptr) != SQLITE_DONE) {
                const auto err = sqliteError(m_db, "insert track_stats");
                rollback();
                return tl::unexpected(err);
            }
        }
    }

    {
        std::unordered_set<std::string> lyricKeys;
        for (const auto& [k, _] : s.lyricOffsetsMs) {
            lyricKeys.insert(k);
        }
        for (const auto& [k, _] : s.customLyrics) {
            lyricKeys.insert(k);
        }
        Stmt stmt;
        if (sqlite3_prepare_v2(
                m_db, "INSERT INTO track_lyrics(track_key, offset_ms, custom_path) VALUES(?1, ?2, ?3);", -1,
                &stmt.ptr, nullptr) != SQLITE_OK) {
            const auto err = sqliteError(m_db, "prepare insert track_lyrics");
            rollback();
            return tl::unexpected(err);
        }
        for (const std::string& key : lyricKeys) {
            const auto oIt = s.lyricOffsetsMs.find(key);
            const auto pIt = s.customLyrics.find(key);
            sqlite3_reset(stmt.ptr);
            sqlite3_clear_bindings(stmt.ptr);
            bindText(stmt.ptr, 1, key);
            sqlite3_bind_int(stmt.ptr, 2, oIt != s.lyricOffsetsMs.end() ? oIt->second : 0);
            bindText(stmt.ptr, 3, pIt != s.customLyrics.end() ? pIt->second : std::string());
            if (sqlite3_step(stmt.ptr) != SQLITE_DONE) {
                const auto err = sqliteError(m_db, "insert track_lyrics");
                rollback();
                return tl::unexpected(err);
            }
        }
    }

    {
        Stmt plStmt;
        if (sqlite3_prepare_v2(m_db, "INSERT INTO playlists(id, name, position) VALUES(?1, ?2, ?3);", -1,
                               &plStmt.ptr, nullptr) != SQLITE_OK) {
            const auto err = sqliteError(m_db, "prepare insert playlists");
            rollback();
            return tl::unexpected(err);
        }
        Stmt trStmt;
        if (sqlite3_prepare_v2(
                m_db, "INSERT INTO playlist_tracks(playlist_id, position, track_key) VALUES(?1, ?2, ?3);", -1,
                &trStmt.ptr, nullptr) != SQLITE_OK) {
            const auto err = sqliteError(m_db, "prepare insert playlist_tracks");
            rollback();
            return tl::unexpected(err);
        }
        for (std::size_t i = 0; i < s.playlists.size(); ++i) {
            const UserPlaylist& pl = s.playlists[i];
            sqlite3_reset(plStmt.ptr);
            sqlite3_clear_bindings(plStmt.ptr);
            bindText(plStmt.ptr, 1, pl.id);
            bindText(plStmt.ptr, 2, pl.name);
            sqlite3_bind_int(plStmt.ptr, 3, static_cast<int>(i));
            if (sqlite3_step(plStmt.ptr) != SQLITE_DONE) {
                const auto err = sqliteError(m_db, "insert playlist");
                rollback();
                return tl::unexpected(err);
            }
            for (std::size_t t = 0; t < pl.tracks.size(); ++t) {
                sqlite3_reset(trStmt.ptr);
                sqlite3_clear_bindings(trStmt.ptr);
                bindText(trStmt.ptr, 1, pl.id);
                sqlite3_bind_int(trStmt.ptr, 2, static_cast<int>(t));
                bindText(trStmt.ptr, 3, pl.tracks[t]);
                if (sqlite3_step(trStmt.ptr) != SQLITE_DONE) {
                    const auto err = sqliteError(m_db, "insert playlist_track");
                    rollback();
                    return tl::unexpected(err);
                }
            }
        }
    }

    {
        Stmt svStmt;
        if (sqlite3_prepare_v2(m_db,
                               "INSERT INTO saved_views(id, name, filter, quick_filter, sort_by, sort_desc, "
                               "position) VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7);",
                               -1, &svStmt.ptr, nullptr) != SQLITE_OK) {
            const auto err = sqliteError(m_db, "prepare insert saved_views");
            rollback();
            return tl::unexpected(err);
        }
        for (std::size_t i = 0; i < s.savedViews.size(); ++i) {
            const SavedView& v = s.savedViews[i];
            sqlite3_reset(svStmt.ptr);
            sqlite3_clear_bindings(svStmt.ptr);
            bindText(svStmt.ptr, 1, v.id);
            bindText(svStmt.ptr, 2, v.name);
            bindText(svStmt.ptr, 3, v.filter);
            bindText(svStmt.ptr, 4, v.quickFilter);
            bindText(svStmt.ptr, 5, v.sortBy);
            sqlite3_bind_int(svStmt.ptr, 6, v.sortDescending ? 1 : 0);
            sqlite3_bind_int(svStmt.ptr, 7, static_cast<int>(i));
            if (sqlite3_step(svStmt.ptr) != SQLITE_DONE) {
                const auto err = sqliteError(m_db, "insert saved_view");
                rollback();
                return tl::unexpected(err);
            }
        }
    }

    {
        Stmt pbStmt;
        if (sqlite3_prepare_v2(
                m_db, "INSERT INTO track_playback(track_key, speed, pitch_semitones) VALUES(?1, ?2, ?3);", -1,
                &pbStmt.ptr, nullptr) != SQLITE_OK) {
            const auto err = sqliteError(m_db, "prepare insert track_playback");
            rollback();
            return tl::unexpected(err);
        }
        for (const auto& [key, prefs] : s.trackPlayback) {
            sqlite3_reset(pbStmt.ptr);
            sqlite3_clear_bindings(pbStmt.ptr);
            bindText(pbStmt.ptr, 1, key);
            sqlite3_bind_double(pbStmt.ptr, 2, prefs.speed);
            sqlite3_bind_double(pbStmt.ptr, 3, prefs.pitchSemitones);
            if (sqlite3_step(pbStmt.ptr) != SQLITE_DONE) {
                const auto err = sqliteError(m_db, "insert track_playback");
                rollback();
                return tl::unexpected(err);
            }
        }
    }

    {
        Stmt medStmt;
        if (sqlite3_prepare_v2(
                m_db, "INSERT INTO track_media(track_key, video_path, video_offset_ms) VALUES(?1, ?2, ?3);",
                -1, &medStmt.ptr, nullptr) != SQLITE_OK) {
            const auto err = sqliteError(m_db, "prepare insert track_media");
            rollback();
            return tl::unexpected(err);
        }
        for (const auto& [key, media] : s.trackMedia) {
            if (media.videoPath.empty()) {
                continue;
            }
            sqlite3_reset(medStmt.ptr);
            sqlite3_clear_bindings(medStmt.ptr);
            bindText(medStmt.ptr, 1, key);
            bindText(medStmt.ptr, 2, media.videoPath);
            sqlite3_bind_int(medStmt.ptr, 3, media.videoOffsetMs);
            if (sqlite3_step(medStmt.ptr) != SQLITE_DONE) {
                const auto err = sqliteError(m_db, "insert track_media");
                rollback();
                return tl::unexpected(err);
            }
        }
    }

    {
        Stmt ratStmt;
        if (sqlite3_prepare_v2(m_db, "INSERT INTO track_ratings(track_key, rating) VALUES(?1, ?2);", -1,
                               &ratStmt.ptr, nullptr) != SQLITE_OK) {
            const auto err = sqliteError(m_db, "prepare insert track_ratings");
            rollback();
            return tl::unexpected(err);
        }
        for (const auto& [key, rating] : s.trackRatings) {
            if (key.empty() || rating < 1 || rating > 5) {
                continue;
            }
            sqlite3_reset(ratStmt.ptr);
            sqlite3_clear_bindings(ratStmt.ptr);
            bindText(ratStmt.ptr, 1, key);
            sqlite3_bind_int(ratStmt.ptr, 2, rating);
            if (sqlite3_step(ratStmt.ptr) != SQLITE_DONE) {
                const auto err = sqliteError(m_db, "insert track_ratings");
                rollback();
                return tl::unexpected(err);
            }
        }
    }

    {
        Stmt grpStmt;
        if (sqlite3_prepare_v2(m_db, "INSERT INTO loved_groups(group_id) VALUES(?1);", -1, &grpStmt.ptr,
                               nullptr) != SQLITE_OK) {
            const auto err = sqliteError(m_db, "prepare insert loved_groups");
            rollback();
            return tl::unexpected(err);
        }
        for (const std::string& id : s.lovedGroups) {
            if (id.empty()) {
                continue;
            }
            sqlite3_reset(grpStmt.ptr);
            sqlite3_clear_bindings(grpStmt.ptr);
            bindText(grpStmt.ptr, 1, id);
            if (sqlite3_step(grpStmt.ptr) != SQLITE_DONE) {
                const auto err = sqliteError(m_db, "insert loved_groups");
                rollback();
                return tl::unexpected(err);
            }
        }
    }

    {
        Stmt metaStmt;
        if (sqlite3_prepare_v2(m_db,
                               "INSERT INTO track_meta_overrides(track_key, title, artist, album, bpm) "
                               "VALUES(?1, ?2, ?3, ?4, ?5);",
                               -1, &metaStmt.ptr, nullptr) != SQLITE_OK) {
            const auto err = sqliteError(m_db, "prepare insert track_meta_overrides");
            rollback();
            return tl::unexpected(err);
        }
        for (const auto& [key, ov] : s.trackMetaOverrides) {
            if (key.empty() || (ov.title.empty() && ov.artist.empty() && ov.album.empty() && ov.bpm <= 0.0)) {
                continue;
            }
            sqlite3_reset(metaStmt.ptr);
            sqlite3_clear_bindings(metaStmt.ptr);
            bindText(metaStmt.ptr, 1, key);
            bindText(metaStmt.ptr, 2, ov.title);
            bindText(metaStmt.ptr, 3, ov.artist);
            bindText(metaStmt.ptr, 4, ov.album);
            sqlite3_bind_double(metaStmt.ptr, 5, ov.bpm > 0.0 ? ov.bpm : 0.0);
            if (sqlite3_step(metaStmt.ptr) != SQLITE_DONE) {
                const auto err = sqliteError(m_db, "insert track_meta_overrides");
                rollback();
                return tl::unexpected(err);
            }
        }
    }

    {
        Stmt evStmt;
        if (sqlite3_prepare_v2(m_db, "INSERT INTO play_events(track_key, played_at_ms) VALUES(?1, ?2);", -1,
                               &evStmt.ptr, nullptr) != SQLITE_OK) {
            const auto err = sqliteError(m_db, "prepare insert play_events");
            rollback();
            return tl::unexpected(err);
        }
        // Keep the most recent 10,000 timestamped play events so user.db stays compact and fast.
        constexpr std::size_t kMaxPlayEvents = 10000;
        const std::size_t startIdx =
            s.playEvents.size() > kMaxPlayEvents ? (s.playEvents.size() - kMaxPlayEvents) : 0;
        for (std::size_t i = startIdx; i < s.playEvents.size(); ++i) {
            const PlayEvent& ev = s.playEvents[i];
            if (ev.trackKey.empty() || ev.playedAtMs <= 0) {
                continue;
            }
            sqlite3_reset(evStmt.ptr);
            sqlite3_clear_bindings(evStmt.ptr);
            bindText(evStmt.ptr, 1, ev.trackKey);
            sqlite3_bind_int64(evStmt.ptr, 2, ev.playedAtMs);
            if (sqlite3_step(evStmt.ptr) != SQLITE_DONE) {
                const auto err = sqliteError(m_db, "insert play_events");
                rollback();
                return tl::unexpected(err);
            }
        }
    }

    {
        Stmt radStmt;
        if (sqlite3_prepare_v2(
                m_db,
                "INSERT INTO radio_stations(id, name, url, genre, position) VALUES(?1, ?2, ?3, ?4, ?5);", -1,
                &radStmt.ptr, nullptr) != SQLITE_OK) {
            const auto err = sqliteError(m_db, "prepare insert radio_stations");
            rollback();
            return tl::unexpected(err);
        }
        for (std::size_t i = 0; i < s.radioStations.size(); ++i) {
            const RadioStation& st = s.radioStations[i];
            if (st.id.empty() || st.url.empty()) {
                continue;
            }
            sqlite3_reset(radStmt.ptr);
            sqlite3_clear_bindings(radStmt.ptr);
            bindText(radStmt.ptr, 1, st.id);
            bindText(radStmt.ptr, 2, st.name);
            bindText(radStmt.ptr, 3, st.url);
            bindText(radStmt.ptr, 4, st.genre);
            sqlite3_bind_int(radStmt.ptr, 5, static_cast<int>(i));
            if (sqlite3_step(radStmt.ptr) != SQLITE_DONE) {
                const auto err = sqliteError(m_db, "insert radio_stations");
                rollback();
                return tl::unexpected(err);
            }
        }
    }

    {
        Stmt podStmt;
        if (sqlite3_prepare_v2(
                m_db,
                "INSERT INTO podcast_feeds(id, title, url, author, position) VALUES(?1, ?2, ?3, ?4, ?5);", -1,
                &podStmt.ptr, nullptr) != SQLITE_OK) {
            const auto err = sqliteError(m_db, "prepare insert podcast_feeds");
            rollback();
            return tl::unexpected(err);
        }
        for (std::size_t i = 0; i < s.podcastFeeds.size(); ++i) {
            const PodcastFeed& feed = s.podcastFeeds[i];
            if (feed.id.empty() || feed.url.empty()) {
                continue;
            }
            sqlite3_reset(podStmt.ptr);
            sqlite3_clear_bindings(podStmt.ptr);
            bindText(podStmt.ptr, 1, feed.id);
            bindText(podStmt.ptr, 2, feed.title);
            bindText(podStmt.ptr, 3, feed.url);
            bindText(podStmt.ptr, 4, feed.author);
            sqlite3_bind_int(podStmt.ptr, 5, static_cast<int>(i));
            if (sqlite3_step(podStmt.ptr) != SQLITE_DONE) {
                const auto err = sqliteError(m_db, "insert podcast_feeds");
                rollback();
                return tl::unexpected(err);
            }
        }
    }

    {
        Stmt netStmt;
        if (sqlite3_prepare_v2(m_db,
                               "INSERT INTO network_sources(id, name, kind, url, username, secret, position) "
                               "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7);",
                               -1, &netStmt.ptr, nullptr) != SQLITE_OK) {
            const auto err = sqliteError(m_db, "prepare insert network_sources");
            rollback();
            return tl::unexpected(err);
        }
        for (std::size_t i = 0; i < s.networkSources.size(); ++i) {
            const NetworkSource& src = s.networkSources[i];
            if (src.id.empty() || src.url.empty()) {
                continue;
            }
            sqlite3_reset(netStmt.ptr);
            sqlite3_clear_bindings(netStmt.ptr);
            bindText(netStmt.ptr, 1, src.id);
            bindText(netStmt.ptr, 2, src.name);
            bindText(netStmt.ptr, 3, src.kind);
            bindText(netStmt.ptr, 4, src.url);
            bindText(netStmt.ptr, 5, src.username);
            bindText(netStmt.ptr, 6, src.secret);
            sqlite3_bind_int(netStmt.ptr, 7, static_cast<int>(i));
            if (sqlite3_step(netStmt.ptr) != SQLITE_DONE) {
                const auto err = sqliteError(m_db, "insert network_sources");
                rollback();
                return tl::unexpected(err);
            }
        }
    }

    {
        Stmt tagStmt;
        if (sqlite3_prepare_v2(m_db, "INSERT OR IGNORE INTO track_tags(track_key, tag) VALUES(?1, ?2);", -1,
                               &tagStmt.ptr, nullptr) != SQLITE_OK) {
            const auto err = sqliteError(m_db, "prepare insert track_tags");
            rollback();
            return tl::unexpected(err);
        }
        for (const auto& [key, tags] : s.trackTags) {
            if (key.empty()) {
                continue;
            }
            for (const std::string& tag : tags) {
                if (tag.empty()) {
                    continue;
                }
                sqlite3_reset(tagStmt.ptr);
                sqlite3_clear_bindings(tagStmt.ptr);
                bindText(tagStmt.ptr, 1, key);
                bindText(tagStmt.ptr, 2, tag);
                if (sqlite3_step(tagStmt.ptr) != SQLITE_DONE) {
                    const auto err = sqliteError(m_db, "insert track_tags");
                    rollback();
                    return tl::unexpected(err);
                }
            }
        }
    }

    {
        Stmt bmStmt;
        if (sqlite3_prepare_v2(
                m_db,
                "INSERT OR REPLACE INTO track_bookmarks(track_key, position_sec, label) VALUES(?1, ?2, ?3);",
                -1, &bmStmt.ptr, nullptr) != SQLITE_OK) {
            const auto err = sqliteError(m_db, "prepare insert track_bookmarks");
            rollback();
            return tl::unexpected(err);
        }
        for (const auto& [key, bms] : s.trackBookmarks) {
            if (key.empty()) {
                continue;
            }
            for (const auto& bm : bms) {
                if (bm.positionSec < 0.0) {
                    continue;
                }
                sqlite3_reset(bmStmt.ptr);
                sqlite3_clear_bindings(bmStmt.ptr);
                bindText(bmStmt.ptr, 1, key);
                sqlite3_bind_double(bmStmt.ptr, 2, bm.positionSec);
                bindText(bmStmt.ptr, 3, bm.label);
                if (sqlite3_step(bmStmt.ptr) != SQLITE_DONE) {
                    const auto err = sqliteError(m_db, "insert track_bookmarks");
                    rollback();
                    return tl::unexpected(err);
                }
            }
        }
    }

    {
        Stmt kiaiStmt;
        if (sqlite3_prepare_v2(
                m_db, "INSERT OR REPLACE INTO track_kiai(track_key, start_sec, end_sec) VALUES(?1, ?2, ?3);",
                -1, &kiaiStmt.ptr, nullptr) != SQLITE_OK) {
            const auto err = sqliteError(m_db, "prepare insert track_kiai");
            rollback();
            return tl::unexpected(err);
        }
        for (const auto& [key, ivs] : s.trackKiai) {
            if (key.empty()) {
                continue;
            }
            for (const auto& iv : ivs) {
                if (iv.startSec < 0.0 || iv.endSec <= iv.startSec) {
                    continue;
                }
                sqlite3_reset(kiaiStmt.ptr);
                sqlite3_clear_bindings(kiaiStmt.ptr);
                bindText(kiaiStmt.ptr, 1, key);
                sqlite3_bind_double(kiaiStmt.ptr, 2, iv.startSec);
                sqlite3_bind_double(kiaiStmt.ptr, 3, iv.endSec);
                if (sqlite3_step(kiaiStmt.ptr) != SQLITE_DONE) {
                    const auto err = sqliteError(m_db, "insert track_kiai");
                    rollback();
                    return tl::unexpected(err);
                }
            }
        }
    }

    {
        Stmt eqStmt;
        if (sqlite3_prepare_v2(
                m_db, "INSERT OR REPLACE INTO eq_presets(name, apo_text, position) VALUES(?1, ?2, ?3);", -1,
                &eqStmt.ptr, nullptr) != SQLITE_OK) {
            const auto err = sqliteError(m_db, "prepare insert eq_presets");
            rollback();
            return tl::unexpected(err);
        }
        int pos = 0;
        for (const auto& preset : s.eqPresets) {
            if (preset.name.empty() || preset.apoText.empty()) {
                continue;
            }
            sqlite3_reset(eqStmt.ptr);
            sqlite3_clear_bindings(eqStmt.ptr);
            bindText(eqStmt.ptr, 1, preset.name);
            bindText(eqStmt.ptr, 2, preset.apoText);
            sqlite3_bind_int(eqStmt.ptr, 3, pos++);
            if (sqlite3_step(eqStmt.ptr) != SQLITE_DONE) {
                const auto err = sqliteError(m_db, "insert eq_presets");
                rollback();
                return tl::unexpected(err);
            }
        }
    }

    {
        Stmt artStmt;
        if (sqlite3_prepare_v2(
                m_db, "INSERT OR REPLACE INTO track_custom_artwork(track_key, cover_path) VALUES(?1, ?2);",
                -1, &artStmt.ptr, nullptr) != SQLITE_OK) {
            const auto err = sqliteError(m_db, "prepare insert track_custom_artwork");
            rollback();
            return tl::unexpected(err);
        }
        for (const auto& [key, path] : s.customArtwork) {
            if (key.empty() || path.empty()) {
                continue;
            }
            sqlite3_reset(artStmt.ptr);
            sqlite3_clear_bindings(artStmt.ptr);
            bindText(artStmt.ptr, 1, key);
            bindText(artStmt.ptr, 2, path);
            if (sqlite3_step(artStmt.ptr) != SQLITE_DONE) {
                const auto err = sqliteError(m_db, "insert track_custom_artwork");
                rollback();
                return tl::unexpected(err);
            }
        }
    }

    {
        Stmt artistStmt;
        if (sqlite3_prepare_v2(
                m_db,
                "INSERT OR REPLACE INTO artist_info_cache(artist_key, name, bio, country, active_years, "
                "tags, image_path, source, source_url, updated_at_ms) "
                "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10);",
                -1, &artistStmt.ptr, nullptr) != SQLITE_OK) {
            const auto err = sqliteError(m_db, "prepare insert artist_info_cache");
            rollback();
            return tl::unexpected(err);
        }
        for (const auto& [key, rec] : s.artistInfo) {
            if (key.empty()) {
                continue;
            }
            sqlite3_reset(artistStmt.ptr);
            sqlite3_clear_bindings(artistStmt.ptr);
            bindText(artistStmt.ptr, 1, key);
            bindText(artistStmt.ptr, 2, rec.name);
            bindText(artistStmt.ptr, 3, rec.bio);
            bindText(artistStmt.ptr, 4, rec.country);
            bindText(artistStmt.ptr, 5, rec.activeYears);
            bindText(artistStmt.ptr, 6, rec.tags);
            bindText(artistStmt.ptr, 7, rec.imagePath);
            bindText(artistStmt.ptr, 8, rec.source);
            bindText(artistStmt.ptr, 9, rec.sourceUrl);
            sqlite3_bind_int64(artistStmt.ptr, 10, rec.updatedAtMs);
            if (sqlite3_step(artistStmt.ptr) != SQLITE_DONE) {
                const auto err = sqliteError(m_db, "insert artist_info_cache");
                rollback();
                return tl::unexpected(err);
            }
        }
    }

    {
        Stmt onlineStmt;
        if (sqlite3_prepare_v2(
                m_db,
                "INSERT OR REPLACE INTO online_tracks(track_key, plugin_id, track_id, title, artist, album, "
                "cover_url, source, duration, meta_json) "
                "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10);",
                -1, &onlineStmt.ptr, nullptr) != SQLITE_OK) {
            const auto err = sqliteError(m_db, "prepare insert online_tracks");
            rollback();
            return tl::unexpected(err);
        }
        for (const auto& [key, rec] : s.onlineTracks) {
            if (key.empty()) {
                continue;
            }
            sqlite3_reset(onlineStmt.ptr);
            sqlite3_clear_bindings(onlineStmt.ptr);
            bindText(onlineStmt.ptr, 1, key);
            bindText(onlineStmt.ptr, 2, rec.pluginId);
            bindText(onlineStmt.ptr, 3, rec.trackId);
            bindText(onlineStmt.ptr, 4, rec.title);
            bindText(onlineStmt.ptr, 5, rec.artist);
            bindText(onlineStmt.ptr, 6, rec.album);
            bindText(onlineStmt.ptr, 7, rec.coverUrl);
            bindText(onlineStmt.ptr, 8, rec.source);
            sqlite3_bind_double(onlineStmt.ptr, 9, rec.duration);
            bindText(onlineStmt.ptr, 10, rec.metaJson);
            if (sqlite3_step(onlineStmt.ptr) != SQLITE_DONE) {
                const auto err = sqliteError(m_db, "insert online_tracks");
                rollback();
                return tl::unexpected(err);
            }
        }
    }

    return execSql(m_db, "COMMIT;");
}

} // namespace opus::library
