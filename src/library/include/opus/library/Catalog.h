// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/sources/Chart.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace opus::library {

enum class SongSource {
    Folder,
    Osu,
    OsuLazer,
    Malody,
    StepMania,
    Quaver,
    Taiko,
    GeometryDash,
};

/// One row of the song list: what the first, file-scanning version of the library shows
/// (before library.db and cross-source matching, LIBRARY_MODEL §2). Text is UTF-8.
struct Song {
    std::filesystem::path audio;
    std::string title;
    std::string artist;
    std::string album;
    SongSource source = SongSource::Folder;
    std::filesystem::path artwork; ///< An image file next to the audio (osu! background, cover.jpg).
    bool embeddedArtwork = false;  ///< The audio file carries its own picture.
    std::string altTitle;          ///< Romanised title when `title` is in the original script.
    std::string altArtist;         ///< Romanised artist, likewise (both feed the search).
    std::string mapper;            ///< Chart author, for osu! and Malody songs.
    double bpm = 0.0;
    double durationSeconds = 0.0; ///< 0 when not known without decoding.
    double cueStartSeconds = 0.0; ///< Start offset inside audio file for CUE-sheet virtual tracks.
    double cueEndSeconds = -1.0;  ///< End offset inside audio file (-1 = play until EOF).
    int trackNumber = 0;
    int discNumber = 0;
    int speedVersions = 0; ///< Speed variants of this song in the same chart set, folded into it.
    bool hasVideo = false;
    std::filesystem::path video;    ///< Beatmap background video file, when present on disk.
    std::int32_t videoOffsetMs = 0; ///< Video start offset from the .osu [Events] Video line.
    bool hasStoryboard = false;
    std::filesystem::path storyboard;       ///< Beatmap .osu or .osb file carrying storyboard events.
    std::int64_t addedAt = 0;               ///< File modification time (Unix seconds), for Recently Added.
    std::int64_t fileMtime = 0;             ///< Exact file mtime (Unix seconds) for incremental scans.
    std::int64_t fileSize = 0;              ///< Exact file size in bytes for incremental scans.
    std::vector<std::string> beatmapHashes; ///< .osu MD5 hashes belonging to this song (for collection.db).
    double starRating = 0.0; ///< Highest beatmap Star Rating (osu! SR) across difficulties, 0 = unknown.
    int gameMode = -1;       ///< osu! ruleset mode (0=osu, 1=taiko, 2=catch, 3=mania, -1=unknown).
    std::int32_t previewTimeMs = -1; ///< Mapper-chosen chorus preview offset in ms (-1 = unset).
    std::string originSource;        ///< Beatmap `Source` metadata (anime/game/album origin).
    std::string beatmapTags;         ///< Beatmap `Tags` metadata (space-separated searchable keywords).
};

/// Cached metadata for one previously scanned audio file, keyed by normalized UTF-8 path.
struct CachedMusicFile {
    std::int64_t mtime = 0;
    std::int64_t size = 0;
    Song song;
};

/// Songs of scanned chart sets: one per distinct audio, with speed variants folded into their
/// original (LIBRARY_MODEL §5). [thread: worker] — checks that background images exist.
/// `cancel`, when set, stops the work early (the partial result is then meaningless).
[[nodiscard]] std::vector<Song> songsFromChartSets(const std::vector<sources::ChartSet>& sets,
                                                   const std::atomic_bool* cancel = nullptr);

/// Every audio file under `root`, with its tags; files without tags fall back to
/// "Artist - Title" in the file name. Read-only. [thread: worker]
[[nodiscard]] std::vector<Song> scanMusicFolder(const std::filesystem::path& root,
                                                const std::atomic_bool* cancel = nullptr);

/// Incremental music folder scan: files whose `(mtime, size)` match `previousByNormPath` reuse the
/// cached `Song` without re-probing tags through FFmpeg. Read-only. [thread: worker]
[[nodiscard]] std::vector<Song>
scanMusicFolderIncremental(const std::filesystem::path& root,
                           const std::unordered_map<std::string, CachedMusicFile>& previousByNormPath,
                           const std::atomic_bool* cancel = nullptr);

/// Audio extensions the folder scan picks up (lower case, with the dot).
[[nodiscard]] bool isAudioExtension(const std::filesystem::path& extension);

/// Read-only metadata inferred from a filename stem when embedded tags are missing.
struct FilenameTags {
    std::string title;
    std::string artist;
    int trackNumber = 0;
    int discNumber = 0;
};

/// Parses common track/disc prefixes and "Artist - Title" patterns from a file stem without
/// modifying any file on disk. Safe against rate labels ("1.05x Endymion") and numeric titles.
[[nodiscard]] FilenameTags inferTagsFromFilename(std::string_view stem);

} // namespace opus::library
