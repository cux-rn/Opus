// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/library/LibraryDatabase.h"

#include "opus/library/SearchText.h"

#include <sqlite3.h>

#include <sstream>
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

std::string joinHashes(const std::vector<std::string>& hashes) {
    if (hashes.empty()) {
        return {};
    }
    std::string out;
    for (std::size_t i = 0; i < hashes.size(); ++i) {
        if (i > 0) {
            out.push_back('\n');
        }
        out.append(hashes[i]);
    }
    return out;
}

std::vector<std::string> splitHashes(const std::string& raw) {
    std::vector<std::string> out;
    if (raw.empty()) {
        return out;
    }
    std::size_t start = 0;
    while (start <= raw.size()) {
        const std::size_t nl = raw.find('\n', start);
        const std::size_t end = nl == std::string::npos ? raw.size() : nl;
        if (end > start) {
            out.emplace_back(raw.substr(start, end - start));
        }
        if (nl == std::string::npos) {
            break;
        }
        start = nl + 1;
    }
    return out;
}

/// Converts a user search string into an FTS5 prefix-AND query: `"tok1"* "tok2"*`.
/// Double quotes inside tokens are escaped so FTS5 never throws a syntax error on arbitrary input.
std::string buildFts5Query(std::string_view raw) {
    const std::string normalized = normalizeSearchText(raw);
    std::string out;
    std::size_t i = 0;
    const std::size_t n = normalized.size();
    while (i < n) {
        while (i < n && (normalized[i] == ' ' || normalized[i] == '\t' || normalized[i] == '\r' ||
                         normalized[i] == '\n')) {
            ++i;
        }
        if (i >= n) {
            break;
        }
        const std::size_t start = i;
        while (i < n && normalized[i] != ' ' && normalized[i] != '\t' && normalized[i] != '\r' &&
               normalized[i] != '\n') {
            ++i;
        }
        const std::string_view token(normalized.data() + start, i - start);
        if (token.empty()) {
            continue;
        }
        if (!out.empty()) {
            out.push_back(' ');
        }
        out.push_back('"');
        for (const char c : token) {
            if (c == '"') {
                out.append("\"\"");
            } else {
                out.push_back(c);
            }
        }
        out.append("\"*");
    }
    return out;
}

} // namespace

LibraryDatabase::~LibraryDatabase() {
    if (m_db != nullptr) {
        sqlite3_close(m_db);
        m_db = nullptr;
    }
}

LibraryDatabase::LibraryDatabase(LibraryDatabase&& other) noexcept
    : m_db(other.m_db) {
    other.m_db = nullptr;
}

LibraryDatabase& LibraryDatabase::operator=(LibraryDatabase&& other) noexcept {
    if (this != &other) {
        if (m_db != nullptr) {
            sqlite3_close(m_db);
        }
        m_db = other.m_db;
        other.m_db = nullptr;
    }
    return *this;
}

Result<LibraryDatabase> LibraryDatabase::open(const std::filesystem::path& dbPath) {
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

    LibraryDatabase db(raw);
    sqlite3_busy_timeout(db.m_db, 5000);
    if (auto r = db.initSchema(); !r) {
        return tl::unexpected(r.error());
    }
    return db;
}

Result<void> LibraryDatabase::initSchema() {
    static constexpr const char* kSchemaSql = R"sql(
PRAGMA journal_mode = WAL;
PRAGMA synchronous = NORMAL;
PRAGMA temp_store = MEMORY;

CREATE TABLE IF NOT EXISTS meta (
    key TEXT PRIMARY KEY,
    value TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS tracks (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    path TEXT NOT NULL,
    norm_path TEXT NOT NULL UNIQUE,
    parent_dir TEXT NOT NULL,
    title TEXT NOT NULL,
    artist TEXT NOT NULL,
    album TEXT NOT NULL,
    mapper TEXT NOT NULL,
    source TEXT NOT NULL,
    search_key TEXT NOT NULL,
    phonetic TEXT NOT NULL,
    artwork TEXT NOT NULL,
    embedded_artwork INTEGER NOT NULL DEFAULT 0,
    bpm REAL NOT NULL DEFAULT 0.0,
    duration REAL NOT NULL DEFAULT 0.0,
    cue_start REAL NOT NULL DEFAULT 0.0,
    cue_end REAL NOT NULL DEFAULT -1.0,
    track_number INTEGER NOT NULL DEFAULT 0,
    disc_number INTEGER NOT NULL DEFAULT 0,
    speed_versions INTEGER NOT NULL DEFAULT 0,
    has_video INTEGER NOT NULL DEFAULT 0,
    video_path TEXT NOT NULL DEFAULT '',
    video_offset_ms INTEGER NOT NULL DEFAULT 0,
    storyboard_path TEXT NOT NULL DEFAULT '',
    added_at INTEGER NOT NULL DEFAULT 0,
    beatmap_hashes TEXT NOT NULL DEFAULT '',
    file_mtime INTEGER NOT NULL DEFAULT 0,
    file_size INTEGER NOT NULL DEFAULT 0,
    star_rating REAL NOT NULL DEFAULT 0.0,
    game_mode INTEGER NOT NULL DEFAULT -1,
    preview_time_ms INTEGER NOT NULL DEFAULT -1,
    origin_source TEXT NOT NULL DEFAULT '',
    beatmap_tags TEXT NOT NULL DEFAULT ''
);

CREATE INDEX IF NOT EXISTS idx_tracks_parent_dir ON tracks(parent_dir);

CREATE VIRTUAL TABLE IF NOT EXISTS tracks_fts USING fts5(
    title,
    artist,
    album,
    mapper,
    phonetic,
    content='tracks',
    content_rowid='id',
    tokenize='unicode61 remove_diacritics 2',
    prefix='2 3'
);

CREATE TABLE IF NOT EXISTS folder_cache (
    dir_path TEXT PRIMARY KEY,
    mtime INTEGER NOT NULL
);

CREATE TABLE IF NOT EXISTS loudness_cache (
    norm_path TEXT PRIMARY KEY,
    file_mtime INTEGER NOT NULL,
    file_size INTEGER NOT NULL,
    gain_db REAL NOT NULL,
    peak REAL NOT NULL
);

CREATE TABLE IF NOT EXISTS album_loudness_cache (
    album_key TEXT PRIMARY KEY,
    track_count INTEGER NOT NULL,
    gain_db REAL NOT NULL,
    peak REAL NOT NULL
);

CREATE TABLE IF NOT EXISTS audio_hash_cache (
    norm_path TEXT PRIMARY KEY,
    file_mtime INTEGER NOT NULL,
    file_size INTEGER NOT NULL,
    audio_hash TEXT NOT NULL
);

CREATE INDEX IF NOT EXISTS idx_audio_hash_cache_hash ON audio_hash_cache(audio_hash);

CREATE TABLE IF NOT EXISTS beat_grid_cache (
    cache_key TEXT PRIMARY KEY,
    file_mtime INTEGER NOT NULL,
    file_size INTEGER NOT NULL,
    algo_version INTEGER NOT NULL,
    primary_bpm REAL NOT NULL,
    confidence REAL NOT NULL,
    segments_blob TEXT NOT NULL
);
)sql";

    if (auto r = execSql(m_db, kSchemaSql); !r) {
        return r;
    }

    // If upgrading from an older schema version (e.g. improved pack metadata extraction), clear
    // folder_cache so the next background scan refreshes existing beatmap sets automatically.
    int previousVersion = 0;
    {
        Stmt readVer;
        if (sqlite3_prepare_v2(m_db, "SELECT value FROM meta WHERE key = 'schema_version';", -1, &readVer.ptr,
                               nullptr) == SQLITE_OK &&
            sqlite3_step(readVer.ptr) == SQLITE_ROW) {
            const std::string prev = colText(readVer.ptr, 0);
            try {
                previousVersion = std::stoi(prev);
            } catch (...) {
                previousVersion = 0;
            }
        }
    }
    if (previousVersion != 0 && previousVersion < kSchemaVersion) {
        if (previousVersion < 5) {
            // Migrate pre-v5 databases that lack CUE range columns.
            (void)execSql(m_db, "ALTER TABLE tracks ADD COLUMN cue_start REAL NOT NULL DEFAULT 0.0;");
            (void)execSql(m_db, "ALTER TABLE tracks ADD COLUMN cue_end REAL NOT NULL DEFAULT -1.0;");
        }
        if (previousVersion < 6) {
            // Migrate pre-v6 databases that lack osu! background video path & offset columns.
            (void)execSql(m_db, "ALTER TABLE tracks ADD COLUMN video_path TEXT NOT NULL DEFAULT '';");
            (void)execSql(m_db, "ALTER TABLE tracks ADD COLUMN video_offset_ms INTEGER NOT NULL DEFAULT 0;");
        }
        if (previousVersion < 7) {
            // Migrate pre-v7 databases that lack osu! storyboard path column.
            (void)execSql(m_db, "ALTER TABLE tracks ADD COLUMN storyboard_path TEXT NOT NULL DEFAULT '';");
            (void)execSql(m_db, "DELETE FROM folder_cache;");
        }
        if (previousVersion < 10) {
            // Migrate pre-v10 databases that lack osu! star rating, mode, preview_time_ms, source & tags.
            (void)execSql(m_db, "ALTER TABLE tracks ADD COLUMN star_rating REAL NOT NULL DEFAULT 0.0;");
            (void)execSql(m_db, "ALTER TABLE tracks ADD COLUMN game_mode INTEGER NOT NULL DEFAULT -1;");
            (void)execSql(m_db, "ALTER TABLE tracks ADD COLUMN preview_time_ms INTEGER NOT NULL DEFAULT -1;");
            (void)execSql(m_db, "ALTER TABLE tracks ADD COLUMN origin_source TEXT NOT NULL DEFAULT '';");
            (void)execSql(m_db, "ALTER TABLE tracks ADD COLUMN beatmap_tags TEXT NOT NULL DEFAULT '';");
            (void)execSql(m_db, "DELETE FROM folder_cache;");
        }
        if (previousVersion < 12) {
            // Re-scan only folders previously flagged with a storyboard so stub `.osb` files,
            // Sample-only `.osu` charts, and missing-asset storyboards are pruned cleanly on the
            // next background incremental scan (uses the actual `dir_path` column name!).
            if (auto r =
                    execSql(m_db, "DELETE FROM folder_cache WHERE dir_path IN "
                                  "(SELECT DISTINCT parent_dir FROM tracks WHERE storyboard_path != '');");
                !r) {
                return r;
            }
        }
        if (previousVersion < 14) {
            // Re-scan osu! / Taiko folders after fixing `splitCsv` field limit in
            // `storyboardHasPlayableAsset()` so all real `.osb`/inline storyboards are restored
            // automatically on the next background incremental scan (all caches preserved).
            if (auto r = execSql(
                    m_db, "DELETE FROM folder_cache WHERE dir_path IN "
                          "(SELECT DISTINCT parent_dir FROM tracks WHERE source IN ('osu', 'taiko'));");
                !r) {
                return r;
            }
        }
        if (previousVersion < 15) {
            // Re-scan Malody folders after adding `titleorg` / `artistorg` Unicode metadata parsing
            // so original CJK/Japanese titles & artists link automatically with local lossless tracks.
            if (auto r = execSql(m_db, "DELETE FROM folder_cache WHERE dir_path IN "
                                       "(SELECT DISTINCT parent_dir FROM tracks WHERE source = 'malody');");
                !r) {
                return r;
            }
        }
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

Result<std::vector<TrackRecord>> LibraryDatabase::loadAll() const {
    static constexpr const char* kSql = R"sql(
SELECT path, norm_path, parent_dir, title, artist, album, mapper, source,
       search_key, phonetic, artwork, embedded_artwork, bpm, duration,
       cue_start, cue_end, track_number, disc_number, speed_versions, has_video,
       video_path, video_offset_ms, storyboard_path, added_at,
       beatmap_hashes, file_mtime, file_size,
       star_rating, game_mode, preview_time_ms, origin_source, beatmap_tags
FROM tracks
ORDER BY id ASC;
)sql";

    Stmt stmt;
    if (sqlite3_prepare_v2(m_db, kSql, -1, &stmt.ptr, nullptr) != SQLITE_OK) {
        return tl::unexpected(sqliteError(m_db, "prepare loadAll"));
    }

    std::vector<TrackRecord> rows;
    const std::int64_t total = trackCount();
    if (total > 0) {
        rows.reserve(static_cast<std::size_t>(total));
    }

    while (true) {
        const int rc = sqlite3_step(stmt.ptr);
        if (rc == SQLITE_DONE) {
            break;
        }
        if (rc != SQLITE_ROW) {
            return tl::unexpected(sqliteError(m_db, "step loadAll"));
        }
        TrackRecord t;
        t.path = colText(stmt.ptr, 0);
        t.normPath = colText(stmt.ptr, 1);
        t.parentDir = colText(stmt.ptr, 2);
        t.title = colText(stmt.ptr, 3);
        t.artist = colText(stmt.ptr, 4);
        t.album = colText(stmt.ptr, 5);
        t.mapper = colText(stmt.ptr, 6);
        t.source = colText(stmt.ptr, 7);
        t.searchKey = colText(stmt.ptr, 8);
        t.phonetic = colText(stmt.ptr, 9);
        t.artwork = colText(stmt.ptr, 10);
        t.embeddedArtwork = sqlite3_column_int(stmt.ptr, 11) != 0;
        t.bpm = sqlite3_column_double(stmt.ptr, 12);
        t.duration = sqlite3_column_double(stmt.ptr, 13);
        t.cueStart = sqlite3_column_double(stmt.ptr, 14);
        t.cueEnd = sqlite3_column_double(stmt.ptr, 15);
        t.trackNumber = sqlite3_column_int(stmt.ptr, 16);
        t.discNumber = sqlite3_column_int(stmt.ptr, 17);
        t.speedVersions = sqlite3_column_int(stmt.ptr, 18);
        t.hasVideo = sqlite3_column_int(stmt.ptr, 19) != 0;
        t.videoPath = colText(stmt.ptr, 20);
        t.videoOffsetMs = sqlite3_column_int(stmt.ptr, 21);
        t.storyboardPath = colText(stmt.ptr, 22);
        t.addedAt = sqlite3_column_int64(stmt.ptr, 23);
        t.beatmapHashes = splitHashes(colText(stmt.ptr, 24));
        t.fileMtime = sqlite3_column_int64(stmt.ptr, 25);
        t.fileSize = sqlite3_column_int64(stmt.ptr, 26);
        t.starRating = sqlite3_column_double(stmt.ptr, 27);
        t.gameMode = sqlite3_column_int(stmt.ptr, 28);
        t.previewTimeMs = sqlite3_column_int(stmt.ptr, 29);
        t.originSource = colText(stmt.ptr, 30);
        t.beatmapTags = colText(stmt.ptr, 31);
        rows.push_back(std::move(t));
    }
    return rows;
}

Result<std::unordered_map<std::string, std::int64_t>> LibraryDatabase::loadFolderMtimes() const {
    Stmt stmt;
    if (sqlite3_prepare_v2(m_db, "SELECT dir_path, mtime FROM folder_cache;", -1, &stmt.ptr, nullptr) !=
        SQLITE_OK) {
        return tl::unexpected(sqliteError(m_db, "prepare loadFolderMtimes"));
    }
    std::unordered_map<std::string, std::int64_t> out;
    while (true) {
        const int rc = sqlite3_step(stmt.ptr);
        if (rc == SQLITE_DONE) {
            break;
        }
        if (rc != SQLITE_ROW) {
            return tl::unexpected(sqliteError(m_db, "step loadFolderMtimes"));
        }
        out.emplace(colText(stmt.ptr, 0), sqlite3_column_int64(stmt.ptr, 1));
    }
    return out;
}

Result<void> LibraryDatabase::replaceAll(const std::vector<TrackRecord>& tracks,
                                         const std::unordered_map<std::string, std::int64_t>& folderMtimes) {
    if (auto r = execSql(m_db, "BEGIN IMMEDIATE;"); !r) {
        return r;
    }

    auto rollback = [&] {
        (void)execSql(m_db, "ROLLBACK;");
    };

    if (auto r = execSql(m_db, "DELETE FROM tracks; DELETE FROM folder_cache;"); !r) {
        rollback();
        return r;
    }

    static constexpr const char* kInsertTrack = R"sql(
INSERT OR REPLACE INTO tracks (
    path, norm_path, parent_dir, title, artist, album, mapper, source,
    search_key, phonetic, artwork, embedded_artwork, bpm, duration,
    cue_start, cue_end, track_number, disc_number, speed_versions, has_video,
    video_path, video_offset_ms, storyboard_path, added_at,
    beatmap_hashes, file_mtime, file_size,
    star_rating, game_mode, preview_time_ms, origin_source, beatmap_tags
) VALUES (
    ?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8,
    ?9, ?10, ?11, ?12, ?13, ?14,
    ?15, ?16, ?17, ?18, ?19, ?20,
    ?21, ?22, ?23, ?24,
    ?25, ?26, ?27,
    ?28, ?29, ?30, ?31, ?32
);
)sql";

    {
        Stmt stmt;
        if (sqlite3_prepare_v2(m_db, kInsertTrack, -1, &stmt.ptr, nullptr) != SQLITE_OK) {
            const auto err = sqliteError(m_db, "prepare insert track");
            rollback();
            return tl::unexpected(err);
        }

        for (const TrackRecord& t : tracks) {
            sqlite3_reset(stmt.ptr);
            sqlite3_clear_bindings(stmt.ptr);
            bindText(stmt.ptr, 1, t.path);
            bindText(stmt.ptr, 2, t.normPath);
            bindText(stmt.ptr, 3, t.parentDir);
            bindText(stmt.ptr, 4, t.title);
            bindText(stmt.ptr, 5, t.artist);
            bindText(stmt.ptr, 6, t.album);
            bindText(stmt.ptr, 7, t.mapper);
            bindText(stmt.ptr, 8, t.source);
            bindText(stmt.ptr, 9, t.searchKey);
            bindText(stmt.ptr, 10, t.phonetic);
            bindText(stmt.ptr, 11, t.artwork);
            sqlite3_bind_int(stmt.ptr, 12, t.embeddedArtwork ? 1 : 0);
            sqlite3_bind_double(stmt.ptr, 13, t.bpm);
            sqlite3_bind_double(stmt.ptr, 14, t.duration);
            sqlite3_bind_double(stmt.ptr, 15, t.cueStart);
            sqlite3_bind_double(stmt.ptr, 16, t.cueEnd);
            sqlite3_bind_int(stmt.ptr, 17, t.trackNumber);
            sqlite3_bind_int(stmt.ptr, 18, t.discNumber);
            sqlite3_bind_int(stmt.ptr, 19, t.speedVersions);
            sqlite3_bind_int(stmt.ptr, 20, t.hasVideo ? 1 : 0);
            bindText(stmt.ptr, 21, t.videoPath);
            sqlite3_bind_int(stmt.ptr, 22, t.videoOffsetMs);
            bindText(stmt.ptr, 23, t.storyboardPath);
            sqlite3_bind_int64(stmt.ptr, 24, t.addedAt);
            bindText(stmt.ptr, 25, joinHashes(t.beatmapHashes));
            sqlite3_bind_int64(stmt.ptr, 26, t.fileMtime);
            sqlite3_bind_int64(stmt.ptr, 27, t.fileSize);
            sqlite3_bind_double(stmt.ptr, 28, t.starRating);
            sqlite3_bind_int(stmt.ptr, 29, t.gameMode);
            sqlite3_bind_int(stmt.ptr, 30, t.previewTimeMs);
            bindText(stmt.ptr, 31, t.originSource);
            bindText(stmt.ptr, 32, t.beatmapTags);
            if (sqlite3_step(stmt.ptr) != SQLITE_DONE) {
                const auto err = sqliteError(m_db, "insert track");
                rollback();
                return tl::unexpected(err);
            }
        }
    }

    {
        Stmt stmt;
        if (sqlite3_prepare_v2(m_db, "INSERT OR REPLACE INTO folder_cache(dir_path, mtime) VALUES(?1, ?2);",
                               -1, &stmt.ptr, nullptr) != SQLITE_OK) {
            const auto err = sqliteError(m_db, "prepare folder_cache");
            rollback();
            return tl::unexpected(err);
        }
        for (const auto& [dir, mtime] : folderMtimes) {
            sqlite3_reset(stmt.ptr);
            sqlite3_clear_bindings(stmt.ptr);
            bindText(stmt.ptr, 1, dir);
            sqlite3_bind_int64(stmt.ptr, 2, mtime);
            if (sqlite3_step(stmt.ptr) != SQLITE_DONE) {
                const auto err = sqliteError(m_db, "insert folder_cache");
                rollback();
                return tl::unexpected(err);
            }
        }
    }

    if (auto r = execSql(m_db, "INSERT INTO tracks_fts(tracks_fts) VALUES('rebuild');"); !r) {
        rollback();
        return r;
    }

    return execSql(m_db, "COMMIT;");
}

Result<std::unordered_set<std::string>> LibraryDatabase::searchNormPaths(std::string_view query) const {
    const std::string ftsQuery = buildFts5Query(query);
    if (ftsQuery.empty()) {
        return std::unordered_set<std::string>{};
    }

    static constexpr const char* kSql = R"sql(
SELECT t.norm_path
FROM tracks_fts f
JOIN tracks t ON t.id = f.rowid
WHERE tracks_fts MATCH ?1;
)sql";

    Stmt stmt;
    if (sqlite3_prepare_v2(m_db, kSql, -1, &stmt.ptr, nullptr) != SQLITE_OK) {
        return tl::unexpected(sqliteError(m_db, "prepare searchNormPaths"));
    }
    bindText(stmt.ptr, 1, ftsQuery);

    std::unordered_set<std::string> matches;
    while (true) {
        const int rc = sqlite3_step(stmt.ptr);
        if (rc == SQLITE_DONE) {
            break;
        }
        if (rc != SQLITE_ROW) {
            return tl::unexpected(sqliteError(m_db, "step searchNormPaths"));
        }
        matches.insert(colText(stmt.ptr, 0));
    }
    return matches;
}

std::int64_t LibraryDatabase::trackCount() const {
    Stmt stmt;
    if (sqlite3_prepare_v2(m_db, "SELECT COUNT(*) FROM tracks;", -1, &stmt.ptr, nullptr) != SQLITE_OK) {
        return 0;
    }
    return sqlite3_step(stmt.ptr) == SQLITE_ROW ? sqlite3_column_int64(stmt.ptr, 0) : 0;
}

std::int64_t LibraryDatabase::loudnessCount() const {
    Stmt stmt;
    if (sqlite3_prepare_v2(m_db, "SELECT COUNT(*) FROM loudness_cache;", -1, &stmt.ptr, nullptr) !=
        SQLITE_OK) {
        return 0;
    }
    return sqlite3_step(stmt.ptr) == SQLITE_ROW ? sqlite3_column_int64(stmt.ptr, 0) : 0;
}

std::optional<LoudnessEntry> LibraryDatabase::loadLoudness(std::string_view normPath) const {
    Stmt stmt;
    if (sqlite3_prepare_v2(
            m_db, "SELECT file_mtime, file_size, gain_db, peak FROM loudness_cache WHERE norm_path = ?1;", -1,
            &stmt.ptr, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    sqlite3_bind_text(stmt.ptr, 1, normPath.data(), static_cast<int>(normPath.size()), SQLITE_TRANSIENT);
    if (sqlite3_step(stmt.ptr) != SQLITE_ROW) {
        return std::nullopt;
    }
    LoudnessEntry e;
    e.fileMtime = sqlite3_column_int64(stmt.ptr, 0);
    e.fileSize = sqlite3_column_int64(stmt.ptr, 1);
    e.gainDb = sqlite3_column_double(stmt.ptr, 2);
    e.peak = sqlite3_column_double(stmt.ptr, 3);
    return e;
}

Result<std::unordered_map<std::string, LoudnessEntry>> LibraryDatabase::loadAllLoudness() const {
    Stmt stmt;
    if (sqlite3_prepare_v2(m_db,
                           "SELECT norm_path, file_mtime, file_size, gain_db, peak FROM loudness_cache;", -1,
                           &stmt.ptr, nullptr) != SQLITE_OK) {
        return tl::unexpected(sqliteError(m_db, "prepare loadAllLoudness"));
    }
    std::unordered_map<std::string, LoudnessEntry> out;
    while (true) {
        const int rc = sqlite3_step(stmt.ptr);
        if (rc == SQLITE_DONE) {
            break;
        }
        if (rc != SQLITE_ROW) {
            return tl::unexpected(sqliteError(m_db, "step loadAllLoudness"));
        }
        LoudnessEntry e;
        e.fileMtime = sqlite3_column_int64(stmt.ptr, 1);
        e.fileSize = sqlite3_column_int64(stmt.ptr, 2);
        e.gainDb = sqlite3_column_double(stmt.ptr, 3);
        e.peak = sqlite3_column_double(stmt.ptr, 4);
        out.emplace(colText(stmt.ptr, 0), e);
    }
    return out;
}

Result<void> LibraryDatabase::saveLoudness(std::string_view normPath, const LoudnessEntry& entry) {
    Stmt stmt;
    if (sqlite3_prepare_v2(m_db,
                           "INSERT OR REPLACE INTO loudness_cache(norm_path, file_mtime, file_size, gain_db, "
                           "peak) VALUES(?1, ?2, ?3, ?4, ?5);",
                           -1, &stmt.ptr, nullptr) != SQLITE_OK) {
        return tl::unexpected(sqliteError(m_db, "prepare saveLoudness"));
    }
    sqlite3_bind_text(stmt.ptr, 1, normPath.data(), static_cast<int>(normPath.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt.ptr, 2, entry.fileMtime);
    sqlite3_bind_int64(stmt.ptr, 3, entry.fileSize);
    sqlite3_bind_double(stmt.ptr, 4, entry.gainDb);
    sqlite3_bind_double(stmt.ptr, 5, entry.peak);
    if (sqlite3_step(stmt.ptr) != SQLITE_DONE) {
        return tl::unexpected(sqliteError(m_db, "step saveLoudness"));
    }
    return {};
}

Result<void>
LibraryDatabase::saveLoudnessBatch(const std::vector<std::pair<std::string, LoudnessEntry>>& entries) {
    if (entries.empty()) {
        return {};
    }
    if (auto r = execSql(m_db, "BEGIN IMMEDIATE;"); !r) {
        return r;
    }
    auto rollback = [&] {
        (void)execSql(m_db, "ROLLBACK;");
    };
    Stmt stmt;
    if (sqlite3_prepare_v2(m_db,
                           "INSERT OR REPLACE INTO loudness_cache(norm_path, file_mtime, file_size, gain_db, "
                           "peak) VALUES(?1, ?2, ?3, ?4, ?5);",
                           -1, &stmt.ptr, nullptr) != SQLITE_OK) {
        const auto err = sqliteError(m_db, "prepare saveLoudnessBatch");
        rollback();
        return tl::unexpected(err);
    }
    for (const auto& [normPath, e] : entries) {
        sqlite3_reset(stmt.ptr);
        sqlite3_clear_bindings(stmt.ptr);
        bindText(stmt.ptr, 1, normPath);
        sqlite3_bind_int64(stmt.ptr, 2, e.fileMtime);
        sqlite3_bind_int64(stmt.ptr, 3, e.fileSize);
        sqlite3_bind_double(stmt.ptr, 4, e.gainDb);
        sqlite3_bind_double(stmt.ptr, 5, e.peak);
        if (sqlite3_step(stmt.ptr) != SQLITE_DONE) {
            const auto err = sqliteError(m_db, "step saveLoudnessBatch");
            rollback();
            return tl::unexpected(err);
        }
    }
    return execSql(m_db, "COMMIT;");
}

std::int64_t LibraryDatabase::albumLoudnessCount() const {
    Stmt stmt;
    if (sqlite3_prepare_v2(m_db, "SELECT COUNT(*) FROM album_loudness_cache;", -1, &stmt.ptr, nullptr) !=
        SQLITE_OK) {
        return 0;
    }
    return sqlite3_step(stmt.ptr) == SQLITE_ROW ? sqlite3_column_int64(stmt.ptr, 0) : 0;
}

std::optional<AlbumLoudnessEntry> LibraryDatabase::loadAlbumLoudness(std::string_view albumKey) const {
    Stmt stmt;
    if (sqlite3_prepare_v2(
            m_db, "SELECT track_count, gain_db, peak FROM album_loudness_cache WHERE album_key = ?1;", -1,
            &stmt.ptr, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    sqlite3_bind_text(stmt.ptr, 1, albumKey.data(), static_cast<int>(albumKey.size()), SQLITE_TRANSIENT);
    if (sqlite3_step(stmt.ptr) != SQLITE_ROW) {
        return std::nullopt;
    }
    AlbumLoudnessEntry e;
    e.trackCount = sqlite3_column_int(stmt.ptr, 0);
    e.gainDb = sqlite3_column_double(stmt.ptr, 1);
    e.peak = sqlite3_column_double(stmt.ptr, 2);
    return e;
}

Result<std::unordered_map<std::string, AlbumLoudnessEntry>> LibraryDatabase::loadAllAlbumLoudness() const {
    std::unordered_map<std::string, AlbumLoudnessEntry> out;
    Stmt stmt;
    if (sqlite3_prepare_v2(m_db, "SELECT album_key, track_count, gain_db, peak FROM album_loudness_cache;",
                           -1, &stmt.ptr, nullptr) != SQLITE_OK) {
        return tl::unexpected(sqliteError(m_db, "prepare loadAllAlbumLoudness"));
    }
    while (true) {
        const int rc = sqlite3_step(stmt.ptr);
        if (rc == SQLITE_DONE) {
            break;
        }
        if (rc != SQLITE_ROW) {
            return tl::unexpected(sqliteError(m_db, "step loadAllAlbumLoudness"));
        }
        AlbumLoudnessEntry e;
        e.trackCount = sqlite3_column_int(stmt.ptr, 1);
        e.gainDb = sqlite3_column_double(stmt.ptr, 2);
        e.peak = sqlite3_column_double(stmt.ptr, 3);
        out.emplace(colText(stmt.ptr, 0), e);
    }
    return out;
}

Result<void> LibraryDatabase::saveAlbumLoudness(std::string_view albumKey, const AlbumLoudnessEntry& entry) {
    Stmt stmt;
    if (sqlite3_prepare_v2(
            m_db,
            "INSERT OR REPLACE INTO album_loudness_cache(album_key, track_count, gain_db, peak) "
            "VALUES(?1, ?2, ?3, ?4);",
            -1, &stmt.ptr, nullptr) != SQLITE_OK) {
        return tl::unexpected(sqliteError(m_db, "prepare saveAlbumLoudness"));
    }
    sqlite3_bind_text(stmt.ptr, 1, albumKey.data(), static_cast<int>(albumKey.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt.ptr, 2, entry.trackCount);
    sqlite3_bind_double(stmt.ptr, 3, entry.gainDb);
    sqlite3_bind_double(stmt.ptr, 4, entry.peak);
    if (sqlite3_step(stmt.ptr) != SQLITE_DONE) {
        return tl::unexpected(sqliteError(m_db, "step saveAlbumLoudness"));
    }
    return {};
}

Result<void> LibraryDatabase::saveAlbumLoudnessBatch(
    const std::vector<std::pair<std::string, AlbumLoudnessEntry>>& entries) {
    if (entries.empty()) {
        return {};
    }
    if (auto rc = execSql(m_db, "BEGIN IMMEDIATE;"); !rc) {
        return rc;
    }
    Stmt stmt;
    if (sqlite3_prepare_v2(
            m_db,
            "INSERT OR REPLACE INTO album_loudness_cache(album_key, track_count, gain_db, peak) "
            "VALUES(?1, ?2, ?3, ?4);",
            -1, &stmt.ptr, nullptr) != SQLITE_OK) {
        const auto err = sqliteError(m_db, "prepare saveAlbumLoudnessBatch");
        (void)execSql(m_db, "ROLLBACK;");
        return tl::unexpected(err);
    }
    for (const auto& [albumKey, entry] : entries) {
        sqlite3_reset(stmt.ptr);
        sqlite3_clear_bindings(stmt.ptr);
        sqlite3_bind_text(stmt.ptr, 1, albumKey.data(), static_cast<int>(albumKey.size()), SQLITE_TRANSIENT);
        sqlite3_bind_int(stmt.ptr, 2, entry.trackCount);
        sqlite3_bind_double(stmt.ptr, 3, entry.gainDb);
        sqlite3_bind_double(stmt.ptr, 4, entry.peak);
        if (sqlite3_step(stmt.ptr) != SQLITE_DONE) {
            const auto err = sqliteError(m_db, "step saveAlbumLoudnessBatch");
            (void)execSql(m_db, "ROLLBACK;");
            return tl::unexpected(err);
        }
    }
    return execSql(m_db, "COMMIT;");
}

std::int64_t LibraryDatabase::audioHashCount() const {
    Stmt stmt;
    if (sqlite3_prepare_v2(m_db, "SELECT COUNT(*) FROM audio_hash_cache;", -1, &stmt.ptr, nullptr) !=
        SQLITE_OK) {
        return 0;
    }
    return sqlite3_step(stmt.ptr) == SQLITE_ROW ? sqlite3_column_int64(stmt.ptr, 0) : 0;
}

std::optional<AudioHashEntry> LibraryDatabase::loadAudioHash(std::string_view cacheKey) const {
    Stmt stmt;
    if (sqlite3_prepare_v2(
            m_db, "SELECT file_mtime, file_size, audio_hash FROM audio_hash_cache WHERE norm_path = ?1;", -1,
            &stmt.ptr, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    sqlite3_bind_text(stmt.ptr, 1, cacheKey.data(), static_cast<int>(cacheKey.size()), SQLITE_TRANSIENT);
    if (sqlite3_step(stmt.ptr) != SQLITE_ROW) {
        return std::nullopt;
    }
    AudioHashEntry e;
    e.fileMtime = sqlite3_column_int64(stmt.ptr, 0);
    e.fileSize = sqlite3_column_int64(stmt.ptr, 1);
    e.audioHash = colText(stmt.ptr, 2);
    return e;
}

Result<std::unordered_map<std::string, AudioHashEntry>> LibraryDatabase::loadAllAudioHashes() const {
    Stmt stmt;
    if (sqlite3_prepare_v2(m_db, "SELECT norm_path, file_mtime, file_size, audio_hash FROM audio_hash_cache;",
                           -1, &stmt.ptr, nullptr) != SQLITE_OK) {
        return tl::unexpected(sqliteError(m_db, "prepare loadAllAudioHashes"));
    }
    std::unordered_map<std::string, AudioHashEntry> out;
    while (true) {
        const int rc = sqlite3_step(stmt.ptr);
        if (rc == SQLITE_DONE) {
            break;
        }
        if (rc != SQLITE_ROW) {
            return tl::unexpected(sqliteError(m_db, "step loadAllAudioHashes"));
        }
        AudioHashEntry e;
        e.fileMtime = sqlite3_column_int64(stmt.ptr, 1);
        e.fileSize = sqlite3_column_int64(stmt.ptr, 2);
        e.audioHash = colText(stmt.ptr, 3);
        out.emplace(colText(stmt.ptr, 0), std::move(e));
    }
    return out;
}

Result<void> LibraryDatabase::saveAudioHash(std::string_view cacheKey, const AudioHashEntry& entry) {
    Stmt stmt;
    if (sqlite3_prepare_v2(
            m_db,
            "INSERT OR REPLACE INTO audio_hash_cache(norm_path, file_mtime, file_size, audio_hash) "
            "VALUES(?1, ?2, ?3, ?4);",
            -1, &stmt.ptr, nullptr) != SQLITE_OK) {
        return tl::unexpected(sqliteError(m_db, "prepare saveAudioHash"));
    }
    sqlite3_bind_text(stmt.ptr, 1, cacheKey.data(), static_cast<int>(cacheKey.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt.ptr, 2, entry.fileMtime);
    sqlite3_bind_int64(stmt.ptr, 3, entry.fileSize);
    bindText(stmt.ptr, 4, entry.audioHash);
    if (sqlite3_step(stmt.ptr) != SQLITE_DONE) {
        return tl::unexpected(sqliteError(m_db, "step saveAudioHash"));
    }
    return {};
}

Result<void>
LibraryDatabase::saveAudioHashBatch(const std::vector<std::pair<std::string, AudioHashEntry>>& entries) {
    if (entries.empty()) {
        return {};
    }
    if (auto r = execSql(m_db, "BEGIN IMMEDIATE;"); !r) {
        return r;
    }
    auto rollback = [&] {
        (void)execSql(m_db, "ROLLBACK;");
    };
    Stmt stmt;
    if (sqlite3_prepare_v2(
            m_db,
            "INSERT OR REPLACE INTO audio_hash_cache(norm_path, file_mtime, file_size, audio_hash) "
            "VALUES(?1, ?2, ?3, ?4);",
            -1, &stmt.ptr, nullptr) != SQLITE_OK) {
        const auto err = sqliteError(m_db, "prepare saveAudioHashBatch");
        rollback();
        return tl::unexpected(err);
    }
    for (const auto& [cacheKey, e] : entries) {
        sqlite3_reset(stmt.ptr);
        sqlite3_clear_bindings(stmt.ptr);
        bindText(stmt.ptr, 1, cacheKey);
        sqlite3_bind_int64(stmt.ptr, 2, e.fileMtime);
        sqlite3_bind_int64(stmt.ptr, 3, e.fileSize);
        bindText(stmt.ptr, 4, e.audioHash);
        if (sqlite3_step(stmt.ptr) != SQLITE_DONE) {
            const auto err = sqliteError(m_db, "step saveAudioHashBatch");
            rollback();
            return tl::unexpected(err);
        }
    }
    return execSql(m_db, "COMMIT;");
}

std::int64_t LibraryDatabase::beatGridCount() const {
    Stmt stmt;
    if (sqlite3_prepare_v2(m_db, "SELECT COUNT(*) FROM beat_grid_cache;", -1, &stmt.ptr, nullptr) !=
            SQLITE_OK ||
        sqlite3_step(stmt.ptr) != SQLITE_ROW) {
        return 0;
    }
    return sqlite3_column_int64(stmt.ptr, 0);
}

std::optional<BeatGridCacheEntry> LibraryDatabase::loadBeatGrid(std::string_view cacheKey) const {
    Stmt stmt;
    if (sqlite3_prepare_v2(m_db,
                           "SELECT file_mtime, file_size, algo_version, primary_bpm, confidence, "
                           "segments_blob FROM beat_grid_cache WHERE cache_key = ?1;",
                           -1, &stmt.ptr, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    sqlite3_bind_text(stmt.ptr, 1, cacheKey.data(), static_cast<int>(cacheKey.size()), SQLITE_TRANSIENT);
    if (sqlite3_step(stmt.ptr) != SQLITE_ROW) {
        return std::nullopt;
    }
    BeatGridCacheEntry e;
    e.fileMtime = sqlite3_column_int64(stmt.ptr, 0);
    e.fileSize = sqlite3_column_int64(stmt.ptr, 1);
    e.algoVersion = sqlite3_column_int(stmt.ptr, 2);
    e.primaryBpm = sqlite3_column_double(stmt.ptr, 3);
    e.confidence = sqlite3_column_double(stmt.ptr, 4);
    e.segmentsBlob = colText(stmt.ptr, 5);
    return e;
}

Result<std::unordered_map<std::string, BeatGridCacheEntry>> LibraryDatabase::loadAllBeatGrids() const {
    Stmt stmt;
    if (sqlite3_prepare_v2(m_db,
                           "SELECT cache_key, file_mtime, file_size, algo_version, primary_bpm, "
                           "confidence, segments_blob FROM beat_grid_cache;",
                           -1, &stmt.ptr, nullptr) != SQLITE_OK) {
        return tl::unexpected(sqliteError(m_db, "prepare loadAllBeatGrids"));
    }
    std::unordered_map<std::string, BeatGridCacheEntry> out;
    while (true) {
        const int rc = sqlite3_step(stmt.ptr);
        if (rc == SQLITE_DONE) {
            break;
        }
        if (rc != SQLITE_ROW) {
            return tl::unexpected(sqliteError(m_db, "step loadAllBeatGrids"));
        }
        BeatGridCacheEntry e;
        e.fileMtime = sqlite3_column_int64(stmt.ptr, 1);
        e.fileSize = sqlite3_column_int64(stmt.ptr, 2);
        e.algoVersion = sqlite3_column_int(stmt.ptr, 3);
        e.primaryBpm = sqlite3_column_double(stmt.ptr, 4);
        e.confidence = sqlite3_column_double(stmt.ptr, 5);
        e.segmentsBlob = colText(stmt.ptr, 6);
        out.emplace(colText(stmt.ptr, 0), std::move(e));
    }
    return out;
}

Result<void> LibraryDatabase::saveBeatGrid(std::string_view cacheKey, const BeatGridCacheEntry& entry) {
    Stmt stmt;
    if (sqlite3_prepare_v2(m_db,
                           "INSERT OR REPLACE INTO beat_grid_cache(cache_key, file_mtime, file_size, "
                           "algo_version, primary_bpm, confidence, segments_blob) "
                           "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7);",
                           -1, &stmt.ptr, nullptr) != SQLITE_OK) {
        return tl::unexpected(sqliteError(m_db, "prepare saveBeatGrid"));
    }
    sqlite3_bind_text(stmt.ptr, 1, cacheKey.data(), static_cast<int>(cacheKey.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt.ptr, 2, entry.fileMtime);
    sqlite3_bind_int64(stmt.ptr, 3, entry.fileSize);
    sqlite3_bind_int(stmt.ptr, 4, entry.algoVersion);
    sqlite3_bind_double(stmt.ptr, 5, entry.primaryBpm);
    sqlite3_bind_double(stmt.ptr, 6, entry.confidence);
    bindText(stmt.ptr, 7, entry.segmentsBlob);
    if (sqlite3_step(stmt.ptr) != SQLITE_DONE) {
        return tl::unexpected(sqliteError(m_db, "step saveBeatGrid"));
    }
    return {};
}

Result<void> LibraryDatabase::backfillTrackBpm(std::string_view normPath, double cueStart, double bpm) {
    if (bpm <= 0.5) {
        return {};
    }
    Stmt stmt;
    if (sqlite3_prepare_v2(m_db,
                           "UPDATE tracks SET bpm = ?1 "
                           "WHERE (norm_path = ?2 OR (norm_path >= ?4 AND norm_path < ?5)) "
                           "AND ABS(cue_start - ?3) < 0.01 AND bpm <= 0.5;",
                           -1, &stmt.ptr, nullptr) != SQLITE_OK) {
        return tl::unexpected(sqliteError(m_db, "prepare backfillTrackBpm"));
    }
    const std::string cuePrefixLo = std::string(normPath) + "#cue=";
    const std::string cuePrefixHi = std::string(normPath) + "#cue>";
    sqlite3_bind_double(stmt.ptr, 1, bpm);
    sqlite3_bind_text(stmt.ptr, 2, normPath.data(), static_cast<int>(normPath.size()), SQLITE_TRANSIENT);
    sqlite3_bind_double(stmt.ptr, 3, cueStart);
    bindText(stmt.ptr, 4, cuePrefixLo);
    bindText(stmt.ptr, 5, cuePrefixHi);
    if (sqlite3_step(stmt.ptr) != SQLITE_DONE) {
        return tl::unexpected(sqliteError(m_db, "step backfillTrackBpm"));
    }
    return {};
}

Result<void> LibraryDatabase::clearIndex() {
    if (auto r = execSql(m_db, "BEGIN IMMEDIATE;"); !r) {
        return r;
    }
    if (auto r = execSql(m_db, "DELETE FROM tracks; DELETE FROM folder_cache; "
                               "INSERT INTO tracks_fts(tracks_fts) VALUES('rebuild');");
        !r) {
        (void)execSql(m_db, "ROLLBACK;");
        return r;
    }
    return execSql(m_db, "COMMIT;");
}

} // namespace opus::library
