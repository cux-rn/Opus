// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/core/Result.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct sqlite3;

namespace opus::library {

struct UserPlaylist {
    std::string id;
    std::string name;
    std::vector<std::string> tracks; ///< Normalized track path keys in manual order.
};

struct SavedView {
    std::string id;
    std::string name;
    std::string filter;
    std::string quickFilter;
    std::string sortBy;
    bool sortDescending = false;
};

struct TrackPlaybackPrefs {
    double speed = 1.0;
    double pitchSemitones = 0.0;
};

struct TrackMediaBinding {
    std::string videoPath;
    int videoOffsetMs = 0;
};

struct TrackMetadataOverride {
    std::string title;
    std::string artist;
    std::string album;
    double bpm = 0.0;
};

struct ArtistInfoRecord {
    std::string name;
    std::string bio;
    std::string country;
    std::string activeYears;
    std::string tags;
    std::string imagePath;
    std::string source;
    std::string sourceUrl;
    std::int64_t updatedAtMs = 0;
};

struct OnlineTrackRecord {
    std::string pluginId;
    std::string trackId;
    std::string title;
    std::string artist;
    std::string album;
    std::string coverUrl;
    std::string source;
    double duration = 0.0;
    std::string metaJson;
};

struct PlayEvent {
    std::string trackKey;
    std::int64_t playedAtMs = 0;
};

struct RadioStation {
    std::string id;
    std::string name;
    std::string url;
    std::string genre;
};

struct PodcastFeed {
    std::string id;
    std::string title;
    std::string url;
    std::string author;
};

struct NetworkSource {
    std::string id;
    std::string name;
    std::string kind; ///< "subsonic", "jellyfin", or "webdav"
    std::string url;
    std::string username;
    std::string secret; ///< Password (Subsonic / WebDAV) or API Key (Jellyfin / Emby)
};

struct UserSnapshot {
    std::unordered_set<std::string> loved;
    std::unordered_map<std::string, int> playCounts;
    std::unordered_map<std::string, std::int64_t> lastPlayedMs;
    std::unordered_map<std::string, int> lyricOffsetsMs;
    std::unordered_map<std::string, std::string> customLyrics;
    std::vector<UserPlaylist> playlists;
    std::vector<SavedView> savedViews;
    std::unordered_map<std::string, TrackPlaybackPrefs> trackPlayback;
    std::unordered_map<std::string, TrackMediaBinding> trackMedia;
    std::unordered_map<std::string, int> trackRatings;
    std::unordered_set<std::string> lovedGroups;
    std::unordered_map<std::string, TrackMetadataOverride> trackMetaOverrides;
    std::vector<PlayEvent> playEvents;         ///< Timestamped play history for weekly/monthly recaps.
    std::vector<RadioStation> radioStations;   ///< Saved Internet Radio stations (user-managed).
    std::vector<PodcastFeed> podcastFeeds;     ///< Subscribed Podcast RSS feeds (user-managed).
    std::vector<NetworkSource> networkSources; ///< Saved Subsonic/Navidrome, Jellyfin/Emby, WebDAV servers.
    std::unordered_map<std::string, std::vector<std::string>>
        trackTags; ///< Personal user tags per track key (lowercase, deduplicated).
    struct TrackBookmark {
        double positionSec = 0.0;
        std::string label;
    };
    std::unordered_map<std::string, std::vector<TrackBookmark>>
        trackBookmarks; ///< Timestamped practice / reference bookmarks per track key.
    struct TrackKiaiInterval {
        double startSec = 0.0;
        double endSec = 0.0;
    };
    std::unordered_map<std::string, std::vector<TrackKiaiInterval>>
        trackKiai; ///< User-marked custom Kiai climax intervals [startSec, endSec) per track key.
    struct CustomEqPreset {
        std::string name;
        std::string apoText;
    };
    std::vector<CustomEqPreset> eqPresets; ///< User-saved custom PEQ profiles in Equalizer APO text format.
    std::unordered_map<std::string, std::string>
        customArtwork; ///< Track key -> cached local cover image path (never modifies audio files).
    std::unordered_map<std::string, ArtistInfoRecord>
        artistInfo; ///< Lowercased artist key -> cached biography, tags, origin & local portrait path.
    std::unordered_map<std::string, OnlineTrackRecord>
        onlineTracks; ///< Canonical `online://<pluginId>/<trackId>` key -> metadata for play history &
                      ///< replay.
};

/// SQLite 3 (WAL) backing store for precious user data (`user.db`, ADR-0003).
/// Pure C++, no Qt (domain layer). Kept separate from the rebuildable `library.db` cache.
class UserDatabase {
public:
    static constexpr int kSchemaVersion = 16;

    ~UserDatabase();
    UserDatabase(UserDatabase&& other) noexcept;
    UserDatabase& operator=(UserDatabase&& other) noexcept;
    UserDatabase(const UserDatabase&) = delete;
    UserDatabase& operator=(const UserDatabase&) = delete;

    [[nodiscard]] static Result<UserDatabase> open(const std::filesystem::path& dbPath);

    [[nodiscard]] Result<UserSnapshot> load() const;
    [[nodiscard]] Result<void> save(const UserSnapshot& snapshot);
    [[nodiscard]] bool isEmpty() const;

private:
    explicit UserDatabase(sqlite3* db)
        : m_db(db) {}
    [[nodiscard]] Result<void> initSchema();

    sqlite3* m_db = nullptr;
};

} // namespace opus::library
