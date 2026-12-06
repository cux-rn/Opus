// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/core/Result.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

struct sqlite3;

namespace opus::library {

/// One persisted row in `library.db` (`tracks` table). Text fields are UTF-8.
struct TrackRecord {
    std::string path;
    std::string normPath;
    std::string parentDir;
    std::string title;
    std::string artist;
    std::string album;
    std::string mapper;
    std::string source; ///< "folder", "osu" or "malody"
    std::string searchKey;
    std::string phonetic; ///< Pinyin + Kana-Romaji tokens for FTS5.
    std::string artwork;
    bool embeddedArtwork = false;
    double bpm = 0.0;
    double duration = 0.0;
    double cueStart = 0.0;
    double cueEnd = -1.0;
    int trackNumber = 0;
    int discNumber = 0;
    int speedVersions = 0;
    bool hasVideo = false;
    std::string videoPath;
    std::int32_t videoOffsetMs = 0;
    std::string storyboardPath;
    std::int64_t addedAt = 0;
    std::vector<std::string> beatmapHashes;
    std::int64_t fileMtime = 0;
    std::int64_t fileSize = 0;
    double starRating = 0.0;
    int gameMode = -1;
    std::int32_t previewTimeMs = -1;
    std::string originSource;
    std::string beatmapTags;
};

/// Cached EBU R128 loudness analysis for one audio file, keyed by normalized path.
/// Stored in its own table so full catalog rescans never discard analyzed loudness.
struct LoudnessEntry {
    std::int64_t fileMtime = 0;
    std::int64_t fileSize = 0;
    double gainDb = 0.0; ///< ReplayGain 2.0 offset relative to -18.0 LUFS.
    double peak = 0.0;   ///< Sample peak amplitude.
};

/// Cached true ITU-R BS.1770-4 cross-track gated album integrated loudness, keyed by case-folded album name.
struct AlbumLoudnessEntry {
    int trackCount = 0;
    double gainDb = 0.0; ///< Album ReplayGain 2.0 offset relative to -18.0 LUFS.
    double peak = 0.0;   ///< Maximum sample peak across the album.
};

/// Cached 128-bit demuxed audio payload fingerprint (`audioHash`, ADR-0003) for one track,
/// keyed by normalized path (or `normPath#cueStart` for CUE sub-tracks).
/// Stored in its own table so full catalog rescans never discard computed fingerprints.
struct AudioHashEntry {
    std::int64_t fileMtime = 0;
    std::int64_t fileSize = 0;
    std::string audioHash;
};

/// Cached BeatGridEstimator analysis for one track, keyed by normalized path
/// (or `normPath#cueStartMs` for CUE sub-tracks). Preserved across full catalog rescans.
struct BeatGridCacheEntry {
    std::int64_t fileMtime = 0;
    std::int64_t fileSize = 0;
    int algoVersion = 0;
    double primaryBpm = 0.0;
    double confidence = 0.0;
    /// Serialized piecewise timing segments (`timeMs,beatLengthMs,meter;...`, ASCII C-locale).
    std::string segmentsBlob;
};

/// SQLite 3 (+ FTS5) backing store for the scanned music & rhythm-game library (`library.db`).
/// Pure C++, no Qt (domain layer). Not thread-safe per handle: open one connection per thread
/// or guard with a mutex. WAL mode allows concurrent readers alongside a background scanner.
class LibraryDatabase {
public:
    static constexpr int kSchemaVersion = 15;

    ~LibraryDatabase();
    LibraryDatabase(LibraryDatabase&& other) noexcept;
    LibraryDatabase& operator=(LibraryDatabase&& other) noexcept;
    LibraryDatabase(const LibraryDatabase&) = delete;
    LibraryDatabase& operator=(const LibraryDatabase&) = delete;

    /// Opens or creates `dbPath` (and its parent directory), initializes schema v1 and WAL mode.
    [[nodiscard]] static Result<LibraryDatabase> open(const std::filesystem::path& dbPath);

    /// Reads all stored tracks in insertion order.
    [[nodiscard]] Result<std::vector<TrackRecord>> loadAll() const;

    /// Reads the cached modification times of scanned chart folders (`normDir -> unixSeconds`).
    [[nodiscard]] Result<std::unordered_map<std::string, std::int64_t>> loadFolderMtimes() const;

    /// Replaces the entire track catalog, FTS5 index, and folder mtime cache in a single transaction.
    [[nodiscard]] Result<void> replaceAll(const std::vector<TrackRecord>& tracks,
                                          const std::unordered_map<std::string, std::int64_t>& folderMtimes);

    /// Queries FTS5 for tracks matching all whitespace-separated prefix tokens in `query`.
    /// Returns the matching `normPath` set (empty set if nothing matched).
    [[nodiscard]] Result<std::unordered_set<std::string>> searchNormPaths(std::string_view query) const;

    /// Number of rows currently in `tracks`.
    [[nodiscard]] std::int64_t trackCount() const;

    /// Number of analyzed tracks cached in `loudness_cache`.
    [[nodiscard]] std::int64_t loudnessCount() const;

    /// Looks up cached EBU R128 loudness for `normPath` (case-folded forward-slash path).
    [[nodiscard]] std::optional<LoudnessEntry> loadLoudness(std::string_view normPath) const;

    /// Loads all cached loudness entries (for batch background scanner skip checks).
    [[nodiscard]] Result<std::unordered_map<std::string, LoudnessEntry>> loadAllLoudness() const;

    /// Stores or updates cached loudness for one audio file.
    [[nodiscard]] Result<void> saveLoudness(std::string_view normPath, const LoudnessEntry& entry);

    /// Stores a batch of analyzed loudness entries inside a single transaction.
    [[nodiscard]] Result<void>
    saveLoudnessBatch(const std::vector<std::pair<std::string, LoudnessEntry>>& entries);

    /// Number of analyzed albums cached in `album_loudness_cache`.
    [[nodiscard]] std::int64_t albumLoudnessCount() const;

    /// Looks up cached true BS.1770-4 album loudness for `albumKey` (trimmed, case-folded album name).
    [[nodiscard]] std::optional<AlbumLoudnessEntry> loadAlbumLoudness(std::string_view albumKey) const;

    /// Loads all cached album loudness entries (for batch background scanner skip checks).
    [[nodiscard]] Result<std::unordered_map<std::string, AlbumLoudnessEntry>> loadAllAlbumLoudness() const;

    /// Stores or updates cached album loudness for `albumKey`.
    [[nodiscard]] Result<void> saveAlbumLoudness(std::string_view albumKey, const AlbumLoudnessEntry& entry);

    /// Stores a batch of analyzed album loudness entries inside a single transaction.
    [[nodiscard]] Result<void>
    saveAlbumLoudnessBatch(const std::vector<std::pair<std::string, AlbumLoudnessEntry>>& entries);

    /// Number of fingerprinted tracks cached in `audio_hash_cache`.
    [[nodiscard]] std::int64_t audioHashCount() const;

    /// Looks up cached demuxed `audioHash` for `cacheKey`.
    [[nodiscard]] std::optional<AudioHashEntry> loadAudioHash(std::string_view cacheKey) const;

    /// Loads all cached `audioHash` entries (for cross-folder exact duplicate matching & skip checks).
    [[nodiscard]] Result<std::unordered_map<std::string, AudioHashEntry>> loadAllAudioHashes() const;

    /// Stores or updates a cached `audioHash` entry.
    [[nodiscard]] Result<void> saveAudioHash(std::string_view cacheKey, const AudioHashEntry& entry);

    /// Stores a batch of `audioHash` entries inside a single transaction.
    [[nodiscard]] Result<void>
    saveAudioHashBatch(const std::vector<std::pair<std::string, AudioHashEntry>>& entries);

    /// Number of analyzed beat grids cached in `beat_grid_cache`.
    [[nodiscard]] std::int64_t beatGridCount() const;

    /// Looks up cached BeatGrid analysis for `cacheKey`.
    [[nodiscard]] std::optional<BeatGridCacheEntry> loadBeatGrid(std::string_view cacheKey) const;

    /// Loads all cached BeatGrid entries (for startup/rescan BPM backfill).
    [[nodiscard]] Result<std::unordered_map<std::string, BeatGridCacheEntry>> loadAllBeatGrids() const;

    /// Stores or updates a cached BeatGrid entry.
    [[nodiscard]] Result<void> saveBeatGrid(std::string_view cacheKey, const BeatGridCacheEntry& entry);

    /// Backfills `tracks.bpm` for rows matching `(normPath, cueStart)` whose stored `bpm <= 0.5`.
    /// Never overwrites authored beatmap or ID3 BPM tags.
    [[nodiscard]] Result<void> backfillTrackBpm(std::string_view normPath, double cueStart, double bpm);

    /// Clears cached tracks, FTS index, and folder mtimes so the next scan rebuilds from scratch
    /// while preserving `loudness_cache`, `audio_hash_cache`, and `beat_grid_cache`.
    [[nodiscard]] Result<void> clearIndex();

private:
    explicit LibraryDatabase(sqlite3* db)
        : m_db(db) {}
    [[nodiscard]] Result<void> initSchema();

    sqlite3* m_db = nullptr;
};

} // namespace opus::library
