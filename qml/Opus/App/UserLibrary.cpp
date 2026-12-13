// SPDX-License-Identifier: GPL-3.0-or-later
#include "UserLibrary.h"

#include "opus/library/M3uPlaylist.h"
#include "opus/library/ThirdPartyImport.h"
#include "opus/library/UserDatabase.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMetaObject>
#include <QtCore/QPointer>
#include <QtCore/QRandomGenerator>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>
#include <QtCore/QThread>
#include <QtCore/QThreadPool>
#include <QtCore/QTimeZone>
#include <QtCore/QTimer>
#include <QtCore/QUuid>
#include <QtCore/QVariantMap>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>

#include <algorithm>
#include <array>
#include <cmath>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <random>
#include <vector>

namespace opus::ui {

namespace {

struct PlaylistRecord {
    QString id;
    QString name;
    QStringList tracks; ///< Normalized path keys, in manual order.
};

struct SavedViewRecord {
    QString id;
    QString name;
    QString filter;
    QString quickFilter;
    QString sortBy;
    bool sortDescending = false;
};

struct TrackPlaybackRecord {
    double speed = 1.0;
    double pitchSemitones = 0.0;
};

struct TrackMediaRecord {
    QString videoPath;
    int videoOffsetMs = 0;
};

struct PlayEventRecord {
    QString trackKey;
    qint64 playedAtMs = 0;
};

struct RadioStationRecord {
    QString id;
    QString name;
    QString url;
    QString genre;
};

struct PodcastFeedRecord {
    QString id;
    QString title;
    QString url;
    QString author;
};

struct NetworkSourceRecord {
    QString id;
    QString name;
    QString kind;
    QString url;
    QString username;
    QString secret;
};

struct UserState {
    bool loaded = false;
    bool asyncLoading = false;
    QString testFilePath;
    QSet<QString> loved;
    QHash<QString, int> playCounts;
    QHash<QString, qint64> lastPlayedMs;
    std::vector<PlayEventRecord> playEvents;
    QHash<QString, int> lyricOffsetsMs;
    QHash<QString, QString> customLyrics;
    std::vector<PlaylistRecord> playlists;
    std::vector<SavedViewRecord> savedViews;
    std::vector<RadioStationRecord> radioStations;
    std::vector<PodcastFeedRecord> podcastFeeds;
    std::vector<NetworkSourceRecord> networkSources;
    QHash<QString, TrackPlaybackRecord> trackPlayback;
    QHash<QString, TrackMediaRecord> trackMedia;
    QHash<QString, int> trackRatings;
    QSet<QString> lovedGroups;
    QHash<QString, UserLibrary::TrackMetaOverrideData> trackMetaOverrides;
    QHash<QString, QStringList> trackTags;
    struct BookmarkRecord {
        double positionSec = 0.0;
        QString label;
    };
    QHash<QString, std::vector<BookmarkRecord>> trackBookmarks;
    struct KiaiRecord {
        double startSec = 0.0;
        double endSec = 0.0;
    };
    QHash<QString, std::vector<KiaiRecord>> trackKiai;
    struct CustomEqPresetRecord {
        QString name;
        QString apoText;
    };
    std::vector<CustomEqPresetRecord> eqPresets;
    QHash<QString, QString> customArtwork;
    struct ArtistInfoData {
        QString name;
        QString bio;
        QString country;
        QString activeYears;
        QString tags;
        QString imagePath;
        QString source;
        QString sourceUrl;
        qint64 updatedAtMs = 0;
    };
    QHash<QString, ArtistInfoData> artistInfo;
    QHash<QString, UserLibrary::OnlineTrackData> onlineTracks;
    // Runtime-only snapshot of live paths currently present in LibraryModel (not persisted to DB).
    QSet<QString> knownLibraryKeys;
    bool hasKnownLibrary = false;
    QStringList pendingRelinkPaths;
    QPointer<UserLibrary> activeInstance;
};

UserState& state() {
    static UserState s;
    return s;
}

QString dbStorageFile() {
    const UserState& s = state();
    if (!s.testFilePath.isEmpty()) {
        if (s.testFilePath.endsWith(QStringLiteral(".json"), Qt::CaseInsensitive)) {
            return s.testFilePath.chopped(5) + QStringLiteral(".db");
        }
        return s.testFilePath;
    }
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/user.db");
}

QString legacyJsonFile() {
    const UserState& s = state();
    if (!s.testFilePath.isEmpty()) {
        return s.testFilePath.endsWith(QStringLiteral(".json"), Qt::CaseInsensitive) ? s.testFilePath
                                                                                     : QString();
    }
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/user.json");
}

QString normalizeKey(const QString& path) {
    return QDir::fromNativeSeparators(path).trimmed().toCaseFolded();
}

std::string toUtf8(const QString& text) {
    const QByteArray bytes = text.toUtf8();
    return {bytes.constData(), static_cast<std::size_t>(bytes.size())};
}

QString fromUtf8(const std::string& text) {
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

void saveState();

bool loadFromLegacyJson(const QString& jsonPath, UserState& s) {
    if (jsonPath.isEmpty()) {
        return false;
    }
    QFile file(jsonPath);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    if (root.isEmpty()) {
        return false;
    }
    const QJsonArray lovedArray = root.value(QStringLiteral("loved")).toArray();
    for (const QJsonValue& v : lovedArray) {
        const QString key = normalizeKey(v.toString());
        if (!key.isEmpty()) {
            s.loved.insert(key);
        }
    }
    const QJsonObject countsObj = root.value(QStringLiteral("playCounts")).toObject();
    for (auto it = countsObj.begin(); it != countsObj.end(); ++it) {
        const QString key = normalizeKey(it.key());
        const int count = it.value().toInt();
        if (!key.isEmpty() && count > 0) {
            s.playCounts.insert(key, count);
        }
    }
    const QJsonObject playedObj = root.value(QStringLiteral("lastPlayedMs")).toObject();
    for (auto it = playedObj.begin(); it != playedObj.end(); ++it) {
        const QString key = normalizeKey(it.key());
        const qint64 ts = it.value().toVariant().toLongLong();
        if (!key.isEmpty() && ts > 0) {
            s.lastPlayedMs.insert(key, ts);
        }
    }
    const QJsonObject offsetsObj = root.value(QStringLiteral("lyricOffsetsMs")).toObject();
    for (auto it = offsetsObj.begin(); it != offsetsObj.end(); ++it) {
        const QString key = normalizeKey(it.key());
        const int offset = std::clamp(it.value().toInt(), -10000, 10000);
        if (!key.isEmpty() && offset != 0) {
            s.lyricOffsetsMs.insert(key, offset);
        }
    }
    const QJsonObject customObj = root.value(QStringLiteral("customLyrics")).toObject();
    for (auto it = customObj.begin(); it != customObj.end(); ++it) {
        const QString key = normalizeKey(it.key());
        const QString lrc = it.value().toString().trimmed();
        if (!key.isEmpty() && !lrc.isEmpty()) {
            s.customLyrics.insert(key, lrc);
        }
    }
    const QJsonArray playlistsArray = root.value(QStringLiteral("playlists")).toArray();
    for (const QJsonValue& v : playlistsArray) {
        const QJsonObject obj = v.toObject();
        PlaylistRecord pl;
        pl.id = obj.value(QStringLiteral("id")).toString();
        pl.name = obj.value(QStringLiteral("name")).toString().trimmed();
        if (pl.id.isEmpty() || pl.name.isEmpty()) {
            continue;
        }
        const QJsonArray tracks = obj.value(QStringLiteral("tracks")).toArray();
        for (const QJsonValue& t : tracks) {
            const QString key = normalizeKey(t.toString());
            if (!key.isEmpty() && !pl.tracks.contains(key)) {
                pl.tracks.append(key);
            }
        }
        s.playlists.push_back(std::move(pl));
    }
    return true;
}

void clearStateCollections(UserState& s) {
    s.loved.clear();
    s.playCounts.clear();
    s.lastPlayedMs.clear();
    s.playEvents.clear();
    s.lyricOffsetsMs.clear();
    s.customLyrics.clear();
    s.playlists.clear();
    s.savedViews.clear();
    s.radioStations.clear();
    s.podcastFeeds.clear();
    s.networkSources.clear();
    s.trackPlayback.clear();
    s.trackMedia.clear();
    s.trackRatings.clear();
    s.lovedGroups.clear();
    s.trackMetaOverrides.clear();
    s.trackTags.clear();
    s.trackBookmarks.clear();
    s.trackKiai.clear();
    s.eqPresets.clear();
    s.customArtwork.clear();
    s.artistInfo.clear();
    s.onlineTracks.clear();
}

void applySnapshot(const library::UserSnapshot& snap, UserState& s) {
    clearStateCollections(s);
    for (const std::string& k : snap.loved) {
        s.loved.insert(fromUtf8(k));
    }
    for (const auto& [k, v] : snap.playCounts) {
        s.playCounts.insert(fromUtf8(k), v);
    }
    for (const auto& [k, v] : snap.lastPlayedMs) {
        s.lastPlayedMs.insert(fromUtf8(k), static_cast<qint64>(v));
    }
    for (const auto& [k, v] : snap.lyricOffsetsMs) {
        s.lyricOffsetsMs.insert(fromUtf8(k), v);
    }
    for (const auto& [k, v] : snap.customLyrics) {
        s.customLyrics.insert(fromUtf8(k), fromUtf8(v));
    }
    for (const auto& [k, v] : snap.customArtwork) {
        const QString key = fromUtf8(k);
        const QString path = fromUtf8(v);
        if (!key.isEmpty() && !path.isEmpty()) {
            s.customArtwork.insert(key, path);
        }
    }
    for (const auto& [k, v] : snap.artistInfo) {
        const QString key = fromUtf8(k);
        if (key.isEmpty()) {
            continue;
        }
        UserState::ArtistInfoData rec;
        rec.name = fromUtf8(v.name);
        rec.bio = fromUtf8(v.bio);
        rec.country = fromUtf8(v.country);
        rec.activeYears = fromUtf8(v.activeYears);
        rec.tags = fromUtf8(v.tags);
        rec.imagePath = fromUtf8(v.imagePath);
        rec.source = fromUtf8(v.source);
        rec.sourceUrl = fromUtf8(v.sourceUrl);
        rec.updatedAtMs = static_cast<qint64>(v.updatedAtMs);
        s.artistInfo.insert(key, std::move(rec));
    }
    for (const auto& [k, v] : snap.onlineTracks) {
        const QString key = fromUtf8(k);
        if (key.isEmpty()) {
            continue;
        }
        UserLibrary::OnlineTrackData rec;
        rec.key = key;
        rec.pluginId = fromUtf8(v.pluginId);
        rec.trackId = fromUtf8(v.trackId);
        rec.title = fromUtf8(v.title);
        rec.artist = fromUtf8(v.artist);
        rec.album = fromUtf8(v.album);
        rec.coverUrl = fromUtf8(v.coverUrl);
        rec.source = fromUtf8(v.source);
        rec.duration = v.duration;
        rec.metaJson = fromUtf8(v.metaJson);
        s.onlineTracks.insert(key, std::move(rec));
    }
    s.playlists.reserve(snap.playlists.size());
    for (const library::UserPlaylist& pl : snap.playlists) {
        PlaylistRecord rec;
        rec.id = fromUtf8(pl.id);
        rec.name = fromUtf8(pl.name);
        rec.tracks.reserve(static_cast<qsizetype>(pl.tracks.size()));
        for (const std::string& tr : pl.tracks) {
            rec.tracks.append(fromUtf8(tr));
        }
        s.playlists.push_back(std::move(rec));
    }
    s.savedViews.reserve(snap.savedViews.size());
    for (const library::SavedView& sv : snap.savedViews) {
        SavedViewRecord rec;
        rec.id = fromUtf8(sv.id);
        rec.name = fromUtf8(sv.name);
        rec.filter = fromUtf8(sv.filter);
        rec.quickFilter = fromUtf8(sv.quickFilter);
        rec.sortBy = fromUtf8(sv.sortBy);
        rec.sortDescending = sv.sortDescending;
        s.savedViews.push_back(std::move(rec));
    }
    for (const auto& [k, v] : snap.trackPlayback) {
        s.trackPlayback.insert(fromUtf8(k), {v.speed, v.pitchSemitones});
    }
    for (const auto& [k, v] : snap.trackMedia) {
        s.trackMedia.insert(fromUtf8(k), {fromUtf8(v.videoPath), v.videoOffsetMs});
    }
    for (const auto& [k, v] : snap.trackRatings) {
        s.trackRatings.insert(fromUtf8(k), v);
    }
    for (const auto& [k, tags] : snap.trackTags) {
        QStringList list;
        list.reserve(static_cast<qsizetype>(tags.size()));
        for (const std::string& t : tags) {
            const QString qt = fromUtf8(t);
            if (!qt.isEmpty() && !list.contains(qt)) {
                list.append(qt);
            }
        }
        if (!list.isEmpty()) {
            s.trackTags.insert(fromUtf8(k), list);
        }
    }
    for (const auto& [k, bms] : snap.trackBookmarks) {
        std::vector<UserState::BookmarkRecord> vec;
        vec.reserve(bms.size());
        for (const auto& bm : bms) {
            if (bm.positionSec >= 0.0) {
                vec.push_back({bm.positionSec, fromUtf8(bm.label)});
            }
        }
        if (!vec.empty()) {
            std::sort(vec.begin(), vec.end(),
                      [](const auto& a, const auto& b) { return a.positionSec < b.positionSec; });
            s.trackBookmarks.insert(fromUtf8(k), std::move(vec));
        }
    }
    for (const auto& [k, ivs] : snap.trackKiai) {
        std::vector<UserState::KiaiRecord> vec;
        vec.reserve(ivs.size());
        for (const auto& iv : ivs) {
            if (iv.startSec >= 0.0 && iv.endSec > iv.startSec) {
                vec.push_back({iv.startSec, iv.endSec});
            }
        }
        if (!vec.empty()) {
            std::sort(vec.begin(), vec.end(),
                      [](const auto& a, const auto& b) { return a.startSec < b.startSec; });
            s.trackKiai.insert(fromUtf8(k), std::move(vec));
        }
    }
    s.eqPresets.reserve(snap.eqPresets.size());
    for (const auto& preset : snap.eqPresets) {
        const QString name = fromUtf8(preset.name).trimmed();
        const QString apo = fromUtf8(preset.apoText).trimmed();
        if (!name.isEmpty() && !apo.isEmpty()) {
            s.eqPresets.push_back({name, apo});
        }
    }
    for (const std::string& g : snap.lovedGroups) {
        s.lovedGroups.insert(fromUtf8(g));
    }
    for (const auto& [k, v] : snap.trackMetaOverrides) {
        UserLibrary::TrackMetaOverrideData d{fromUtf8(v.title), fromUtf8(v.artist), fromUtf8(v.album), v.bpm};
        if (!d.isEmpty()) {
            s.trackMetaOverrides.insert(fromUtf8(k), std::move(d));
        }
    }
    s.playEvents.reserve(snap.playEvents.size());
    for (const library::PlayEvent& ev : snap.playEvents) {
        const QString key = fromUtf8(ev.trackKey);
        if (!key.isEmpty() && ev.playedAtMs > 0) {
            s.playEvents.push_back({key, static_cast<qint64>(ev.playedAtMs)});
        }
    }
    // One-time upgrade seed: if upgrading from schema <= 6, seed playEvents from lastPlayedMs.
    if (s.playEvents.empty() && !s.lastPlayedMs.isEmpty()) {
        for (auto it = s.lastPlayedMs.cbegin(); it != s.lastPlayedMs.cend(); ++it) {
            if (it.value() > 0) {
                s.playEvents.push_back({it.key(), it.value()});
            }
        }
    }
    s.radioStations.reserve(snap.radioStations.size());
    for (const library::RadioStation& st : snap.radioStations) {
        RadioStationRecord rec;
        rec.id = fromUtf8(st.id);
        rec.name = fromUtf8(st.name);
        rec.url = fromUtf8(st.url);
        rec.genre = fromUtf8(st.genre);
        if (!rec.id.isEmpty() && !rec.url.isEmpty()) {
            s.radioStations.push_back(std::move(rec));
        }
    }
    s.podcastFeeds.reserve(snap.podcastFeeds.size());
    for (const library::PodcastFeed& feed : snap.podcastFeeds) {
        PodcastFeedRecord rec;
        rec.id = fromUtf8(feed.id);
        rec.title = fromUtf8(feed.title);
        rec.url = fromUtf8(feed.url);
        rec.author = fromUtf8(feed.author);
        if (!rec.id.isEmpty() && !rec.url.isEmpty()) {
            s.podcastFeeds.push_back(std::move(rec));
        }
    }
    s.networkSources.reserve(snap.networkSources.size());
    for (const library::NetworkSource& src : snap.networkSources) {
        NetworkSourceRecord rec;
        rec.id = fromUtf8(src.id);
        rec.name = fromUtf8(src.name);
        rec.kind = fromUtf8(src.kind);
        rec.url = fromUtf8(src.url);
        rec.username = fromUtf8(src.username);
        rec.secret = fromUtf8(src.secret);
        if (!rec.id.isEmpty() && !rec.url.isEmpty()) {
            s.networkSources.push_back(std::move(rec));
        }
    }
}

void ensureLoaded() {
    UserState& s = state();
    if (s.loaded) {
        return;
    }
    s.loaded = true;
    s.asyncLoading = false;
    clearStateCollections(s);

    const std::filesystem::path dbPath(dbStorageFile().toStdWString());
    if (auto db = library::UserDatabase::open(dbPath)) {
        if (!db->isEmpty()) {
            if (auto snap = db->load()) {
                applySnapshot(*snap, s);
                return;
            }
        }
    }

    // One-time lossless migration from legacy user.json into SQLite user.db.
    if (loadFromLegacyJson(legacyJsonFile(), s)) {
        saveState();
    }
}

library::UserSnapshot buildSnapshot(const UserState& s) {
    library::UserSnapshot snap;
    for (const QString& key : s.loved) {
        snap.loved.insert(toUtf8(key));
    }
    for (auto it = s.playCounts.begin(); it != s.playCounts.end(); ++it) {
        snap.playCounts.emplace(toUtf8(it.key()), it.value());
    }
    for (auto it = s.lastPlayedMs.begin(); it != s.lastPlayedMs.end(); ++it) {
        snap.lastPlayedMs.emplace(toUtf8(it.key()), static_cast<std::int64_t>(it.value()));
    }
    for (auto it = s.lyricOffsetsMs.begin(); it != s.lyricOffsetsMs.end(); ++it) {
        snap.lyricOffsetsMs.emplace(toUtf8(it.key()), it.value());
    }
    for (auto it = s.customLyrics.begin(); it != s.customLyrics.end(); ++it) {
        snap.customLyrics.emplace(toUtf8(it.key()), toUtf8(it.value()));
    }
    for (auto it = s.customArtwork.begin(); it != s.customArtwork.end(); ++it) {
        if (!it.key().isEmpty() && !it.value().isEmpty()) {
            snap.customArtwork.emplace(toUtf8(it.key()), toUtf8(it.value()));
        }
    }
    for (auto it = s.artistInfo.begin(); it != s.artistInfo.end(); ++it) {
        if (it.key().isEmpty()) {
            continue;
        }
        library::ArtistInfoRecord rec;
        rec.name = toUtf8(it.value().name);
        rec.bio = toUtf8(it.value().bio);
        rec.country = toUtf8(it.value().country);
        rec.activeYears = toUtf8(it.value().activeYears);
        rec.tags = toUtf8(it.value().tags);
        rec.imagePath = toUtf8(it.value().imagePath);
        rec.source = toUtf8(it.value().source);
        rec.sourceUrl = toUtf8(it.value().sourceUrl);
        rec.updatedAtMs = static_cast<std::int64_t>(it.value().updatedAtMs);
        snap.artistInfo.emplace(toUtf8(it.key()), std::move(rec));
    }
    for (auto it = s.onlineTracks.begin(); it != s.onlineTracks.end(); ++it) {
        if (it.key().isEmpty()) {
            continue;
        }
        library::OnlineTrackRecord rec;
        rec.pluginId = toUtf8(it.value().pluginId);
        rec.trackId = toUtf8(it.value().trackId);
        rec.title = toUtf8(it.value().title);
        rec.artist = toUtf8(it.value().artist);
        rec.album = toUtf8(it.value().album);
        rec.coverUrl = toUtf8(it.value().coverUrl);
        rec.source = toUtf8(it.value().source);
        rec.duration = it.value().duration;
        rec.metaJson = toUtf8(it.value().metaJson);
        snap.onlineTracks.emplace(toUtf8(it.key()), std::move(rec));
    }
    snap.playlists.reserve(s.playlists.size());
    for (const PlaylistRecord& pl : s.playlists) {
        library::UserPlaylist rec;
        rec.id = toUtf8(pl.id);
        rec.name = toUtf8(pl.name);
        rec.tracks.reserve(static_cast<std::size_t>(pl.tracks.size()));
        for (const QString& key : pl.tracks) {
            rec.tracks.push_back(toUtf8(key));
        }
        snap.playlists.push_back(std::move(rec));
    }
    snap.savedViews.reserve(s.savedViews.size());
    for (const SavedViewRecord& sv : s.savedViews) {
        library::SavedView rec;
        rec.id = toUtf8(sv.id);
        rec.name = toUtf8(sv.name);
        rec.filter = toUtf8(sv.filter);
        rec.quickFilter = toUtf8(sv.quickFilter);
        rec.sortBy = toUtf8(sv.sortBy);
        rec.sortDescending = sv.sortDescending;
        snap.savedViews.push_back(std::move(rec));
    }
    for (auto it = s.trackPlayback.begin(); it != s.trackPlayback.end(); ++it) {
        snap.trackPlayback.emplace(toUtf8(it.key()),
                                   library::TrackPlaybackPrefs{it.value().speed, it.value().pitchSemitones});
    }
    for (auto it = s.trackMedia.begin(); it != s.trackMedia.end(); ++it) {
        if (!it.value().videoPath.isEmpty()) {
            snap.trackMedia.emplace(toUtf8(it.key()), library::TrackMediaBinding{toUtf8(it.value().videoPath),
                                                                                 it.value().videoOffsetMs});
        }
    }
    for (auto it = s.trackRatings.begin(); it != s.trackRatings.end(); ++it) {
        if (it.value() >= 1 && it.value() <= 5) {
            snap.trackRatings.emplace(toUtf8(it.key()), it.value());
        }
    }
    for (auto it = s.trackTags.begin(); it != s.trackTags.end(); ++it) {
        if (it.value().isEmpty()) {
            continue;
        }
        std::vector<std::string> vec;
        vec.reserve(static_cast<std::size_t>(it.value().size()));
        for (const QString& t : it.value()) {
            if (!t.isEmpty()) {
                vec.push_back(toUtf8(t));
            }
        }
        if (!vec.empty()) {
            snap.trackTags.emplace(toUtf8(it.key()), std::move(vec));
        }
    }
    for (auto it = s.trackBookmarks.begin(); it != s.trackBookmarks.end(); ++it) {
        if (it.value().empty()) {
            continue;
        }
        std::vector<library::UserSnapshot::TrackBookmark> vec;
        vec.reserve(it.value().size());
        for (const auto& bm : it.value()) {
            if (bm.positionSec >= 0.0) {
                vec.push_back({bm.positionSec, toUtf8(bm.label)});
            }
        }
        if (!vec.empty()) {
            snap.trackBookmarks.emplace(toUtf8(it.key()), std::move(vec));
        }
    }
    for (auto it = s.trackKiai.begin(); it != s.trackKiai.end(); ++it) {
        if (it.value().empty()) {
            continue;
        }
        std::vector<library::UserSnapshot::TrackKiaiInterval> vec;
        vec.reserve(it.value().size());
        for (const auto& iv : it.value()) {
            if (iv.startSec >= 0.0 && iv.endSec > iv.startSec) {
                vec.push_back({iv.startSec, iv.endSec});
            }
        }
        if (!vec.empty()) {
            snap.trackKiai.emplace(toUtf8(it.key()), std::move(vec));
        }
    }
    snap.eqPresets.reserve(s.eqPresets.size());
    for (const auto& preset : s.eqPresets) {
        if (!preset.name.isEmpty() && !preset.apoText.isEmpty()) {
            snap.eqPresets.push_back({toUtf8(preset.name), toUtf8(preset.apoText)});
        }
    }
    for (const QString& g : s.lovedGroups) {
        if (!g.isEmpty()) {
            snap.lovedGroups.insert(toUtf8(g));
        }
    }
    for (auto it = s.trackMetaOverrides.begin(); it != s.trackMetaOverrides.end(); ++it) {
        if (!it.value().isEmpty()) {
            snap.trackMetaOverrides.emplace(
                toUtf8(it.key()),
                library::TrackMetadataOverride{toUtf8(it.value().title), toUtf8(it.value().artist),
                                               toUtf8(it.value().album), it.value().bpm});
        }
    }
    snap.playEvents.reserve(s.playEvents.size());
    for (const PlayEventRecord& ev : s.playEvents) {
        if (!ev.trackKey.isEmpty() && ev.playedAtMs > 0) {
            snap.playEvents.push_back({toUtf8(ev.trackKey), static_cast<std::int64_t>(ev.playedAtMs)});
        }
    }
    snap.radioStations.reserve(s.radioStations.size());
    for (const RadioStationRecord& st : s.radioStations) {
        if (!st.id.isEmpty() && !st.url.isEmpty()) {
            snap.radioStations.push_back({toUtf8(st.id), toUtf8(st.name), toUtf8(st.url), toUtf8(st.genre)});
        }
    }
    snap.podcastFeeds.reserve(s.podcastFeeds.size());
    for (const PodcastFeedRecord& feed : s.podcastFeeds) {
        if (!feed.id.isEmpty() && !feed.url.isEmpty()) {
            snap.podcastFeeds.push_back(
                {toUtf8(feed.id), toUtf8(feed.title), toUtf8(feed.url), toUtf8(feed.author)});
        }
    }
    snap.networkSources.reserve(s.networkSources.size());
    for (const NetworkSourceRecord& src : s.networkSources) {
        if (!src.id.isEmpty() && !src.url.isEmpty()) {
            snap.networkSources.push_back({toUtf8(src.id), toUtf8(src.name), toUtf8(src.kind),
                                           toUtf8(src.url), toUtf8(src.username), toUtf8(src.secret)});
        }
    }

    return snap;
}

struct AsyncSaveCoordinator {
    std::mutex mutex;
    std::condition_variable doneCv;
    bool workerActive = false;
    bool hasPending = false;
    std::filesystem::path pendingPath;
    library::UserSnapshot pendingSnap;

    // Accessed only on the Qt main thread.
    bool dirty = false;
    QPointer<QTimer> debounceTimer;
    bool quitHookConnected = false;
};

AsyncSaveCoordinator& saveCoordinator() {
    static AsyncSaveCoordinator coord;
    return coord;
}

void writeSnapshotSync(const std::filesystem::path& dbPath, const library::UserSnapshot& snap) {
    if (auto db = library::UserDatabase::open(dbPath)) {
        (void)db->save(snap);
    }
}

void enqueueAsyncSnapshotWrite(std::filesystem::path dbPath, library::UserSnapshot snap) {
    AsyncSaveCoordinator& coord = saveCoordinator();
    bool startWorker = false;
    {
        const std::lock_guard lock(coord.mutex);
        coord.pendingPath = std::move(dbPath);
        coord.pendingSnap = std::move(snap);
        coord.hasPending = true;
        if (!coord.workerActive) {
            coord.workerActive = true;
            startWorker = true;
        }
    }
    if (!startWorker) {
        return;
    }
    QThreadPool::globalInstance()->start([] {
        AsyncSaveCoordinator& c = saveCoordinator();
        for (;;) {
            std::filesystem::path path;
            library::UserSnapshot nextSnap;
            {
                const std::lock_guard lock(c.mutex);
                if (!c.hasPending) {
                    c.workerActive = false;
                    c.doneCv.notify_all();
                    return;
                }
                path = std::move(c.pendingPath);
                nextSnap = std::move(c.pendingSnap);
                c.hasPending = false;
            }
            writeSnapshotSync(path, nextSnap);
        }
    });
}

void flushPendingSaveSync() {
    AsyncSaveCoordinator& coord = saveCoordinator();
    if (coord.debounceTimer) {
        coord.debounceTimer->stop();
    }
    if (coord.dirty) {
        coord.dirty = false;
        const UserState& s = state();
        if (s.loaded) {
            enqueueAsyncSnapshotWrite(std::filesystem::path(dbStorageFile().toStdWString()),
                                      buildSnapshot(s));
        }
    }
    std::unique_lock lock(coord.mutex);
    coord.doneCv.wait(lock, [&] { return !coord.workerActive && !coord.hasPending; });
}

void saveState() {
    const UserState& s = state();
    const std::filesystem::path dbPath(dbStorageFile().toStdWString());
    QCoreApplication* app = QCoreApplication::instance();

    // Unit tests inspect user.db immediately after mutations; keep test paths synchronous.
    if (!s.testFilePath.isEmpty() || app == nullptr || QThread::currentThread() != app->thread()) {
        writeSnapshotSync(dbPath, buildSnapshot(s));
        return;
    }

    // Coalesce rapid mutations (e.g. track-switch recordPlay() during a 340 ms transition) and
    // run the full SQLite transaction strictly off the UI thread so switching tracks never hitches.
    AsyncSaveCoordinator& coord = saveCoordinator();
    coord.dirty = true;
    if (!coord.debounceTimer) {
        auto* timer = new QTimer(app);
        timer->setSingleShot(true);
        QObject::connect(timer, &QTimer::timeout, app, [] {
            AsyncSaveCoordinator& c = saveCoordinator();
            if (!c.dirty) {
                return;
            }
            c.dirty = false;
            const UserState& st = state();
            if (!st.loaded || !st.testFilePath.isEmpty()) {
                return;
            }
            enqueueAsyncSnapshotWrite(std::filesystem::path(dbStorageFile().toStdWString()),
                                      buildSnapshot(st));
        });
        coord.debounceTimer = timer;
    }
    if (!coord.quitHookConnected) {
        coord.quitHookConnected = true;
        QObject::connect(app, &QCoreApplication::aboutToQuit, app, [] { flushPendingSaveSync(); });
    }
    coord.debounceTimer->start(350);
}

bool isGenericRhythmFilename(const QString& lowerName) {
    static const QSet<QString> kGeneric{
        QStringLiteral("audio.mp3"),  QStringLiteral("audio.ogg"),   QStringLiteral("audio.wav"),
        QStringLiteral("audio.flac"), QStringLiteral("audio.m4a"),   QStringLiteral("song.mp3"),
        QStringLiteral("song.ogg"),   QStringLiteral("song.wav"),    QStringLiteral("music.mp3"),
        QStringLiteral("music.ogg"),  QStringLiteral("bgm.mp3"),     QStringLiteral("bgm.ogg"),
        QStringLiteral("track.mp3"),  QStringLiteral("preview.mp3"), QStringLiteral("sound.mp3"),
    };
    return kGeneric.contains(lowerName);
}

QString pathTailSegments(const QString& normKey, int segments) {
    const QStringList parts = normKey.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (parts.size() < segments || segments <= 0) {
        return {};
    }
    QStringList tail;
    tail.reserve(segments);
    for (int i = parts.size() - segments; i < parts.size(); ++i) {
        tail.append(parts.at(i));
    }
    return tail.join(QLatin1Char('/'));
}

bool isVirtualOrRemoteKey(const QString& key) {
    return key.startsWith(QLatin1String("online://"), Qt::CaseInsensitive) ||
           key.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) ||
           key.startsWith(QLatin1String("https://"), Qt::CaseInsensitive);
}

int relinkMovedTracksInState(UserState& s, const QStringList& livePaths) {
    s.knownLibraryKeys.clear();
    s.knownLibraryKeys.reserve(livePaths.size());
    s.hasKnownLibrary = !livePaths.isEmpty();

    if (livePaths.isEmpty()) {
        return 0;
    }

    // Build uniqueness-guarded tail indices (sentinel empty QString = ambiguous collision).
    QHash<QString, QString> byTail3;
    QHash<QString, QString> byTail2;
    QHash<QString, QString> byFileName;
    auto insertUnique = [](QHash<QString, QString>& map, const QString& suffix, const QString& target) {
        if (suffix.isEmpty()) {
            return;
        }
        const auto it = map.find(suffix);
        if (it == map.end()) {
            map.insert(suffix, target);
        } else if (*it != target) {
            *it = QString(); // ambiguous: never auto-relink
        }
    };

    for (const QString& raw : livePaths) {
        const QString key = normalizeKey(raw);
        if (key.isEmpty() || isVirtualOrRemoteKey(key)) {
            continue;
        }
        s.knownLibraryKeys.insert(key);
        insertUnique(byTail3, pathTailSegments(key, 3), key);
        insertUnique(byTail2, pathTailSegments(key, 2), key);
        const QString fname = pathTailSegments(key, 1);
        if (!isGenericRhythmFilename(fname)) {
            insertUnique(byFileName, fname, key);
        }
    }

    QSet<QString> candidateStale;
    auto collectKey = [&](const QString& k) {
        if (!k.isEmpty() && !isVirtualOrRemoteKey(k) && !s.knownLibraryKeys.contains(k)) {
            candidateStale.insert(k);
        }
    };
    for (const PlaylistRecord& pl : s.playlists) {
        for (const QString& k : pl.tracks) {
            collectKey(k);
        }
    }
    for (const QString& k : s.loved) {
        collectKey(k);
    }
    for (auto it = s.playCounts.constBegin(); it != s.playCounts.constEnd(); ++it) {
        collectKey(it.key());
    }
    for (auto it = s.lastPlayedMs.constBegin(); it != s.lastPlayedMs.constEnd(); ++it) {
        collectKey(it.key());
    }
    for (const PlayEventRecord& ev : s.playEvents) {
        collectKey(ev.trackKey);
    }
    for (auto it = s.lyricOffsetsMs.constBegin(); it != s.lyricOffsetsMs.constEnd(); ++it) {
        collectKey(it.key());
    }
    for (auto it = s.customLyrics.constBegin(); it != s.customLyrics.constEnd(); ++it) {
        collectKey(it.key());
    }
    for (auto it = s.trackPlayback.constBegin(); it != s.trackPlayback.constEnd(); ++it) {
        collectKey(it.key());
    }
    for (auto it = s.trackMedia.constBegin(); it != s.trackMedia.constEnd(); ++it) {
        collectKey(it.key());
    }
    for (auto it = s.trackRatings.constBegin(); it != s.trackRatings.constEnd(); ++it) {
        collectKey(it.key());
    }
    for (auto it = s.trackMetaOverrides.constBegin(); it != s.trackMetaOverrides.constEnd(); ++it) {
        collectKey(it.key());
    }
    for (auto it = s.trackTags.constBegin(); it != s.trackTags.constEnd(); ++it) {
        collectKey(it.key());
    }
    for (auto it = s.trackBookmarks.constBegin(); it != s.trackBookmarks.constEnd(); ++it) {
        collectKey(it.key());
    }
    for (auto it = s.trackKiai.constBegin(); it != s.trackKiai.constEnd(); ++it) {
        collectKey(it.key());
    }
    for (auto it = s.customArtwork.constBegin(); it != s.customArtwork.constEnd(); ++it) {
        collectKey(it.key());
    }

    QHash<QString, QString> remap;
    for (const QString& oldKey : candidateStale) {
        // Never relink a file that still exists at its original location on disk.
        if (QFileInfo::exists(oldKey)) {
            continue;
        }
        QString matched;
        if (const QString t3 = pathTailSegments(oldKey, 3); !t3.isEmpty()) {
            matched = byTail3.value(t3);
        }
        if (matched.isEmpty()) {
            if (const QString t2 = pathTailSegments(oldKey, 2); !t2.isEmpty()) {
                matched = byTail2.value(t2);
            }
        }
        if (matched.isEmpty()) {
            const QString fn = pathTailSegments(oldKey, 1);
            if (!fn.isEmpty() && !isGenericRhythmFilename(fn)) {
                matched = byFileName.value(fn);
            }
        }
        if (!matched.isEmpty() && matched != oldKey) {
            remap.insert(oldKey, matched);
        }
    }

    if (remap.isEmpty()) {
        return 0;
    }

    auto resolve = [&remap](const QString& k) -> QString {
        const auto it = remap.constFind(k);
        return it != remap.constEnd() ? *it : k;
    };

    for (PlaylistRecord& pl : s.playlists) {
        QStringList nextTracks;
        nextTracks.reserve(pl.tracks.size());
        QSet<QString> seen;
        for (const QString& k : pl.tracks) {
            const QString nk = resolve(k);
            if (!seen.contains(nk)) {
                seen.insert(nk);
                nextTracks.append(nk);
            }
        }
        pl.tracks = std::move(nextTracks);
    }

    QSet<QString> nextLoved;
    nextLoved.reserve(s.loved.size());
    for (const QString& k : s.loved) {
        nextLoved.insert(resolve(k));
    }
    s.loved = std::move(nextLoved);

    QHash<QString, int> nextCounts;
    for (auto it = s.playCounts.constBegin(); it != s.playCounts.constEnd(); ++it) {
        const QString nk = resolve(it.key());
        nextCounts[nk] = nextCounts.value(nk, 0) + it.value();
    }
    s.playCounts = std::move(nextCounts);

    QHash<QString, qint64> nextLast;
    for (auto it = s.lastPlayedMs.constBegin(); it != s.lastPlayedMs.constEnd(); ++it) {
        const QString nk = resolve(it.key());
        nextLast[nk] = std::max(nextLast.value(nk, 0), it.value());
    }
    s.lastPlayedMs = std::move(nextLast);

    for (PlayEventRecord& ev : s.playEvents) {
        ev.trackKey = resolve(ev.trackKey);
    }

    auto remapHashKeepTarget = [&resolve](auto& map) {
        using MapT = std::decay_t<decltype(map)>;
        MapT next;
        for (auto it = map.constBegin(); it != map.constEnd(); ++it) {
            const QString nk = resolve(it.key());
            if (!next.contains(nk) || it.key() == nk) {
                next.insert(nk, it.value());
            }
        }
        map = std::move(next);
    };
    remapHashKeepTarget(s.lyricOffsetsMs);
    remapHashKeepTarget(s.customLyrics);
    remapHashKeepTarget(s.trackPlayback);
    remapHashKeepTarget(s.trackMedia);
    remapHashKeepTarget(s.trackRatings);
    remapHashKeepTarget(s.trackMetaOverrides);
    remapHashKeepTarget(s.customArtwork);

    QHash<QString, QStringList> nextTags;
    for (auto it = s.trackTags.constBegin(); it != s.trackTags.constEnd(); ++it) {
        const QString nk = resolve(it.key());
        QStringList& dst = nextTags[nk];
        for (const QString& tag : it.value()) {
            if (!dst.contains(tag)) {
                dst.append(tag);
            }
        }
    }
    s.trackTags = std::move(nextTags);

    QHash<QString, std::vector<UserState::BookmarkRecord>> nextBm;
    for (auto it = s.trackBookmarks.constBegin(); it != s.trackBookmarks.constEnd(); ++it) {
        const QString nk = resolve(it.key());
        auto& dst = nextBm[nk];
        dst.insert(dst.end(), it.value().begin(), it.value().end());
    }
    s.trackBookmarks = std::move(nextBm);

    QHash<QString, std::vector<UserState::KiaiRecord>> nextKiai;
    for (auto it = s.trackKiai.constBegin(); it != s.trackKiai.constEnd(); ++it) {
        const QString nk = resolve(it.key());
        auto& dst = nextKiai[nk];
        dst.insert(dst.end(), it.value().begin(), it.value().end());
    }
    s.trackKiai = std::move(nextKiai);

    saveState();
    return static_cast<int>(remap.size());
}

PlaylistRecord* findPlaylist(const QString& id) {
    for (PlaylistRecord& pl : state().playlists) {
        if (pl.id == id) {
            return &pl;
        }
    }
    return nullptr;
}

} // namespace

UserLibrary::UserLibrary(QObject* parent)
    : QObject(parent) {
    UserState& s = state();
    s.activeInstance = this;
    if (s.loaded) {
        return;
    }
    if (!s.testFilePath.isEmpty()) {
        ensureLoaded();
        return;
    }
    if (s.asyncLoading) {
        return;
    }
    // Load SQLite user.db off the UI thread so cold startup never blocks Frame 1 on disk I/O.
    s.asyncLoading = true;
    const std::filesystem::path dbPath(dbStorageFile().toStdWString());
    const QPointer<UserLibrary> self(this);
    QThreadPool::globalInstance()->start([self, dbPath] {
        bool hasDbData = false;
        library::UserSnapshot snap;
        if (auto db = library::UserDatabase::open(dbPath)) {
            if (!db->isEmpty()) {
                if (auto loaded = db->load()) {
                    snap = std::move(*loaded);
                    hasDbData = true;
                }
            }
        }
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self,
            [self, hasDbData, snap = std::move(snap)]() mutable {
                if (!self) {
                    return;
                }
                UserState& st = state();
                st.asyncLoading = false;
                if (st.loaded) {
                    return;
                }
                if (hasDbData) {
                    applySnapshot(snap, st);
                    st.loaded = true;
                } else {
                    // Empty or missing user.db: fall back to ensureLoaded() for legacy user.json migration.
                    ensureLoaded();
                }
                if (!st.pendingRelinkPaths.isEmpty()) {
                    const QStringList pending = std::move(st.pendingRelinkPaths);
                    st.pendingRelinkPaths.clear();
                    (void)relinkMovedTracksInState(st, pending);
                }
                ++self->m_revision;
                emit self->lovedChanged();
                emit self->playlistsChanged();
                emit self->savedViewsChanged();
                emit self->playCountChanged();
                emit self->radioStationsChanged();
                emit self->podcastFeedsChanged();
                emit self->networkSourcesChanged();
                emit self->metadataOverridesChanged();
            },
            Qt::QueuedConnection);
    });
}

void UserLibrary::setFilePathForTests(const QString& path) {
    AsyncSaveCoordinator& coord = saveCoordinator();
    if (coord.debounceTimer) {
        coord.debounceTimer->stop();
    }
    coord.dirty = false;
    UserState& s = state();
    s.testFilePath = path;
    s.loaded = false;
    s.asyncLoading = false;
    s.knownLibraryKeys.clear();
    s.hasKnownLibrary = false;
    s.pendingRelinkPaths.clear();
    clearStateCollections(s);
}

int UserLibrary::syncWithLibraryPaths(const QStringList& livePaths) {
    UserState& s = state();
    if (s.asyncLoading && !s.loaded) {
        s.pendingRelinkPaths = livePaths;
        s.knownLibraryKeys.clear();
        s.knownLibraryKeys.reserve(livePaths.size());
        for (const QString& raw : livePaths) {
            const QString k = normalizeKey(raw);
            if (!k.isEmpty()) {
                s.knownLibraryKeys.insert(k);
            }
        }
        s.hasKnownLibrary = !livePaths.isEmpty();
        return 0;
    }
    ensureLoaded();
    const int relinked = relinkMovedTracksInState(s, livePaths);
    if (s.activeInstance) {
        ++s.activeInstance->m_revision;
        emit s.activeInstance->playlistsChanged();
        if (relinked > 0) {
            emit s.activeInstance->lovedChanged();
            emit s.activeInstance->playCountChanged();
            emit s.activeInstance->metadataOverridesChanged();
        }
    }
    return relinked;
}

int UserLibrary::pruneMissingPlaylistTracks(const QString& id) {
    ensureLoaded();
    UserState& s = state();
    PlaylistRecord* pl = findPlaylist(id);
    if (pl == nullptr) {
        return 0;
    }
    QStringList kept;
    kept.reserve(pl->tracks.size());
    int removed = 0;
    for (const QString& k : pl->tracks) {
        const bool isOnline = k.startsWith(QLatin1String("online://")) && s.onlineTracks.contains(k);
        const bool isPresent =
            isOnline || (s.hasKnownLibrary ? s.knownLibraryKeys.contains(k) : QFileInfo::exists(k));
        if (isPresent) {
            kept.append(k);
        } else {
            ++removed;
        }
    }
    if (removed > 0) {
        pl->tracks = std::move(kept);
        saveState();
        ++m_revision;
        emit playlistsChanged();
    }
    return removed;
}

int UserLibrary::trackLyricOffsetMs(const QString& path) {
    ensureLoaded();
    return state().lyricOffsetsMs.value(normalizeKey(path), 0);
}

void UserLibrary::setTrackLyricOffsetMs(const QString& path, int offsetMs) {
    ensureLoaded();
    const QString key = normalizeKey(path);
    if (key.isEmpty()) {
        return;
    }
    offsetMs = std::clamp(offsetMs, -300000, 300000);
    UserState& s = state();
    if (offsetMs == 0) {
        if (s.lyricOffsetsMs.remove(key) == 0) {
            return;
        }
    } else {
        if (s.lyricOffsetsMs.value(key, 0) == offsetMs) {
            return;
        }
        s.lyricOffsetsMs.insert(key, offsetMs);
    }
    saveState();
}

QString UserLibrary::trackCustomLyricPath(const QString& path) {
    ensureLoaded();
    return state().customLyrics.value(normalizeKey(path));
}

void UserLibrary::setTrackCustomLyricPath(const QString& path, const QString& lrcPath) {
    ensureLoaded();
    const QString key = normalizeKey(path);
    if (key.isEmpty()) {
        return;
    }
    const QString trimmed = lrcPath.trimmed();
    UserState& s = state();
    if (trimmed.isEmpty()) {
        if (s.customLyrics.remove(key) == 0) {
            return;
        }
    } else {
        if (s.customLyrics.value(key) == trimmed) {
            return;
        }
        s.customLyrics.insert(key, trimmed);
    }
    saveState();
}

QString UserLibrary::trackCustomArtworkPath(const QString& path) {
    ensureLoaded();
    const QString stored = state().customArtwork.value(normalizeKey(path));
    if (!stored.isEmpty() && !QFileInfo::exists(stored)) {
        return {};
    }
    return stored;
}

void UserLibrary::setTrackCustomArtworkPath(const QString& path, const QString& coverPath) {
    ensureLoaded();
    const QString key = normalizeKey(path);
    if (key.isEmpty()) {
        return;
    }
    const QString trimmed = coverPath.trimmed();
    UserState& s = state();
    if (trimmed.isEmpty()) {
        if (s.customArtwork.remove(key) == 0) {
            return;
        }
    } else {
        if (s.customArtwork.value(key) == trimmed) {
            return;
        }
        s.customArtwork.insert(key, trimmed);
    }
    saveState();
}

QVariantMap UserLibrary::artistInfoRecord(const QString& artistName) {
    ensureLoaded();
    const QString key = artistName.trimmed().toLower();
    if (key.isEmpty()) {
        return {};
    }
    const auto it = state().artistInfo.constFind(key);
    if (it == state().artistInfo.cend()) {
        return {};
    }
    const UserState::ArtistInfoData& rec = it.value();
    const QString validImg =
        (!rec.imagePath.isEmpty() && QFileInfo::exists(rec.imagePath)) ? rec.imagePath : QString();
    return QVariantMap{{QStringLiteral("hasInfo"), true},
                       {QStringLiteral("name"), rec.name},
                       {QStringLiteral("bio"), rec.bio},
                       {QStringLiteral("country"), rec.country},
                       {QStringLiteral("activeYears"), rec.activeYears},
                       {QStringLiteral("tags"), rec.tags},
                       {QStringLiteral("imagePath"), validImg},
                       {QStringLiteral("imageUrl"),
                        validImg.isEmpty() ? QString() : QUrl::fromLocalFile(validImg).toString()},
                       {QStringLiteral("source"), rec.source},
                       {QStringLiteral("sourceUrl"), rec.sourceUrl},
                       {QStringLiteral("updatedAtMs"), rec.updatedAtMs}};
}

void UserLibrary::setArtistInfoRecord(const QString& artistName, const QVariantMap& info) {
    ensureLoaded();
    const QString key = artistName.trimmed().toLower();
    if (key.isEmpty()) {
        return;
    }
    UserState& s = state();
    if (info.isEmpty()) {
        if (s.artistInfo.remove(key) == 0) {
            return;
        }
    } else {
        UserState::ArtistInfoData rec;
        rec.name = info.value(QStringLiteral("name")).toString().trimmed();
        if (rec.name.isEmpty()) {
            rec.name = artistName.trimmed();
        }
        rec.bio = info.value(QStringLiteral("bio")).toString().trimmed();
        rec.country = info.value(QStringLiteral("country")).toString().trimmed();
        rec.activeYears = info.value(QStringLiteral("activeYears")).toString().trimmed();
        rec.tags = info.value(QStringLiteral("tags")).toString().trimmed();
        rec.imagePath = info.value(QStringLiteral("imagePath")).toString().trimmed();
        rec.source = info.value(QStringLiteral("source")).toString().trimmed();
        rec.sourceUrl = info.value(QStringLiteral("sourceUrl")).toString().trimmed();
        rec.updatedAtMs = info.value(QStringLiteral("updatedAtMs")).toLongLong();
        if (rec.updatedAtMs <= 0) {
            rec.updatedAtMs = QDateTime::currentMSecsSinceEpoch();
        }
        s.artistInfo.insert(key, std::move(rec));
    }
    saveState();
}

bool UserLibrary::pathIsLoved(const QString& path) {
    ensureLoaded();
    const QString key = normalizeKey(path);
    return !key.isEmpty() && state().loved.contains(key);
}

int UserLibrary::trackPlayCount(const QString& path) {
    ensureLoaded();
    return state().playCounts.value(normalizeKey(path), 0);
}

QStringList UserLibrary::recentHistoryPaths() {
    ensureLoaded();
    const auto& played = state().lastPlayedMs;
    std::vector<std::pair<qint64, QString>> items;
    items.reserve(static_cast<std::size_t>(played.size()));
    for (auto it = played.begin(); it != played.end(); ++it) {
        if (it.value() > 0) {
            items.emplace_back(it.value(), it.key());
        }
    }
    std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    QStringList out;
    out.reserve(static_cast<qsizetype>(items.size()));
    for (const auto& [ts, key] : items) {
        out.append(key);
    }
    return out;
}

QStringList UserLibrary::playlistTracks(const QString& id) {
    ensureLoaded();
    const PlaylistRecord* pl = findPlaylist(id);
    return pl != nullptr ? pl->tracks : QStringList();
}

bool UserLibrary::playlistContainsTrack(const QString& id, const QString& path) const {
    if (state().asyncLoading && !state().loaded) {
        return false;
    }
    ensureLoaded();
    const QString key = normalizeKey(path);
    if (key.isEmpty()) {
        return false;
    }
    const PlaylistRecord* pl = findPlaylist(id);
    return pl != nullptr && pl->tracks.contains(key);
}

int UserLibrary::trackPlaylistCount(const QString& path) const {
    if (state().asyncLoading && !state().loaded) {
        return 0;
    }
    ensureLoaded();
    const QString key = normalizeKey(path);
    if (key.isEmpty()) {
        return 0;
    }
    int count = 0;
    for (const PlaylistRecord& pl : state().playlists) {
        if (pl.tracks.contains(key)) {
            ++count;
        }
    }
    return count;
}

int UserLibrary::lovedCount() const {
    if (state().asyncLoading && !state().loaded) {
        return 0;
    }
    ensureLoaded();
    return static_cast<int>(state().loved.size());
}

QVariantList UserLibrary::playlists() const {
    if (state().asyncLoading && !state().loaded) {
        return {};
    }
    ensureLoaded();
    const UserState& s = state();
    QVariantList out;
    out.reserve(static_cast<qsizetype>(s.playlists.size()));
    for (const PlaylistRecord& pl : s.playlists) {
        const int totalCount = static_cast<int>(pl.tracks.size());
        int visibleCount = totalCount;
        if (s.hasKnownLibrary) {
            visibleCount = 0;
            for (const QString& k : pl.tracks) {
                if (s.knownLibraryKeys.contains(k) ||
                    (k.startsWith(QLatin1String("online://")) && s.onlineTracks.contains(k))) {
                    ++visibleCount;
                }
            }
        }
        out.append(QVariantMap{{QStringLiteral("id"), pl.id},
                               {QStringLiteral("name"), pl.name},
                               {QStringLiteral("count"), visibleCount},
                               {QStringLiteral("totalCount"), totalCount},
                               {QStringLiteral("missingCount"), std::max(0, totalCount - visibleCount)}});
    }
    return out;
}

bool UserLibrary::isLoved(const QString& path) const {
    return pathIsLoved(path);
}

void UserLibrary::toggleLove(const QString& path) {
    ensureLoaded();
    const QString key = normalizeKey(path);
    if (key.isEmpty()) {
        return;
    }
    UserState& s = state();
    if (s.loved.contains(key)) {
        s.loved.remove(key);
    } else {
        s.loved.insert(key);
    }
    saveState();
    ++m_revision;
    emit lovedChanged();
}

void UserLibrary::recordPlay(const QString& path) {
    recordPlayAtForTests(path, QDateTime::currentMSecsSinceEpoch());
}

QString UserLibrary::makeOnlineTrackKey(const QVariantMap& track) {
    const QString pluginId = track.value(QStringLiteral("pluginId")).toString().trimmed();
    const QString trackId = track.value(QStringLiteral("id")).toString().trimmed();
    const QString title = track.value(QStringLiteral("title")).toString().trimmed();
    const QString artist = track.value(QStringLiteral("artist")).toString().trimmed();
    const QString url = track.value(QStringLiteral("url")).toString().trimmed();
    if (!pluginId.isEmpty() && !trackId.isEmpty()) {
        return normalizeKey(QStringLiteral("online://%1/%2").arg(pluginId, trackId));
    }
    if (!title.isEmpty()) {
        const QString src = !pluginId.isEmpty() ? pluginId : QStringLiteral("stream");
        return normalizeKey(QStringLiteral("online://%1/%2|%3").arg(src, title, artist));
    }
    if (!url.isEmpty()) {
        return normalizeKey(QStringLiteral("online://stream/%1").arg(url));
    }
    return {};
}

bool UserLibrary::hasOnlineTrackData(const QString& key) {
    ensureLoaded();
    return state().onlineTracks.contains(normalizeKey(key));
}

UserLibrary::OnlineTrackData UserLibrary::onlineTrackData(const QString& key) {
    ensureLoaded();
    return state().onlineTracks.value(normalizeKey(key));
}

QStringList UserLibrary::onlineTrackKeys() {
    ensureLoaded();
    return state().onlineTracks.keys();
}

QString UserLibrary::recordOnlinePlay(const QVariantMap& track) {
    const QString key = makeOnlineTrackKey(track);
    if (key.isEmpty()) {
        return {};
    }
    ensureLoaded();
    QVariantMap clean = track;
    // Strip transient signed CDN URLs / local stream cache paths so replaying from history re-resolves
    // cleanly.
    clean.remove(QStringLiteral("streamHeaders"));
    const QString localPath = clean.value(QStringLiteral("localPath")).toString();
    if (QDir::fromNativeSeparators(localPath).contains(QLatin1String("/cache/streams/"),
                                                       Qt::CaseInsensitive)) {
        clean.remove(QStringLiteral("localPath"));
    }
    OnlineTrackData rec;
    rec.key = key;
    rec.pluginId = clean.value(QStringLiteral("pluginId")).toString().trimmed();
    rec.trackId = clean.value(QStringLiteral("id")).toString().trimmed();
    rec.title = clean.value(QStringLiteral("title")).toString().trimmed();
    rec.artist = clean.value(QStringLiteral("artist")).toString().trimmed();
    rec.album = clean.value(QStringLiteral("album")).toString().trimmed();
    rec.coverUrl = clean.value(QStringLiteral("coverUrl")).toString().trimmed();
    rec.source = clean.value(QStringLiteral("source")).toString().trimmed();
    rec.duration = std::max(0.0, clean.value(QStringLiteral("duration"), 0.0).toDouble());
    rec.metaJson =
        QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(clean)).toJson(QJsonDocument::Compact));

    UserState& s = state();
    // Preserve richer existing fields if the new call omitted cover/album/duration.
    if (s.onlineTracks.contains(key)) {
        const OnlineTrackData prev = s.onlineTracks.value(key);
        if (rec.title.isEmpty()) {
            rec.title = prev.title;
        }
        if (rec.artist.isEmpty()) {
            rec.artist = prev.artist;
        }
        if (rec.album.isEmpty()) {
            rec.album = prev.album;
        }
        if (rec.coverUrl.isEmpty()) {
            rec.coverUrl = prev.coverUrl;
        }
        if (rec.source.isEmpty()) {
            rec.source = prev.source;
        }
        if (rec.duration <= 0.0) {
            rec.duration = prev.duration;
        }
    }
    s.onlineTracks.insert(key, std::move(rec));
    recordPlayAtForTests(key, QDateTime::currentMSecsSinceEpoch());
    return key;
}

QVariantMap UserLibrary::onlineTrackMeta(const QString& key) const {
    ensureLoaded();
    const QString norm = normalizeKey(key);
    const auto it = state().onlineTracks.constFind(norm);
    if (it == state().onlineTracks.constEnd()) {
        return {};
    }
    const OnlineTrackData& rec = it.value();
    QVariantMap out;
    if (!rec.metaJson.isEmpty()) {
        const QJsonDocument doc = QJsonDocument::fromJson(rec.metaJson.toUtf8());
        if (doc.isObject()) {
            out = doc.object().toVariantMap();
        }
    }
    if (!rec.pluginId.isEmpty()) {
        out.insert(QStringLiteral("pluginId"), rec.pluginId);
    }
    if (!rec.trackId.isEmpty()) {
        out.insert(QStringLiteral("id"), rec.trackId);
    }
    if (!rec.title.isEmpty()) {
        out.insert(QStringLiteral("title"), rec.title);
    }
    if (!rec.artist.isEmpty()) {
        out.insert(QStringLiteral("artist"), rec.artist);
    }
    if (!rec.album.isEmpty()) {
        out.insert(QStringLiteral("album"), rec.album);
    }
    if (!rec.coverUrl.isEmpty()) {
        out.insert(QStringLiteral("coverUrl"), rec.coverUrl);
    }
    if (!rec.source.isEmpty()) {
        out.insert(QStringLiteral("source"), rec.source);
    }
    if (rec.duration > 0.0) {
        out.insert(QStringLiteral("duration"), rec.duration);
    }
    return out;
}

void UserLibrary::recordPlayAtForTests(const QString& path, qint64 playedAtMs) {
    ensureLoaded();
    const QString key = normalizeKey(path);
    if (key.isEmpty()) {
        return;
    }
    UserState& s = state();
    s.playCounts[key] = s.playCounts.value(key, 0) + 1;
    s.lastPlayedMs[key] = std::max(s.lastPlayedMs.value(key, 0), playedAtMs);
    if (playedAtMs > 0) {
        s.playEvents.push_back({key, playedAtMs});
        constexpr std::size_t kMaxInMemoryEvents = 10000;
        if (s.playEvents.size() > kMaxInMemoryEvents) {
            s.playEvents.erase(s.playEvents.begin(),
                               s.playEvents.begin() +
                                   static_cast<std::ptrdiff_t>(s.playEvents.size() - kMaxInMemoryEvents));
        }
    }
    saveState();
    emit playCountChanged();
}

int UserLibrary::playCount(const QString& path) const {
    ensureLoaded();
    return state().playCounts.value(normalizeKey(path), 0);
}

int UserLibrary::lyricOffsetMs(const QString& path) const {
    return trackLyricOffsetMs(path);
}

void UserLibrary::setLyricOffsetMs(const QString& path, int offsetMs) {
    setTrackLyricOffsetMs(path, offsetMs);
}

QString UserLibrary::customLyricPath(const QString& path) const {
    return trackCustomLyricPath(path);
}

void UserLibrary::setCustomLyricPath(const QString& path, const QString& lrcPath) {
    setTrackCustomLyricPath(path, lrcPath);
}

QString UserLibrary::customArtworkPath(const QString& path) const {
    return trackCustomArtworkPath(path);
}

void UserLibrary::setCustomArtworkPath(const QString& path, const QString& coverPath) {
    setTrackCustomArtworkPath(path, coverPath);
    ++m_revision;
    emit lovedChanged();
    emit metadataOverridesChanged();
}

void UserLibrary::clearCustomArtwork(const QString& path) {
    setTrackCustomArtworkPath(path, {});
    ++m_revision;
    emit lovedChanged();
    emit metadataOverridesChanged();
}

QVariantMap UserLibrary::artistInfo(const QString& artistName) const {
    return artistInfoRecord(artistName);
}

void UserLibrary::setArtistInfo(const QString& artistName, const QVariantMap& info) {
    setArtistInfoRecord(artistName, info);
    ++m_revision;
    emit lovedChanged();
    emit metadataOverridesChanged();
}

void UserLibrary::clearArtistInfo(const QString& artistName) {
    setArtistInfoRecord(artistName, {});
    ++m_revision;
    emit lovedChanged();
    emit metadataOverridesChanged();
}

QString UserLibrary::createPlaylist(const QString& name, const QStringList& initialTracks) {
    ensureLoaded();
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }
    PlaylistRecord pl;
    pl.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    pl.name = trimmed;
    for (const QString& track : initialTracks) {
        const QString key = normalizeKey(track);
        if (!key.isEmpty() && !pl.tracks.contains(key)) {
            pl.tracks.append(key);
        }
    }
    const QString id = pl.id;
    state().playlists.push_back(std::move(pl));
    saveState();
    emit playlistsChanged();
    return id;
}

void UserLibrary::renamePlaylist(const QString& id, const QString& name) {
    ensureLoaded();
    const QString trimmed = name.trimmed();
    PlaylistRecord* pl = findPlaylist(id);
    if (pl == nullptr || trimmed.isEmpty() || pl->name == trimmed) {
        return;
    }
    pl->name = trimmed;
    saveState();
    emit playlistsChanged();
}

void UserLibrary::deletePlaylist(const QString& id) {
    ensureLoaded();
    auto& list = state().playlists;
    const auto it =
        std::remove_if(list.begin(), list.end(), [&](const PlaylistRecord& pl) { return pl.id == id; });
    if (it == list.end()) {
        return;
    }
    list.erase(it, list.end());
    saveState();
    emit playlistsChanged();
}

void UserLibrary::addTrackToPlaylist(const QString& id, const QString& path) {
    ensureLoaded();
    PlaylistRecord* pl = findPlaylist(id);
    const QString key = normalizeKey(path);
    if (pl == nullptr || key.isEmpty() || pl->tracks.contains(key)) {
        return;
    }
    pl->tracks.append(key);
    saveState();
    emit playlistsChanged();
}

int UserLibrary::addTracksToPlaylist(const QString& id, const QStringList& paths) {
    ensureLoaded();
    PlaylistRecord* pl = findPlaylist(id);
    if (pl == nullptr || paths.isEmpty()) {
        return 0;
    }
    QSet<QString> existing(pl->tracks.cbegin(), pl->tracks.cend());
    int added = 0;
    for (const QString& raw : paths) {
        const QString key = normalizeKey(raw);
        if (key.isEmpty() || existing.contains(key)) {
            continue;
        }
        existing.insert(key);
        pl->tracks.append(key);
        ++added;
    }
    if (added > 0) {
        saveState();
        emit playlistsChanged();
    }
    return added;
}

bool UserLibrary::reversePlaylist(const QString& id) {
    ensureLoaded();
    PlaylistRecord* pl = findPlaylist(id);
    if (pl == nullptr || pl->tracks.size() <= 1) {
        return false;
    }
    std::reverse(pl->tracks.begin(), pl->tracks.end());
    saveState();
    emit playlistsChanged();
    return true;
}

bool UserLibrary::shufflePlaylist(const QString& id, quint64 seed) {
    ensureLoaded();
    PlaylistRecord* pl = findPlaylist(id);
    if (pl == nullptr || pl->tracks.size() <= 1) {
        return false;
    }
    std::mt19937_64 rng(seed != 0 ? seed : QRandomGenerator::global()->generate64());
    for (qsizetype i = pl->tracks.size() - 1; i > 0; --i) {
        std::uniform_int_distribution<qsizetype> dist(0, i);
        pl->tracks.swapItemsAt(i, dist(rng));
    }
    saveState();
    emit playlistsChanged();
    return true;
}

QString UserLibrary::duplicatePlaylist(const QString& id, const QString& copySuffix) {
    ensureLoaded();
    const PlaylistRecord* src = findPlaylist(id);
    if (src == nullptr) {
        return {};
    }
    const QString suffix = copySuffix.trimmed().isEmpty() ? tr("Copy") : copySuffix.trimmed();
    const QString baseName = src->name + QStringLiteral(" (") + suffix + QStringLiteral(")");
    return createPlaylist(baseName, src->tracks);
}

void UserLibrary::removeTrackFromPlaylist(const QString& id, const QString& path) {
    ensureLoaded();
    PlaylistRecord* pl = findPlaylist(id);
    const QString key = normalizeKey(path);
    if (pl == nullptr || pl->tracks.removeAll(key) == 0) {
        return;
    }
    saveState();
    emit playlistsChanged();
}

void UserLibrary::moveTrackInPlaylist(const QString& id, const QString& path, int delta) {
    ensureLoaded();
    if (delta == 0) {
        return;
    }
    PlaylistRecord* pl = findPlaylist(id);
    const QString key = normalizeKey(path);
    if (pl == nullptr || key.isEmpty()) {
        return;
    }
    const qsizetype from = pl->tracks.indexOf(key);
    if (from < 0) {
        return;
    }
    const qsizetype to = std::clamp<qsizetype>(from + delta, 0, pl->tracks.size() - 1);
    if (to == from) {
        return;
    }
    pl->tracks.move(from, to);
    saveState();
    emit playlistsChanged();
}

int UserLibrary::deduplicatePlaylist(const QString& id, const QVariantList& trackMetadata) {
    ensureLoaded();
    PlaylistRecord* pl = findPlaylist(id);
    if (pl == nullptr || pl->tracks.size() <= 1) {
        return 0;
    }

    auto isLosslessPath = [](const QString& p) {
        const QString ext = QFileInfo(p).suffix().toLower();
        return ext == QLatin1String("flac") || ext == QLatin1String("wav") || ext == QLatin1String("alac") ||
               ext == QLatin1String("ape") || ext == QLatin1String("wv") || ext == QLatin1String("aiff") ||
               ext == QLatin1String("aif") || ext == QLatin1String("dsf") || ext == QLatin1String("dff");
    };

    struct TrackMeta {
        QString titleKey;
        QString artistKey;
        QString audioHash;
        double duration = 0.0;
        qint64 fileSize = 0;
        bool lossless = false;
    };

    QHash<QString, TrackMeta> metaByKey;
    metaByKey.reserve(trackMetadata.size());
    for (const QVariant& item : trackMetadata) {
        const QVariantMap m = item.toMap();
        const QString key = normalizeKey(m.value(QStringLiteral("path")).toString());
        if (key.isEmpty()) {
            continue;
        }
        TrackMeta tm;
        tm.titleKey = m.value(QStringLiteral("title")).toString().trimmed().toLower();
        tm.artistKey = m.value(QStringLiteral("artist")).toString().trimmed().toLower();
        tm.audioHash = m.value(QStringLiteral("audioHash")).toString().trimmed().toLower();
        tm.duration = m.value(QStringLiteral("duration")).toDouble();
        tm.fileSize = m.value(QStringLiteral("fileSize")).toLongLong();
        tm.lossless = isLosslessPath(key);
        metaByKey.insert(key, std::move(tm));
    }

    auto isHigherQuality = [&](const QString& candidateKey, const QString& currentKey) {
        const TrackMeta cand = metaByKey.value(candidateKey);
        const TrackMeta curr = metaByKey.value(currentKey);
        const bool candLossless = cand.lossless || isLosslessPath(candidateKey);
        const bool currLossless = curr.lossless || isLosslessPath(currentKey);
        if (candLossless != currLossless) {
            return candLossless;
        }
        if (cand.fileSize != curr.fileSize) {
            return cand.fileSize > curr.fileSize;
        }
        return false;
    };

    QStringList kept;
    kept.reserve(pl->tracks.size());
    QSet<QString> seenPaths;
    QHash<QString, qsizetype> indexByHash;
    QHash<QString, std::vector<qsizetype>> indicesBySongKey;

    int removed = 0;
    for (const QString& rawKey : pl->tracks) {
        const QString key = normalizeKey(rawKey);
        if (key.isEmpty() || seenPaths.contains(key)) {
            ++removed;
            continue;
        }

        const auto metaIt = metaByKey.constFind(key);
        qsizetype matchSlot = -1;
        if (metaIt != metaByKey.constEnd()) {
            const TrackMeta& tm = metaIt.value();
            if (!tm.audioHash.isEmpty()) {
                const auto hashIt = indexByHash.constFind(tm.audioHash);
                if (hashIt != indexByHash.constEnd()) {
                    matchSlot = hashIt.value();
                }
            }
            if (matchSlot < 0 && !tm.titleKey.isEmpty() && !tm.artistKey.isEmpty()) {
                const QString songKey = tm.titleKey + QChar(u'\x1f') + tm.artistKey;
                const auto songIt = indicesBySongKey.constFind(songKey);
                if (songIt != indicesBySongKey.constEnd()) {
                    for (qsizetype idx : songIt.value()) {
                        const TrackMeta& existing = metaByKey.value(kept[idx]);
                        if (tm.duration <= 0.0 || existing.duration <= 0.0 ||
                            std::abs(tm.duration - existing.duration) <= 3.0) {
                            matchSlot = idx;
                            break;
                        }
                    }
                }
            }
        }

        if (matchSlot >= 0) {
            if (isHigherQuality(key, kept[matchSlot])) {
                seenPaths.remove(kept[matchSlot]);
                kept[matchSlot] = key;
                seenPaths.insert(key);
            }
            ++removed;
            continue;
        }

        const qsizetype slot = kept.size();
        kept.append(key);
        seenPaths.insert(key);
        if (metaIt != metaByKey.constEnd()) {
            const TrackMeta& tm = metaIt.value();
            if (!tm.audioHash.isEmpty()) {
                indexByHash.insert(tm.audioHash, slot);
            }
            if (!tm.titleKey.isEmpty() && !tm.artistKey.isEmpty()) {
                const QString songKey = tm.titleKey + QChar(u'\x1f') + tm.artistKey;
                indicesBySongKey[songKey].push_back(slot);
            }
        }
    }

    if (removed == 0) {
        return 0;
    }
    pl->tracks = std::move(kept);
    saveState();
    emit playlistsChanged();
    return removed;
}

bool UserLibrary::reorderPlaylist(const QString& id, const QStringList& orderedPaths) {
    ensureLoaded();
    PlaylistRecord* pl = findPlaylist(id);
    if (pl == nullptr || pl->tracks.size() <= 1 || orderedPaths.isEmpty()) {
        return false;
    }

    QSet<QString> existing;
    existing.reserve(pl->tracks.size());
    for (const QString& key : pl->tracks) {
        existing.insert(key);
    }

    QStringList reordered;
    reordered.reserve(pl->tracks.size());
    QSet<QString> placed;
    placed.reserve(pl->tracks.size());

    for (const QString& raw : orderedPaths) {
        const QString key = normalizeKey(raw);
        if (!key.isEmpty() && existing.contains(key) && !placed.contains(key)) {
            reordered.append(key);
            placed.insert(key);
        }
    }
    // Append any remaining tracks not covered by `orderedPaths` in their original order.
    for (const QString& key : pl->tracks) {
        if (!placed.contains(key)) {
            reordered.append(key);
            placed.insert(key);
        }
    }

    if (reordered == pl->tracks) {
        return false;
    }
    pl->tracks = std::move(reordered);
    saveState();
    emit playlistsChanged();
    return true;
}

QVariantMap UserLibrary::importPlaylistM3u8(const QUrl& fileUrl) {
    const QString localPath = fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString();
    if (localPath.isEmpty()) {
        return {};
    }
    QFile file(localPath);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    const QByteArray raw = file.readAll();
    const QFileInfo info(localPath);
    const std::filesystem::path baseDir(info.absolutePath().toStdWString());
    const auto entries =
        library::parseM3u(std::string_view(raw.constData(), static_cast<std::size_t>(raw.size())), baseDir);
    if (entries.empty()) {
        return {};
    }
    QStringList tracks;
    tracks.reserve(static_cast<qsizetype>(entries.size()));
    for (const library::M3uEntry& e : entries) {
        const QString p = QString::fromStdWString(e.path.wstring());
        if (!p.isEmpty()) {
            tracks.append(p);
        }
    }
    if (tracks.isEmpty()) {
        return {};
    }
    const QString name = info.completeBaseName().trimmed().isEmpty() ? QStringLiteral("Imported Playlist")
                                                                     : info.completeBaseName().trimmed();
    const QString id = createPlaylist(name, tracks);
    if (id.isEmpty()) {
        return {};
    }
    emit playlistImported(id, name);
    return {
        {QStringLiteral("id"), id},
        {QStringLiteral("name"), name},
        {QStringLiteral("count"), tracks.size()},
    };
}

QVariantMap UserLibrary::importThirdPartyLibrary(const QUrl& fileUrl) {
    ensureLoaded();
    const QString localPath = fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString();
    if (localPath.isEmpty()) {
        return {{QStringLiteral("ok"), false},
                {QStringLiteral("error"), QStringLiteral("Invalid file path.")}};
    }
    QFile file(localPath);
    if (!file.open(QIODevice::ReadOnly)) {
        return {{QStringLiteral("ok"), false},
                {QStringLiteral("error"), QStringLiteral("Cannot open file.")}};
    }
    const QByteArray raw = file.readAll();
    const std::filesystem::path sourcePath(localPath.toStdWString());
    const library::ThirdPartyImportResult parsed = library::parseThirdPartyImport(
        std::string_view(raw.constData(), static_cast<std::size_t>(raw.size())), sourcePath);
    if (parsed.format.empty() || (parsed.tracks.empty() && parsed.playlists.empty())) {
        return {{QStringLiteral("ok"), false},
                {QStringLiteral("error"), QStringLiteral("No playlists or track ratings found in file.")}};
    }

    UserState& s = state();
    int tracksRated = 0;
    int tracksLoved = 0;
    int playCountsMerged = 0;
    int playlistsImported = 0;
    bool changedLoved = false;
    bool changedPlays = false;
    bool changedPlaylists = false;

    for (const library::ImportedTrackMeta& tm : parsed.tracks) {
        const QString key = normalizeKey(QString::fromStdWString(tm.path.wstring()));
        if (key.isEmpty()) {
            continue;
        }
        if (tm.loved && !s.loved.contains(key)) {
            s.loved.insert(key);
            ++tracksLoved;
            changedLoved = true;
        }
        if (tm.rating >= 1 && tm.rating <= 5 && s.trackRatings.value(key, 0) == 0) {
            s.trackRatings.insert(key, tm.rating);
            ++tracksRated;
            changedLoved = true;
        }
        if (tm.playCount > 0 && tm.playCount > s.playCounts.value(key, 0)) {
            s.playCounts.insert(key, tm.playCount);
            ++playCountsMerged;
            changedPlays = true;
        }
    }

    QString lastImportedId;
    QString lastImportedName;
    for (const library::ImportedPlaylist& pl : parsed.playlists) {
        const QString name = fromUtf8(pl.name).trimmed();
        if (name.isEmpty() || pl.tracks.empty()) {
            continue;
        }
        PlaylistRecord rec;
        rec.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        rec.name = name;
        rec.tracks.reserve(static_cast<qsizetype>(pl.tracks.size()));
        for (const std::filesystem::path& p : pl.tracks) {
            const QString key = normalizeKey(QString::fromStdWString(p.wstring()));
            if (!key.isEmpty() && !rec.tracks.contains(key)) {
                rec.tracks.append(key);
            }
        }
        if (rec.tracks.isEmpty()) {
            continue;
        }
        lastImportedId = rec.id;
        lastImportedName = rec.name;
        s.playlists.push_back(std::move(rec));
        ++playlistsImported;
        changedPlaylists = true;
    }

    if (changedLoved || changedPlays || changedPlaylists) {
        saveState();
        ++m_revision;
    }
    if (changedLoved) {
        emit lovedChanged();
    }
    if (changedPlays) {
        emit playCountChanged();
    }
    if (changedPlaylists) {
        emit playlistsChanged();
        if (playlistsImported == 1 && !lastImportedId.isEmpty()) {
            emit playlistImported(lastImportedId, lastImportedName);
        }
    }

    return {
        {QStringLiteral("ok"), true},
        {QStringLiteral("format"), fromUtf8(parsed.format)},
        {QStringLiteral("playlistsImported"), playlistsImported},
        {QStringLiteral("tracksRated"), tracksRated},
        {QStringLiteral("tracksLoved"), tracksLoved},
        {QStringLiteral("playCountsMerged"), playCountsMerged},
    };
}

bool UserLibrary::exportPlaylistM3u8(const QString& id, const QUrl& fileUrl,
                                     const QVariantList& trackMetadata) {
    ensureLoaded();
    const PlaylistRecord* pl = findPlaylist(id);
    const QString localPath = fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString();
    if (pl == nullptr || localPath.isEmpty()) {
        return false;
    }

    QHash<QString, QVariantMap> metaByKey;
    metaByKey.reserve(trackMetadata.size());
    for (const QVariant& item : trackMetadata) {
        const QVariantMap map = item.toMap();
        const QString key = normalizeKey(map.value(QStringLiteral("path")).toString());
        if (!key.isEmpty()) {
            metaByKey.insert(key, map);
        }
    }

    std::vector<library::M3uEntry> entries;
    entries.reserve(static_cast<std::size_t>(pl->tracks.size()));
    for (const QString& key : pl->tracks) {
        library::M3uEntry entry;
        const auto it = metaByKey.constFind(key);
        if (it != metaByKey.constEnd()) {
            const QVariantMap& m = it.value();
            entry.path = std::filesystem::path(m.value(QStringLiteral("path")).toString().toStdWString());
            entry.title = toUtf8(m.value(QStringLiteral("title")).toString());
            entry.artist = toUtf8(m.value(QStringLiteral("artist")).toString());
            entry.durationSeconds = m.value(QStringLiteral("duration")).toDouble();
        } else {
            entry.path = std::filesystem::path(key.toStdWString());
        }
        entries.push_back(std::move(entry));
    }

    const std::string payload = library::serializeM3u8(entries);
    QSaveFile out(localPath);
    if (!out.open(QIODevice::WriteOnly)) {
        return false;
    }
    if (out.write(payload.data(), static_cast<qint64>(payload.size())) !=
        static_cast<qint64>(payload.size())) {
        out.cancelWriting();
        return false;
    }
    return out.commit();
}

bool UserLibrary::exportPlaylistXspf(const QString& id, const QUrl& fileUrl,
                                     const QVariantList& trackMetadata) {
    ensureLoaded();
    const PlaylistRecord* pl = findPlaylist(id);
    const QString localPath = fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString();
    if (pl == nullptr || localPath.isEmpty()) {
        return false;
    }

    QHash<QString, QVariantMap> metaByKey;
    metaByKey.reserve(trackMetadata.size());
    for (const QVariant& item : trackMetadata) {
        const QVariantMap map = item.toMap();
        const QString key = normalizeKey(map.value(QStringLiteral("path")).toString());
        if (!key.isEmpty()) {
            metaByKey.insert(key, map);
        }
    }

    std::vector<library::M3uEntry> entries;
    entries.reserve(static_cast<std::size_t>(pl->tracks.size()));
    for (const QString& key : pl->tracks) {
        library::M3uEntry entry;
        const auto it = metaByKey.constFind(key);
        if (it != metaByKey.constEnd()) {
            const QVariantMap& m = it.value();
            entry.path = std::filesystem::path(m.value(QStringLiteral("path")).toString().toStdWString());
            entry.title = toUtf8(m.value(QStringLiteral("title")).toString());
            entry.artist = toUtf8(m.value(QStringLiteral("artist")).toString());
            entry.durationSeconds = m.value(QStringLiteral("duration")).toDouble();
        } else {
            entry.path = std::filesystem::path(key.toStdWString());
        }
        entries.push_back(std::move(entry));
    }

    const std::string payload = library::serializeXspf(toUtf8(pl->name), entries);
    QSaveFile out(localPath);
    if (!out.open(QIODevice::WriteOnly)) {
        return false;
    }
    if (out.write(payload.data(), static_cast<qint64>(payload.size())) !=
        static_cast<qint64>(payload.size())) {
        out.cancelWriting();
        return false;
    }
    return out.commit();
}

void UserLibrary::copyTracklistMarkdown(const QString& title, const QVariantList& trackMetadata) const {
    std::vector<library::M3uEntry> entries;
    entries.reserve(static_cast<std::size_t>(trackMetadata.size()));
    for (const QVariant& item : trackMetadata) {
        const QVariantMap m = item.toMap();
        library::M3uEntry entry;
        entry.path = std::filesystem::path(m.value(QStringLiteral("path")).toString().toStdWString());
        entry.title = toUtf8(m.value(QStringLiteral("title")).toString());
        entry.artist = toUtf8(m.value(QStringLiteral("artist")).toString());
        entry.durationSeconds = m.value(QStringLiteral("duration")).toDouble();
        entries.push_back(std::move(entry));
    }
    const std::string md = library::formatTracklistMarkdown(toUtf8(title), entries);
    if (auto* clipboard = QGuiApplication::clipboard()) {
        clipboard->setText(fromUtf8(md));
    }
}

QVariantList UserLibrary::savedViews() const {
    if (state().asyncLoading && !state().loaded) {
        return {};
    }
    ensureLoaded();
    QVariantList list;
    const auto& views = state().savedViews;
    list.reserve(static_cast<qsizetype>(views.size()));
    for (const SavedViewRecord& v : views) {
        list.append(QVariantMap{{QStringLiteral("id"), v.id},
                                {QStringLiteral("name"), v.name},
                                {QStringLiteral("filter"), v.filter},
                                {QStringLiteral("quickFilter"), v.quickFilter},
                                {QStringLiteral("sortBy"), v.sortBy},
                                {QStringLiteral("sortDescending"), v.sortDescending}});
    }
    return list;
}

QString UserLibrary::saveSmartView(const QString& name, const QString& filter, const QString& quickFilter,
                                   const QString& sortBy, bool sortDescending) {
    ensureLoaded();
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }
    SavedViewRecord rec;
    rec.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    rec.name = trimmed;
    rec.filter = filter.trimmed();
    rec.quickFilter = quickFilter.trimmed();
    rec.sortBy = sortBy.isEmpty() ? QStringLiteral("title") : sortBy;
    rec.sortDescending = sortDescending;
    const QString id = rec.id;
    state().savedViews.push_back(std::move(rec));
    saveState();
    emit savedViewsChanged();
    return id;
}

void UserLibrary::deleteSmartView(const QString& id) {
    ensureLoaded();
    auto& views = state().savedViews;
    const auto oldSize = views.size();
    std::erase_if(views, [&](const SavedViewRecord& v) { return v.id == id; });
    if (views.size() != oldSize) {
        saveState();
        emit savedViewsChanged();
    }
}

QVariantList UserLibrary::radioStations() const {
    if (state().asyncLoading && !state().loaded) {
        return {};
    }
    ensureLoaded();
    QVariantList list;
    const auto& stations = state().radioStations;
    list.reserve(static_cast<qsizetype>(stations.size()));
    for (const RadioStationRecord& st : stations) {
        list.append(QVariantMap{{QStringLiteral("id"), st.id},
                                {QStringLiteral("name"), st.name},
                                {QStringLiteral("url"), st.url},
                                {QStringLiteral("genre"), st.genre}});
    }
    return list;
}

QString UserLibrary::addRadioStation(const QString& name, const QString& url, const QString& genre) {
    ensureLoaded();
    const QString cleanedUrl = url.trimmed();
    if (!cleanedUrl.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) &&
        !cleanedUrl.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
        return {};
    }
    const QString cleanedName = name.trimmed().isEmpty() ? cleanedUrl : name.trimmed();
    RadioStationRecord rec;
    rec.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    rec.name = cleanedName;
    rec.url = cleanedUrl;
    rec.genre = genre.trimmed();
    const QString id = rec.id;
    state().radioStations.push_back(std::move(rec));
    saveState();
    emit radioStationsChanged();
    return id;
}

void UserLibrary::removeRadioStation(const QString& id) {
    ensureLoaded();
    auto& stations = state().radioStations;
    const auto oldSize = stations.size();
    std::erase_if(stations, [&](const RadioStationRecord& st) { return st.id == id; });
    if (stations.size() != oldSize) {
        saveState();
        emit radioStationsChanged();
    }
}

QVariantList UserLibrary::podcastFeeds() const {
    if (state().asyncLoading && !state().loaded) {
        return {};
    }
    ensureLoaded();
    QVariantList list;
    const auto& feeds = state().podcastFeeds;
    list.reserve(static_cast<qsizetype>(feeds.size()));
    for (const PodcastFeedRecord& feed : feeds) {
        list.append(QVariantMap{{QStringLiteral("id"), feed.id},
                                {QStringLiteral("title"), feed.title},
                                {QStringLiteral("url"), feed.url},
                                {QStringLiteral("author"), feed.author}});
    }
    return list;
}

QString UserLibrary::addPodcastFeed(const QString& title, const QString& url, const QString& author) {
    ensureLoaded();
    const QString cleanedUrl = url.trimmed();
    if (!cleanedUrl.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) &&
        !cleanedUrl.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
        return {};
    }
    auto& feeds = state().podcastFeeds;
    for (PodcastFeedRecord& existing : feeds) {
        if (existing.url == cleanedUrl) {
            if (!title.trimmed().isEmpty()) {
                existing.title = title.trimmed();
            }
            if (!author.trimmed().isEmpty()) {
                existing.author = author.trimmed();
            }
            saveState();
            emit podcastFeedsChanged();
            return existing.id;
        }
    }
    PodcastFeedRecord rec;
    rec.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    rec.title = title.trimmed().isEmpty() ? cleanedUrl : title.trimmed();
    rec.url = cleanedUrl;
    rec.author = author.trimmed();
    const QString id = rec.id;
    feeds.push_back(std::move(rec));
    saveState();
    emit podcastFeedsChanged();
    return id;
}

void UserLibrary::removePodcastFeed(const QString& id) {
    ensureLoaded();
    auto& feeds = state().podcastFeeds;
    const auto oldSize = feeds.size();
    std::erase_if(feeds, [&](const PodcastFeedRecord& feed) { return feed.id == id; });
    if (feeds.size() != oldSize) {
        saveState();
        emit podcastFeedsChanged();
    }
}

QVariantList UserLibrary::networkSources() const {
    if (state().asyncLoading && !state().loaded) {
        return {};
    }
    ensureLoaded();
    QVariantList list;
    const auto& sources = state().networkSources;
    list.reserve(static_cast<qsizetype>(sources.size()));
    for (const NetworkSourceRecord& src : sources) {
        list.append(QVariantMap{{QStringLiteral("id"), src.id},
                                {QStringLiteral("name"), src.name},
                                {QStringLiteral("kind"), src.kind},
                                {QStringLiteral("url"), src.url},
                                {QStringLiteral("username"), src.username},
                                {QStringLiteral("secret"), src.secret}});
    }
    return list;
}

QString UserLibrary::addNetworkSource(const QString& name, const QString& kind, const QString& url,
                                      const QString& username, const QString& secret) {
    ensureLoaded();
    QString cleanedUrl = url.trimmed();
    while (cleanedUrl.endsWith(QLatin1Char('/'))) {
        cleanedUrl.chop(1);
    }
    if (!cleanedUrl.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) &&
        !cleanedUrl.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
        return {};
    }
    const QString kLower = kind.trimmed().toLower();
    const QString normKind = (kLower == QLatin1String("jellyfin") || kLower == QLatin1String("webdav"))
                                 ? kLower
                                 : QStringLiteral("subsonic");
    const QString cleanedName = name.trimmed().isEmpty() ? cleanedUrl : name.trimmed();

    auto& sources = state().networkSources;
    for (NetworkSourceRecord& existing : sources) {
        if (existing.url == cleanedUrl && existing.kind == normKind) {
            existing.name = cleanedName;
            existing.username = username.trimmed();
            existing.secret = secret;
            saveState();
            emit networkSourcesChanged();
            return existing.id;
        }
    }
    NetworkSourceRecord rec;
    rec.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    rec.name = cleanedName;
    rec.kind = normKind;
    rec.url = cleanedUrl;
    rec.username = username.trimmed();
    rec.secret = secret;
    const QString id = rec.id;
    sources.push_back(std::move(rec));
    saveState();
    emit networkSourcesChanged();
    return id;
}

void UserLibrary::removeNetworkSource(const QString& id) {
    ensureLoaded();
    auto& sources = state().networkSources;
    const auto oldSize = sources.size();
    std::erase_if(sources, [&](const NetworkSourceRecord& src) { return src.id == id; });
    if (sources.size() != oldSize) {
        saveState();
        emit networkSourcesChanged();
    }
}

double UserLibrary::trackSpeed(const QString& path) {
    ensureLoaded();
    const auto it = state().trackPlayback.constFind(normalizeKey(path));
    return it != state().trackPlayback.constEnd() ? std::clamp(it->speed, 0.25, 4.0) : 1.0;
}

double UserLibrary::trackPitchSemitones(const QString& path) {
    ensureLoaded();
    const auto it = state().trackPlayback.constFind(normalizeKey(path));
    return it != state().trackPlayback.constEnd() ? std::clamp(it->pitchSemitones, -12.0, 12.0) : 0.0;
}

void UserLibrary::setTrackSpeedPitch(const QString& path, double speed, double pitchSemitones) {
    ensureLoaded();
    const QString key = normalizeKey(path);
    if (key.isEmpty()) {
        return;
    }
    speed = std::round(std::clamp(speed, 0.25, 4.0) * 100.0) / 100.0;
    pitchSemitones = std::round(std::clamp(pitchSemitones, -12.0, 12.0) * 10.0) / 10.0;
    const bool isDefault = std::abs(speed - 1.0) < 0.005 && std::abs(pitchSemitones) < 0.05;
    UserState& s = state();
    if (isDefault) {
        if (s.trackPlayback.remove(key) == 0) {
            return;
        }
    } else {
        const auto it = s.trackPlayback.constFind(key);
        if (it != s.trackPlayback.constEnd() && std::abs(it->speed - speed) < 0.001 &&
            std::abs(it->pitchSemitones - pitchSemitones) < 0.01) {
            return;
        }
        s.trackPlayback.insert(key, {speed, pitchSemitones});
    }
    saveState();
}

QString UserLibrary::trackCustomVideoPath(const QString& path) {
    ensureLoaded();
    const auto it = state().trackMedia.constFind(normalizeKey(path));
    return it != state().trackMedia.constEnd() ? it->videoPath : QString();
}

int UserLibrary::trackCustomVideoOffsetMs(const QString& path) {
    ensureLoaded();
    const auto it = state().trackMedia.constFind(normalizeKey(path));
    return it != state().trackMedia.constEnd() ? it->videoOffsetMs : 0;
}

void UserLibrary::setTrackCustomVideo(const QString& path, const QString& videoPath, int offsetMs) {
    ensureLoaded();
    const QString key = normalizeKey(path);
    if (key.isEmpty()) {
        return;
    }
    const QString trimmed = videoPath.trimmed();
    offsetMs = std::clamp(offsetMs, -60000, 60000);
    UserState& s = state();
    if (trimmed.isEmpty()) {
        if (s.trackMedia.remove(key) == 0) {
            return;
        }
    } else {
        s.trackMedia.insert(key, {trimmed, offsetMs});
    }
    saveState();
}

int UserLibrary::trackRatingValue(const QString& path) {
    ensureLoaded();
    return state().trackRatings.value(normalizeKey(path), 0);
}

int UserLibrary::trackPlayCountValue(const QString& path) {
    ensureLoaded();
    return state().playCounts.value(normalizeKey(path), 0);
}

int UserLibrary::trackRating(const QString& path) const {
    return trackRatingValue(path);
}

void UserLibrary::setTrackRating(const QString& path, int stars) {
    ensureLoaded();
    const QString key = normalizeKey(path);
    if (key.isEmpty()) {
        return;
    }
    stars = std::clamp(stars, 0, 5);
    UserState& s = state();
    if (stars == 0) {
        if (s.trackRatings.remove(key) == 0) {
            return;
        }
    } else {
        if (s.trackRatings.value(key, 0) == stars) {
            return;
        }
        s.trackRatings.insert(key, stars);
    }
    saveState();
    ++m_revision;
    emit lovedChanged();
}

namespace {
QString normalizeTag(const QString& raw) {
    QString t = raw.trimmed().toLower();
    while (t.startsWith(QLatin1Char('#'))) {
        t.remove(0, 1);
    }
    t = t.trimmed();
    // Collapse whitespace inside a tag into hyphen so `tag:xxx` matches unambiguously.
    t.replace(QLatin1Char(' '), QLatin1Char('-'));
    return t.left(32);
}
} // namespace

std::string UserLibrary::trackTagsJoinedLower(const QString& path) {
    ensureLoaded();
    const QStringList tags = state().trackTags.value(normalizeKey(path));
    if (tags.isEmpty()) {
        return {};
    }
    return toUtf8(tags.join(QLatin1Char(' ')));
}

QStringList UserLibrary::trackTags(const QString& path) const {
    ensureLoaded();
    return state().trackTags.value(normalizeKey(path));
}

void UserLibrary::addTrackTag(const QString& path, const QString& tag) {
    ensureLoaded();
    const QString key = normalizeKey(path);
    const QString clean = normalizeTag(tag);
    if (key.isEmpty() || clean.isEmpty()) {
        return;
    }
    QStringList& list = state().trackTags[key];
    if (list.contains(clean)) {
        return;
    }
    list.append(clean);
    list.sort();
    saveState();
    ++m_revision;
    emit lovedChanged();
}

int UserLibrary::addTagToTracks(const QStringList& paths, const QString& tag) {
    ensureLoaded();
    const QString clean = normalizeTag(tag);
    if (clean.isEmpty() || paths.isEmpty()) {
        return 0;
    }
    int added = 0;
    for (const QString& raw : paths) {
        const QString key = normalizeKey(raw);
        if (key.isEmpty()) {
            continue;
        }
        QStringList& list = state().trackTags[key];
        if (!list.contains(clean)) {
            list.append(clean);
            list.sort();
            ++added;
        }
    }
    if (added > 0) {
        saveState();
        ++m_revision;
        emit lovedChanged();
    }
    return added;
}

void UserLibrary::removeTrackTag(const QString& path, const QString& tag) {
    ensureLoaded();
    const QString key = normalizeKey(path);
    const QString clean = normalizeTag(tag);
    if (key.isEmpty() || clean.isEmpty()) {
        return;
    }
    auto it = state().trackTags.find(key);
    if (it == state().trackTags.end() || it.value().removeAll(clean) == 0) {
        return;
    }
    if (it.value().isEmpty()) {
        state().trackTags.erase(it);
    }
    saveState();
    ++m_revision;
    emit lovedChanged();
}

QStringList UserLibrary::allTags() const {
    ensureLoaded();
    QSet<QString> unique;
    for (auto it = state().trackTags.cbegin(); it != state().trackTags.cend(); ++it) {
        for (const QString& t : it.value()) {
            if (!t.isEmpty()) {
                unique.insert(t);
            }
        }
    }
    QStringList out = unique.values();
    out.sort();
    return out;
}

QVariantList UserLibrary::trackBookmarks(const QString& path) const {
    ensureLoaded();
    QVariantList out;
    const auto it = state().trackBookmarks.constFind(normalizeKey(path));
    if (it == state().trackBookmarks.cend()) {
        return out;
    }
    out.reserve(static_cast<qsizetype>(it.value().size()));
    for (const auto& bm : it.value()) {
        out.append(
            QVariantMap{{QStringLiteral("position"), bm.positionSec}, {QStringLiteral("label"), bm.label}});
    }
    return out;
}

void UserLibrary::addTrackBookmark(const QString& path, double positionSec, const QString& label) {
    ensureLoaded();
    const QString key = normalizeKey(path);
    if (key.isEmpty() || !std::isfinite(positionSec) || positionSec < 0.0) {
        return;
    }
    const double rounded = std::round(positionSec * 10.0) / 10.0;
    const QString cleanLabel = label.trimmed().left(48);
    auto& list = state().trackBookmarks[key];
    for (auto& existing : list) {
        if (std::abs(existing.positionSec - rounded) < 0.05) {
            existing.label = cleanLabel;
            saveState();
            ++m_revision;
            emit lovedChanged();
            return;
        }
    }
    list.push_back({rounded, cleanLabel});
    std::sort(list.begin(), list.end(),
              [](const auto& a, const auto& b) { return a.positionSec < b.positionSec; });
    saveState();
    ++m_revision;
    emit lovedChanged();
}

void UserLibrary::removeTrackBookmark(const QString& path, double positionSec) {
    ensureLoaded();
    const QString key = normalizeKey(path);
    auto it = state().trackBookmarks.find(key);
    if (it == state().trackBookmarks.end()) {
        return;
    }
    auto& list = it.value();
    const auto oldSize = list.size();
    std::erase_if(list,
                  [positionSec](const auto& bm) { return std::abs(bm.positionSec - positionSec) < 0.15; });
    if (list.size() == oldSize) {
        return;
    }
    if (list.empty()) {
        state().trackBookmarks.erase(it);
    }
    saveState();
    ++m_revision;
    emit lovedChanged();
}

namespace {

void normalizeKiaiRecords(std::vector<UserState::KiaiRecord>& list) {
    std::erase_if(list, [](const UserState::KiaiRecord& r) {
        return !std::isfinite(r.startSec) || !std::isfinite(r.endSec) || r.startSec < 0.0 ||
               r.endSec <= r.startSec + 0.5;
    });
    if (list.empty()) {
        return;
    }
    std::sort(list.begin(), list.end(),
              [](const auto& a, const auto& b) { return a.startSec < b.startSec; });
    std::vector<UserState::KiaiRecord> merged;
    merged.reserve(list.size());
    for (const auto& r : list) {
        if (!merged.empty() && r.startSec <= merged.back().endSec + 0.25) {
            merged.back().endSec = std::max(merged.back().endSec, r.endSec);
        } else {
            merged.push_back(r);
        }
    }
    list = std::move(merged);
}

} // namespace

std::vector<std::pair<double, double>> UserLibrary::trackKiaiIntervals(const QString& path) {
    ensureLoaded();
    std::vector<std::pair<double, double>> out;
    const auto it = state().trackKiai.constFind(normalizeKey(path));
    if (it == state().trackKiai.cend()) {
        return out;
    }
    out.reserve(it.value().size());
    for (const auto& iv : it.value()) {
        if (iv.startSec >= 0.0 && iv.endSec > iv.startSec) {
            out.emplace_back(iv.startSec, iv.endSec);
        }
    }
    return out;
}

void UserLibrary::addTrackKiaiInterval(const QString& path, double startSec, double endSec) {
    ensureLoaded();
    const QString key = normalizeKey(path);
    if (key.isEmpty() || !std::isfinite(startSec) || !std::isfinite(endSec)) {
        return;
    }
    const double s = std::round(std::max(0.0, std::min(startSec, endSec)) * 10.0) / 10.0;
    const double e = std::round(std::max(startSec, endSec) * 10.0) / 10.0;
    if (e - s < 1.0) {
        return;
    }
    auto& list = state().trackKiai[key];
    list.push_back({s, e});
    normalizeKiaiRecords(list);
    saveState();
}

void UserLibrary::removeTrackKiaiInterval(const QString& path, double startSec) {
    ensureLoaded();
    const QString key = normalizeKey(path);
    auto it = state().trackKiai.find(key);
    if (it == state().trackKiai.end()) {
        return;
    }
    auto& list = it.value();
    const auto oldSize = list.size();
    std::erase_if(list, [startSec](const auto& iv) { return std::abs(iv.startSec - startSec) < 0.25; });
    if (list.size() == oldSize) {
        return;
    }
    if (list.empty()) {
        state().trackKiai.erase(it);
    }
    saveState();
}

void UserLibrary::clearTrackKiaiIntervals(const QString& path) {
    ensureLoaded();
    const QString key = normalizeKey(path);
    if (state().trackKiai.remove(key)) {
        saveState();
    }
}

QVariantList UserLibrary::trackKiai(const QString& path) const {
    const auto ivs = trackKiaiIntervals(path);
    QVariantList out;
    out.reserve(static_cast<qsizetype>(ivs.size()));
    for (const auto& iv : ivs) {
        out.append(QVariantMap{{QStringLiteral("start"), iv.first}, {QStringLiteral("end"), iv.second}});
    }
    return out;
}

void UserLibrary::addTrackKiai(const QString& path, double startSec, double endSec) {
    addTrackKiaiInterval(path, startSec, endSec);
    ++m_revision;
    emit lovedChanged();
}

void UserLibrary::removeTrackKiai(const QString& path, double startSec) {
    removeTrackKiaiInterval(path, startSec);
    ++m_revision;
    emit lovedChanged();
}

void UserLibrary::clearTrackKiai(const QString& path) {
    clearTrackKiaiIntervals(path);
    ++m_revision;
    emit lovedChanged();
}

QVariantList UserLibrary::eqPresets() const {
    ensureLoaded();
    QVariantList out;
    out.reserve(static_cast<qsizetype>(state().eqPresets.size()));
    for (const auto& preset : state().eqPresets) {
        out.append(
            QVariantMap{{QStringLiteral("name"), preset.name}, {QStringLiteral("apoText"), preset.apoText}});
    }
    return out;
}

bool UserLibrary::saveEqPreset(const QString& name, const QString& apoText) {
    ensureLoaded();
    const QString cleanName = name.trimmed().left(40);
    const QString cleanApo = apoText.trimmed();
    if (cleanName.isEmpty() || cleanApo.isEmpty()) {
        return false;
    }
    auto& list = state().eqPresets;
    for (auto& existing : list) {
        if (existing.name.compare(cleanName, Qt::CaseInsensitive) == 0) {
            existing.name = cleanName;
            existing.apoText = cleanApo;
            saveState();
            ++m_revision;
            emit lovedChanged();
            return true;
        }
    }
    list.push_back({cleanName, cleanApo});
    saveState();
    ++m_revision;
    emit lovedChanged();
    return true;
}

void UserLibrary::deleteEqPreset(const QString& name) {
    ensureLoaded();
    const QString cleanName = name.trimmed();
    if (cleanName.isEmpty()) {
        return;
    }
    auto& list = state().eqPresets;
    const auto oldSize = list.size();
    std::erase_if(
        list, [&cleanName](const auto& p) { return p.name.compare(cleanName, Qt::CaseInsensitive) == 0; });
    if (list.size() == oldSize) {
        return;
    }
    saveState();
    ++m_revision;
    emit lovedChanged();
}

bool UserLibrary::groupIsLoved(const QString& kind, const QString& key) {
    ensureLoaded();
    if (kind.isEmpty() || key.isEmpty()) {
        return false;
    }
    const QString id = kind.trimmed().toLower() + QLatin1Char('|') + key.trimmed().toCaseFolded();
    return state().lovedGroups.contains(id);
}

bool UserLibrary::isGroupLoved(const QString& kind, const QString& key) const {
    return groupIsLoved(kind, key);
}

void UserLibrary::toggleGroupLove(const QString& kind, const QString& key) {
    ensureLoaded();
    if (kind.isEmpty() || key.isEmpty()) {
        return;
    }
    const QString id = kind.trimmed().toLower() + QLatin1Char('|') + key.trimmed().toCaseFolded();
    UserState& s = state();
    if (s.lovedGroups.contains(id)) {
        s.lovedGroups.remove(id);
    } else {
        s.lovedGroups.insert(id);
    }
    saveState();
    ++m_revision;
    emit lovedChanged();
}

bool UserLibrary::hasMetadataOverrides() {
    const UserState& s = state();
    if (s.asyncLoading && !s.loaded) {
        return false;
    }
    ensureLoaded();
    return !s.trackMetaOverrides.isEmpty() || !s.customArtwork.isEmpty();
}

UserLibrary::TrackMetaOverrideData UserLibrary::trackMetaOverrideData(const QString& path) {
    ensureLoaded();
    return state().trackMetaOverrides.value(normalizeKey(path));
}

QVariantMap UserLibrary::trackMetaOverride(const QString& path) const {
    const TrackMetaOverrideData d = trackMetaOverrideData(path);
    return QVariantMap{{QStringLiteral("hasOverride"), !d.isEmpty()},
                       {QStringLiteral("title"), d.title},
                       {QStringLiteral("artist"), d.artist},
                       {QStringLiteral("album"), d.album},
                       {QStringLiteral("bpm"), d.bpm}};
}

void UserLibrary::setTrackMetaOverride(const QString& path, const QString& title, const QString& artist,
                                       const QString& album, double bpm) {
    ensureLoaded();
    const QString key = normalizeKey(path);
    if (key.isEmpty()) {
        return;
    }
    TrackMetaOverrideData d{title.trimmed(), artist.trimmed(), album.trimmed(),
                            (std::isfinite(bpm) && bpm > 0.0) ? std::clamp(bpm, 1.0, 9999.0) : 0.0};
    UserState& s = state();
    if (d.isEmpty()) {
        if (s.trackMetaOverrides.remove(key) == 0) {
            return;
        }
    } else {
        s.trackMetaOverrides.insert(key, std::move(d));
    }
    saveState();
    ++m_revision;
    emit lovedChanged();
    emit metadataOverridesChanged();
}

void UserLibrary::clearTrackMetaOverride(const QString& path) {
    ensureLoaded();
    const QString key = normalizeKey(path);
    if (key.isEmpty() || state().trackMetaOverrides.remove(key) == 0) {
        return;
    }
    saveState();
    ++m_revision;
    emit lovedChanged();
    emit metadataOverridesChanged();
}

bool UserLibrary::exportBackupJson(const QUrl& fileUrl) const {
    ensureLoaded();
    const QString localPath = fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString();
    if (localPath.isEmpty()) {
        return false;
    }

    const UserState& s = state();
    QJsonObject root;
    root.insert(QStringLiteral("format"), QStringLiteral("opus-user-backup"));
    root.insert(QStringLiteral("version"), 1);

    QJsonArray lovedArr;
    for (const QString& key : s.loved) {
        lovedArr.append(key);
    }
    root.insert(QStringLiteral("loved"), lovedArr);

    QJsonObject countsObj;
    for (auto it = s.playCounts.begin(); it != s.playCounts.end(); ++it) {
        countsObj.insert(it.key(), it.value());
    }
    root.insert(QStringLiteral("playCounts"), countsObj);

    QJsonObject playedObj;
    for (auto it = s.lastPlayedMs.begin(); it != s.lastPlayedMs.end(); ++it) {
        playedObj.insert(it.key(), it.value());
    }
    root.insert(QStringLiteral("lastPlayedMs"), playedObj);

    QJsonObject offsetsObj;
    for (auto it = s.lyricOffsetsMs.begin(); it != s.lyricOffsetsMs.end(); ++it) {
        offsetsObj.insert(it.key(), it.value());
    }
    root.insert(QStringLiteral("lyricOffsetsMs"), offsetsObj);

    QJsonObject customObj;
    for (auto it = s.customLyrics.begin(); it != s.customLyrics.end(); ++it) {
        customObj.insert(it.key(), it.value());
    }
    root.insert(QStringLiteral("customLyrics"), customObj);

    QJsonArray plArr;
    for (const PlaylistRecord& pl : s.playlists) {
        QJsonObject obj;
        obj.insert(QStringLiteral("id"), pl.id);
        obj.insert(QStringLiteral("name"), pl.name);
        QJsonArray trArr;
        for (const QString& tr : pl.tracks) {
            trArr.append(tr);
        }
        obj.insert(QStringLiteral("tracks"), trArr);
        plArr.append(obj);
    }
    root.insert(QStringLiteral("playlists"), plArr);

    QJsonArray svArr;
    for (const SavedViewRecord& sv : s.savedViews) {
        QJsonObject obj;
        obj.insert(QStringLiteral("id"), sv.id);
        obj.insert(QStringLiteral("name"), sv.name);
        obj.insert(QStringLiteral("filter"), sv.filter);
        obj.insert(QStringLiteral("quickFilter"), sv.quickFilter);
        obj.insert(QStringLiteral("sortBy"), sv.sortBy);
        obj.insert(QStringLiteral("sortDescending"), sv.sortDescending);
        svArr.append(obj);
    }
    root.insert(QStringLiteral("savedViews"), svArr);

    QJsonArray radArr;
    for (const RadioStationRecord& st : s.radioStations) {
        QJsonObject obj;
        obj.insert(QStringLiteral("id"), st.id);
        obj.insert(QStringLiteral("name"), st.name);
        obj.insert(QStringLiteral("url"), st.url);
        obj.insert(QStringLiteral("genre"), st.genre);
        radArr.append(obj);
    }
    root.insert(QStringLiteral("radioStations"), radArr);

    QJsonArray podArr;
    for (const PodcastFeedRecord& feed : s.podcastFeeds) {
        QJsonObject obj;
        obj.insert(QStringLiteral("id"), feed.id);
        obj.insert(QStringLiteral("title"), feed.title);
        obj.insert(QStringLiteral("url"), feed.url);
        obj.insert(QStringLiteral("author"), feed.author);
        podArr.append(obj);
    }
    root.insert(QStringLiteral("podcastFeeds"), podArr);

    QJsonArray netArr;
    for (const NetworkSourceRecord& src : s.networkSources) {
        QJsonObject obj;
        obj.insert(QStringLiteral("id"), src.id);
        obj.insert(QStringLiteral("name"), src.name);
        obj.insert(QStringLiteral("kind"), src.kind);
        obj.insert(QStringLiteral("url"), src.url);
        obj.insert(QStringLiteral("username"), src.username);
        obj.insert(QStringLiteral("secret"), src.secret);
        netArr.append(obj);
    }
    root.insert(QStringLiteral("networkSources"), netArr);

    QJsonObject pbObj;
    for (auto it = s.trackPlayback.begin(); it != s.trackPlayback.end(); ++it) {
        QJsonObject p;
        p.insert(QStringLiteral("speed"), it.value().speed);
        p.insert(QStringLiteral("pitchSemitones"), it.value().pitchSemitones);
        pbObj.insert(it.key(), p);
    }
    root.insert(QStringLiteral("trackPlayback"), pbObj);

    QJsonObject medObj;
    for (auto it = s.trackMedia.begin(); it != s.trackMedia.end(); ++it) {
        if (!it.value().videoPath.isEmpty()) {
            QJsonObject m;
            m.insert(QStringLiteral("videoPath"), it.value().videoPath);
            m.insert(QStringLiteral("videoOffsetMs"), it.value().videoOffsetMs);
            medObj.insert(it.key(), m);
        }
    }
    root.insert(QStringLiteral("trackMedia"), medObj);

    QJsonObject ratObj;
    for (auto it = s.trackRatings.begin(); it != s.trackRatings.end(); ++it) {
        if (it.value() >= 1 && it.value() <= 5) {
            ratObj.insert(it.key(), it.value());
        }
    }
    root.insert(QStringLiteral("trackRatings"), ratObj);

    QJsonObject tagsObj;
    for (auto it = s.trackTags.begin(); it != s.trackTags.end(); ++it) {
        if (it.value().isEmpty()) {
            continue;
        }
        QJsonArray arr;
        for (const QString& t : it.value()) {
            arr.append(t);
        }
        tagsObj.insert(it.key(), arr);
    }
    root.insert(QStringLiteral("trackTags"), tagsObj);

    QJsonObject bmObj;
    for (auto it = s.trackBookmarks.begin(); it != s.trackBookmarks.end(); ++it) {
        if (it.value().empty()) {
            continue;
        }
        QJsonArray arr;
        for (const auto& bm : it.value()) {
            arr.append(QJsonObject{{QStringLiteral("position"), bm.positionSec},
                                   {QStringLiteral("label"), bm.label}});
        }
        bmObj.insert(it.key(), arr);
    }
    root.insert(QStringLiteral("trackBookmarks"), bmObj);

    QJsonObject kiaiObj;
    for (auto it = s.trackKiai.begin(); it != s.trackKiai.end(); ++it) {
        if (it.value().empty()) {
            continue;
        }
        QJsonArray arr;
        for (const auto& iv : it.value()) {
            arr.append(QJsonObject{{QStringLiteral("start"), iv.startSec},
                                   {QStringLiteral("end"), iv.endSec}});
        }
        kiaiObj.insert(it.key(), arr);
    }
    root.insert(QStringLiteral("trackKiai"), kiaiObj);

    QJsonArray eqArr;
    for (const auto& preset : s.eqPresets) {
        if (!preset.name.isEmpty() && !preset.apoText.isEmpty()) {
            eqArr.append(QJsonObject{{QStringLiteral("name"), preset.name},
                                     {QStringLiteral("apoText"), preset.apoText}});
        }
    }
    root.insert(QStringLiteral("eqPresets"), eqArr);

    QJsonArray grpArr;
    for (const QString& g : s.lovedGroups) {
        grpArr.append(g);
    }
    root.insert(QStringLiteral("lovedGroups"), grpArr);

    QJsonObject metaObj;
    for (auto it = s.trackMetaOverrides.begin(); it != s.trackMetaOverrides.end(); ++it) {
        if (it.value().isEmpty()) {
            continue;
        }
        QJsonObject m;
        if (!it.value().title.isEmpty()) {
            m.insert(QStringLiteral("title"), it.value().title);
        }
        if (!it.value().artist.isEmpty()) {
            m.insert(QStringLiteral("artist"), it.value().artist);
        }
        if (!it.value().album.isEmpty()) {
            m.insert(QStringLiteral("album"), it.value().album);
        }
        if (it.value().bpm > 0.0) {
            m.insert(QStringLiteral("bpm"), it.value().bpm);
        }
        metaObj.insert(it.key(), m);
    }
    root.insert(QStringLiteral("trackMetaOverrides"), metaObj);

    const QByteArray payload = QJsonDocument(root).toJson(QJsonDocument::Indented);
    QSaveFile out(localPath);
    if (!out.open(QIODevice::WriteOnly)) {
        return false;
    }
    if (out.write(payload) != payload.size()) {
        out.cancelWriting();
        return false;
    }
    return out.commit();
}

bool UserLibrary::importBackupJson(const QUrl& fileUrl) {
    ensureLoaded();
    const QString localPath = fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString();
    if (localPath.isEmpty()) {
        return false;
    }
    QFile file(localPath);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        return false;
    }
    const QJsonObject root = doc.object();
    if (root.value(QStringLiteral("format")).toString() != QStringLiteral("opus-user-backup")) {
        return false;
    }

    UserState& s = state();
    for (const QJsonValue& v : root.value(QStringLiteral("loved")).toArray()) {
        const QString key = normalizeKey(v.toString());
        if (!key.isEmpty()) {
            s.loved.insert(key);
        }
    }
    const QJsonObject countsObj = root.value(QStringLiteral("playCounts")).toObject();
    for (auto it = countsObj.begin(); it != countsObj.end(); ++it) {
        const QString key = normalizeKey(it.key());
        const int cnt = it.value().toInt();
        if (!key.isEmpty() && cnt > s.playCounts.value(key, 0)) {
            s.playCounts.insert(key, cnt);
        }
    }
    const QJsonObject playedObj = root.value(QStringLiteral("lastPlayedMs")).toObject();
    for (auto it = playedObj.begin(); it != playedObj.end(); ++it) {
        const QString key = normalizeKey(it.key());
        const qint64 ts = it.value().toVariant().toLongLong();
        if (!key.isEmpty() && ts > s.lastPlayedMs.value(key, 0)) {
            s.lastPlayedMs.insert(key, ts);
        }
    }
    const QJsonObject offsetsObj = root.value(QStringLiteral("lyricOffsetsMs")).toObject();
    for (auto it = offsetsObj.begin(); it != offsetsObj.end(); ++it) {
        const QString key = normalizeKey(it.key());
        const int offset = std::clamp(it.value().toInt(), -10000, 10000);
        if (!key.isEmpty() && offset != 0) {
            s.lyricOffsetsMs.insert(key, offset);
        }
    }
    const QJsonObject customObj = root.value(QStringLiteral("customLyrics")).toObject();
    for (auto it = customObj.begin(); it != customObj.end(); ++it) {
        const QString key = normalizeKey(it.key());
        const QString lrc = it.value().toString().trimmed();
        if (!key.isEmpty() && !lrc.isEmpty()) {
            s.customLyrics.insert(key, lrc);
        }
    }
    for (const QJsonValue& v : root.value(QStringLiteral("playlists")).toArray()) {
        const QJsonObject obj = v.toObject();
        const QString id = obj.value(QStringLiteral("id")).toString();
        const QString name = obj.value(QStringLiteral("name")).toString().trimmed();
        if (id.isEmpty() || name.isEmpty() || findPlaylist(id) != nullptr) {
            continue;
        }
        PlaylistRecord pl;
        pl.id = id;
        pl.name = name;
        for (const QJsonValue& t : obj.value(QStringLiteral("tracks")).toArray()) {
            const QString key = normalizeKey(t.toString());
            if (!key.isEmpty() && !pl.tracks.contains(key)) {
                pl.tracks.append(key);
            }
        }
        s.playlists.push_back(std::move(pl));
    }
    for (const QJsonValue& v : root.value(QStringLiteral("savedViews")).toArray()) {
        const QJsonObject obj = v.toObject();
        const QString id = obj.value(QStringLiteral("id")).toString();
        const QString name = obj.value(QStringLiteral("name")).toString().trimmed();
        if (id.isEmpty() || name.isEmpty()) {
            continue;
        }
        const bool exists = std::any_of(s.savedViews.begin(), s.savedViews.end(),
                                        [&](const SavedViewRecord& r) { return r.id == id; });
        if (exists) {
            continue;
        }
        SavedViewRecord sv;
        sv.id = id;
        sv.name = name;
        sv.filter = obj.value(QStringLiteral("filter")).toString();
        sv.quickFilter = obj.value(QStringLiteral("quickFilter")).toString();
        sv.sortBy = obj.value(QStringLiteral("sortBy")).toString(QStringLiteral("title"));
        sv.sortDescending = obj.value(QStringLiteral("sortDescending")).toBool();
        s.savedViews.push_back(std::move(sv));
    }
    const QJsonObject pbObj = root.value(QStringLiteral("trackPlayback")).toObject();
    for (auto it = pbObj.begin(); it != pbObj.end(); ++it) {
        const QString key = normalizeKey(it.key());
        const QJsonObject p = it.value().toObject();
        const double speed = std::clamp(p.value(QStringLiteral("speed")).toDouble(1.0), 0.25, 4.0);
        const double pitch = std::clamp(p.value(QStringLiteral("pitchSemitones")).toDouble(0.0), -12.0, 12.0);
        if (!key.isEmpty() && (std::abs(speed - 1.0) >= 0.005 || std::abs(pitch) >= 0.05)) {
            s.trackPlayback.insert(key, {speed, pitch});
        }
    }
    const QJsonObject medObj = root.value(QStringLiteral("trackMedia")).toObject();
    for (auto it = medObj.begin(); it != medObj.end(); ++it) {
        const QString key = normalizeKey(it.key());
        const QJsonObject m = it.value().toObject();
        const QString vp = m.value(QStringLiteral("videoPath")).toString().trimmed();
        const int off = std::clamp(m.value(QStringLiteral("videoOffsetMs")).toInt(0), -60000, 60000);
        if (!key.isEmpty() && !vp.isEmpty()) {
            s.trackMedia.insert(key, {vp, off});
        }
    }
    const QJsonObject ratObj = root.value(QStringLiteral("trackRatings")).toObject();
    for (auto it = ratObj.begin(); it != ratObj.end(); ++it) {
        const QString key = normalizeKey(it.key());
        const int stars = std::clamp(it.value().toInt(0), 0, 5);
        if (!key.isEmpty() && stars >= 1) {
            s.trackRatings.insert(key, stars);
        }
    }
    const QJsonObject tagsObj = root.value(QStringLiteral("trackTags")).toObject();
    for (auto it = tagsObj.begin(); it != tagsObj.end(); ++it) {
        const QString key = normalizeKey(it.key());
        if (key.isEmpty()) {
            continue;
        }
        QStringList& dst = s.trackTags[key];
        for (const QJsonValue& tv : it.value().toArray()) {
            const QString clean = normalizeTag(tv.toString());
            if (!clean.isEmpty() && !dst.contains(clean)) {
                dst.append(clean);
            }
        }
        dst.sort();
        if (dst.isEmpty()) {
            s.trackTags.remove(key);
        }
    }
    const QJsonObject bmObj = root.value(QStringLiteral("trackBookmarks")).toObject();
    for (auto it = bmObj.begin(); it != bmObj.end(); ++it) {
        const QString key = normalizeKey(it.key());
        if (key.isEmpty()) {
            continue;
        }
        auto& dst = s.trackBookmarks[key];
        for (const QJsonValue& bv : it.value().toArray()) {
            const QJsonObject bo = bv.toObject();
            const double pos = std::round(bo.value(QStringLiteral("position")).toDouble(-1.0) * 10.0) / 10.0;
            const QString lbl = bo.value(QStringLiteral("label")).toString().trimmed().left(48);
            if (pos < 0.0) {
                continue;
            }
            bool merged = false;
            for (auto& existing : dst) {
                if (std::abs(existing.positionSec - pos) < 0.05) {
                    existing.label = lbl;
                    merged = true;
                    break;
                }
            }
            if (!merged) {
                dst.push_back({pos, lbl});
            }
        }
        std::sort(dst.begin(), dst.end(),
                  [](const auto& a, const auto& b) { return a.positionSec < b.positionSec; });
        if (dst.empty()) {
            s.trackBookmarks.remove(key);
        }
    }
    const QJsonObject kiaiObj = root.value(QStringLiteral("trackKiai")).toObject();
    for (auto it = kiaiObj.begin(); it != kiaiObj.end(); ++it) {
        const QString key = normalizeKey(it.key());
        if (key.isEmpty()) {
            continue;
        }
        auto& dst = s.trackKiai[key];
        for (const QJsonValue& kv : it.value().toArray()) {
            const QJsonObject ko = kv.toObject();
            const double st = std::round(ko.value(QStringLiteral("start")).toDouble(-1.0) * 10.0) / 10.0;
            const double en = std::round(ko.value(QStringLiteral("end")).toDouble(-1.0) * 10.0) / 10.0;
            if (st >= 0.0 && en > st + 0.5) {
                dst.push_back({st, en});
            }
        }
        normalizeKiaiRecords(dst);
        if (dst.empty()) {
            s.trackKiai.remove(key);
        }
    }
    for (const QJsonValue& ev : root.value(QStringLiteral("eqPresets")).toArray()) {
        const QJsonObject eo = ev.toObject();
        const QString pName = eo.value(QStringLiteral("name")).toString().trimmed().left(40);
        const QString pApo = eo.value(QStringLiteral("apoText")).toString().trimmed();
        if (pName.isEmpty() || pApo.isEmpty()) {
            continue;
        }
        bool merged = false;
        for (auto& existing : s.eqPresets) {
            if (existing.name.compare(pName, Qt::CaseInsensitive) == 0) {
                existing.name = pName;
                existing.apoText = pApo;
                merged = true;
                break;
            }
        }
        if (!merged) {
            s.eqPresets.push_back({pName, pApo});
        }
    }
    for (const QJsonValue& v : root.value(QStringLiteral("lovedGroups")).toArray()) {
        const QString g = v.toString().trimmed();
        if (!g.isEmpty()) {
            s.lovedGroups.insert(g);
        }
    }
    const QJsonObject metaObj = root.value(QStringLiteral("trackMetaOverrides")).toObject();
    for (auto it = metaObj.begin(); it != metaObj.end(); ++it) {
        const QString key = normalizeKey(it.key());
        const QJsonObject m = it.value().toObject();
        UserLibrary::TrackMetaOverrideData d{
            m.value(QStringLiteral("title")).toString().trimmed(),
            m.value(QStringLiteral("artist")).toString().trimmed(),
            m.value(QStringLiteral("album")).toString().trimmed(),
            std::clamp(m.value(QStringLiteral("bpm")).toDouble(0.0), 0.0, 9999.0)};
        if (!key.isEmpty() && !d.isEmpty()) {
            s.trackMetaOverrides.insert(key, std::move(d));
        }
    }

    for (const QJsonValue& v : root.value(QStringLiteral("radioStations")).toArray()) {
        const QJsonObject obj = v.toObject();
        const QString url = obj.value(QStringLiteral("url")).toString().trimmed();
        if (!url.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) &&
            !url.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
            continue;
        }
        const bool exists = std::any_of(s.radioStations.begin(), s.radioStations.end(),
                                        [&](const RadioStationRecord& st) { return st.url == url; });
        if (!exists) {
            RadioStationRecord st;
            st.id = obj.value(QStringLiteral("id")).toString();
            if (st.id.isEmpty()) {
                st.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
            }
            st.name = obj.value(QStringLiteral("name")).toString().trimmed();
            if (st.name.isEmpty()) {
                st.name = url;
            }
            st.url = url;
            st.genre = obj.value(QStringLiteral("genre")).toString().trimmed();
            s.radioStations.push_back(std::move(st));
        }
    }

    for (const QJsonValue& v : root.value(QStringLiteral("podcastFeeds")).toArray()) {
        const QJsonObject obj = v.toObject();
        const QString url = obj.value(QStringLiteral("url")).toString().trimmed();
        if (!url.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) &&
            !url.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
            continue;
        }
        const bool exists = std::any_of(s.podcastFeeds.begin(), s.podcastFeeds.end(),
                                        [&](const PodcastFeedRecord& feed) { return feed.url == url; });
        if (!exists) {
            PodcastFeedRecord feed;
            feed.id = obj.value(QStringLiteral("id")).toString();
            if (feed.id.isEmpty()) {
                feed.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
            }
            feed.title = obj.value(QStringLiteral("title")).toString().trimmed();
            if (feed.title.isEmpty()) {
                feed.title = url;
            }
            feed.url = url;
            feed.author = obj.value(QStringLiteral("author")).toString().trimmed();
            s.podcastFeeds.push_back(std::move(feed));
        }
    }

    for (const QJsonValue& v : root.value(QStringLiteral("networkSources")).toArray()) {
        const QJsonObject obj = v.toObject();
        const QString url = obj.value(QStringLiteral("url")).toString().trimmed();
        if (!url.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) &&
            !url.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
            continue;
        }
        const QString kind = obj.value(QStringLiteral("kind")).toString().trimmed().toLower();
        const QString normKind = (kind == QLatin1String("jellyfin") || kind == QLatin1String("webdav"))
                                     ? kind
                                     : QStringLiteral("subsonic");
        const bool exists = std::any_of(
            s.networkSources.begin(), s.networkSources.end(),
            [&](const NetworkSourceRecord& src) { return src.url == url && src.kind == normKind; });
        if (!exists) {
            NetworkSourceRecord rec;
            rec.id = obj.value(QStringLiteral("id")).toString();
            if (rec.id.isEmpty()) {
                rec.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
            }
            rec.name = obj.value(QStringLiteral("name")).toString().trimmed();
            if (rec.name.isEmpty()) {
                rec.name = url;
            }
            rec.kind = normKind;
            rec.url = url;
            rec.username = obj.value(QStringLiteral("username")).toString().trimmed();
            rec.secret = obj.value(QStringLiteral("secret")).toString();
            s.networkSources.push_back(std::move(rec));
        }
    }

    saveState();
    ++m_revision;
    emit lovedChanged();
    emit playCountChanged();
    emit playlistsChanged();
    emit savedViewsChanged();
    emit radioStationsChanged();
    emit podcastFeedsChanged();
    emit networkSourcesChanged();
    emit metadataOverridesChanged();
    return true;
}

QVariantMap UserLibrary::listeningStats() const {
    return listeningStatsForDays(0);
}

QVariantMap UserLibrary::listeningStatsForDays(int days) const {
    ensureLoaded();
    const UserState& s = state();
    int totalPlays = 0;
    int uniquePlayed = 0;
    int activeDays = 0;
    std::array<int, 24> hourCounts{};
    QSet<QDate> allLocalDates;

    const qint64 cutoffMs =
        days > 0 ? (QDateTime::currentMSecsSinceEpoch() - static_cast<qint64>(days) * 86400000LL) : 0;

    if (days <= 0) {
        for (auto it = s.playCounts.cbegin(); it != s.playCounts.cend(); ++it) {
            if (it.value() > 0) {
                totalPlays += it.value();
                ++uniquePlayed;
            }
        }
        QSet<qint64> dayBuckets;
        for (const PlayEventRecord& ev : s.playEvents) {
            if (ev.playedAtMs > 0) {
                dayBuckets.insert(ev.playedAtMs / 86400000LL);
                const QDateTime dt = QDateTime::fromMSecsSinceEpoch(ev.playedAtMs);
                allLocalDates.insert(dt.date());
                const int hr = dt.time().hour();
                if (hr >= 0 && hr < 24) {
                    hourCounts[static_cast<std::size_t>(hr)] += 1;
                }
            }
        }
        activeDays = static_cast<int>(dayBuckets.size());
    } else {
        QSet<QString> uniqueKeys;
        QSet<qint64> dayBuckets;
        for (const PlayEventRecord& ev : s.playEvents) {
            if (ev.playedAtMs > 0) {
                const QDateTime dt = QDateTime::fromMSecsSinceEpoch(ev.playedAtMs);
                allLocalDates.insert(dt.date());
                if (ev.playedAtMs >= cutoffMs) {
                    ++totalPlays;
                    uniqueKeys.insert(ev.trackKey);
                    dayBuckets.insert(ev.playedAtMs / 86400000LL);
                    const int hr = dt.time().hour();
                    if (hr >= 0 && hr < 24) {
                        hourCounts[static_cast<std::size_t>(hr)] += 1;
                    }
                }
            }
        }
        uniquePlayed = static_cast<int>(uniqueKeys.size());
        activeDays = static_cast<int>(dayBuckets.size());
    }

    int peakHour = -1;
    int maxHourPlays = 0;
    QVariantList hourlyList;
    hourlyList.reserve(24);
    for (int h = 0; h < 24; ++h) {
        const int c = hourCounts[static_cast<std::size_t>(h)];
        hourlyList.append(c);
        if (c > maxHourPlays) {
            maxHourPlays = c;
            peakHour = h;
        }
    }

    int streakDays = 0;
    QDate cursor = QDate::currentDate();
    if (!allLocalDates.contains(cursor)) {
        cursor = cursor.addDays(-1);
    }
    while (allLocalDates.contains(cursor)) {
        ++streakDays;
        cursor = cursor.addDays(-1);
    }

    return QVariantMap{{QStringLiteral("totalPlays"), totalPlays},
                       {QStringLiteral("uniquePlayed"), uniquePlayed},
                       {QStringLiteral("activeDays"), activeDays},
                       {QStringLiteral("lovedCount"), static_cast<int>(s.loved.size())},
                       {QStringLiteral("ratedCount"), static_cast<int>(s.trackRatings.size())},
                       {QStringLiteral("hourlyPlays"), hourlyList},
                       {QStringLiteral("maxHourPlays"), maxHourPlays},
                       {QStringLiteral("peakHour"), peakHour},
                       {QStringLiteral("streakDays"), streakDays}};
}

void UserLibrary::copyListeningRecap(const QVariantList& topTracks) const {
    copyListeningRecapForDays(0, topTracks);
}

void UserLibrary::copyListeningRecapForDays(int days, const QVariantList& topTracks) const {
    const QVariantMap st = listeningStatsForDays(days);
    const QString header = days == 7    ? QStringLiteral("Opus Weekly Recap (Last 7 Days)")
                           : days == 30 ? QStringLiteral("Opus Monthly Recap (Last 30 Days)")
                           : days > 0   ? QStringLiteral("Opus Listening Recap (Last %1 Days)").arg(days)
                                        : QStringLiteral("Opus Listening Recap (All Time)");
    QString text =
        QStringLiteral("%1\n"
                       "Total Plays: %2 · Songs Played: %3 · Active Days: %4 · Loved: %5 · Rated: %6\n")
            .arg(header)
            .arg(st.value(QStringLiteral("totalPlays")).toInt())
            .arg(st.value(QStringLiteral("uniquePlayed")).toInt())
            .arg(st.value(QStringLiteral("activeDays")).toInt())
            .arg(st.value(QStringLiteral("lovedCount")).toInt())
            .arg(st.value(QStringLiteral("ratedCount")).toInt());
    const int limit = std::min<int>(static_cast<int>(topTracks.size()), 5);
    if (limit > 0) {
        text += QStringLiteral("\nTop Tracks:\n");
        for (int i = 0; i < limit; ++i) {
            const QVariantMap m = topTracks[i].toMap();
            const QString title = m.value(QStringLiteral("title")).toString();
            const QString artist = m.value(QStringLiteral("artist")).toString();
            const QString path = m.value(QStringLiteral("path")).toString();
            const int plays = playCount(path);
            text += QStringLiteral("%1. %2 — %3 (%4 plays)\n").arg(i + 1).arg(title, artist).arg(plays);
        }
    }
    if (auto* clipboard = QGuiApplication::clipboard()) {
        clipboard->setText(text);
    }
}

bool UserLibrary::exportListeningHistoryCsv(const QUrl& fileUrl, const QVariantList& trackMetadata) const {
    ensureLoaded();
    const QString localPath = fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString();
    if (localPath.isEmpty()) {
        return false;
    }

    QHash<QString, QVariantMap> metaByKey;
    metaByKey.reserve(trackMetadata.size());
    for (const QVariant& item : trackMetadata) {
        const QVariantMap m = item.toMap();
        const QString key = normalizeKey(m.value(QStringLiteral("path")).toString());
        if (!key.isEmpty()) {
            metaByKey.insert(key, m);
        }
    }

    struct HistoryRow {
        qint64 playedAtMs = 0;
        QString trackKey;
        std::size_t order = 0;
    };

    const UserState& s = state();
    std::vector<HistoryRow> rows;
    if (!s.playEvents.empty()) {
        rows.reserve(s.playEvents.size());
        for (std::size_t i = 0; i < s.playEvents.size(); ++i) {
            const PlayEventRecord& ev = s.playEvents[i];
            if (!ev.trackKey.isEmpty()) {
                rows.push_back({ev.playedAtMs, ev.trackKey, i});
            }
        }
    } else {
        rows.reserve(static_cast<std::size_t>(s.lastPlayedMs.size()));
        std::size_t idx = 0;
        for (auto it = s.lastPlayedMs.cbegin(); it != s.lastPlayedMs.cend(); ++it) {
            if (!it.key().isEmpty()) {
                rows.push_back({it.value(), it.key(), idx++});
            }
        }
    }

    std::sort(rows.begin(), rows.end(), [](const HistoryRow& a, const HistoryRow& b) {
        if (a.playedAtMs != b.playedAtMs) {
            return a.playedAtMs > b.playedAtMs;
        }
        return a.order > b.order;
    });

    auto csvEscape = [](const QString& value) {
        if (!value.contains(u',') && !value.contains(u'"') && !value.contains(u'\n') &&
            !value.contains(u'\r')) {
            return value;
        }
        QString escaped = value;
        escaped.replace(QStringLiteral("\""), QStringLiteral("\"\""));
        return QStringLiteral("\"") + escaped + QStringLiteral("\"");
    };

    QString outText;
    outText.reserve(static_cast<qsizetype>(rows.size()) * 96 + 64);
    outText += QStringLiteral("PlayedAtUTC,Title,Artist,PlayCount,Path\n");

    for (const HistoryRow& row : rows) {
        const QString ts = row.playedAtMs > 0
                               ? QDateTime::fromMSecsSinceEpoch(row.playedAtMs, QTimeZone(QTimeZone::UTC))
                                     .toString(Qt::ISODate)
                               : QString{};
        QString title;
        QString artist;
        QString displayPath = row.trackKey;

        const auto metaIt = metaByKey.constFind(row.trackKey);
        if (metaIt != metaByKey.constEnd()) {
            const QVariantMap& m = metaIt.value();
            title = m.value(QStringLiteral("title")).toString();
            artist = m.value(QStringLiteral("artist")).toString();
            const QString rawPath = m.value(QStringLiteral("path")).toString();
            if (!rawPath.isEmpty()) {
                displayPath = rawPath;
            }
        }
        const auto ovIt = s.trackMetaOverrides.constFind(row.trackKey);
        if (ovIt != s.trackMetaOverrides.constEnd()) {
            if (!ovIt->title.isEmpty()) {
                title = ovIt->title;
            }
            if (!ovIt->artist.isEmpty()) {
                artist = ovIt->artist;
            }
        }
        if (title.isEmpty()) {
            title = QFileInfo(displayPath).completeBaseName();
        }
        const int totalPlays = s.playCounts.value(row.trackKey, 0);
        outText += csvEscape(ts) + u',' + csvEscape(title) + u',' + csvEscape(artist) + u',' +
                   QString::number(totalPlays) + u',' + csvEscape(displayPath) + u'\n';
    }

    const QByteArray bytes = outText.toUtf8();
    QSaveFile out(localPath);
    if (!out.open(QIODevice::WriteOnly)) {
        return false;
    }
    if (out.write(bytes) != bytes.size()) {
        out.cancelWriting();
        return false;
    }
    return out.commit();
}

namespace {

QString parentAndFileTail(const QString& normKey) {
    const qsizetype lastSlash = normKey.lastIndexOf(u'/');
    if (lastSlash < 0) {
        return normKey;
    }
    const qsizetype prevSlash = normKey.lastIndexOf(u'/', lastSlash - 1);
    return prevSlash >= 0 ? normKey.mid(prevSlash + 1) : normKey;
}

QString fileNameTail(const QString& normKey) {
    const qsizetype lastSlash = normKey.lastIndexOf(u'/');
    return lastSlash >= 0 ? normKey.mid(lastSlash + 1) : normKey;
}

void insertUniqueCandidate(QHash<QString, QString>& map, const QString& tail, const QString& normPath) {
    if (tail.isEmpty()) {
        return;
    }
    const auto it = map.find(tail);
    if (it == map.end()) {
        map.insert(tail, normPath);
    } else if (it.value() != normPath) {
        it.value().clear();
    }
}

} // namespace

QVariantMap UserLibrary::relinkMissingTracks(const QStringList& libraryPaths) {
    ensureLoaded();
    QSet<QString> currentSet;
    QHash<QString, QString> byParentAndFile;
    QHash<QString, QString> byFileName;
    currentSet.reserve(libraryPaths.size());
    byParentAndFile.reserve(libraryPaths.size());
    byFileName.reserve(libraryPaths.size());

    for (const QString& raw : libraryPaths) {
        const QString norm = normalizeKey(raw);
        if (norm.isEmpty()) {
            continue;
        }
        currentSet.insert(norm);
        insertUniqueCandidate(byParentAndFile, parentAndFileTail(norm), norm);
        insertUniqueCandidate(byFileName, fileNameTail(norm), norm);
    }

    UserState& s = state();
    QSet<QString> trackedKeys;
    for (const QString& k : s.loved) {
        trackedKeys.insert(k);
    }
    for (auto it = s.playCounts.cbegin(); it != s.playCounts.cend(); ++it) {
        trackedKeys.insert(it.key());
    }
    for (auto it = s.lastPlayedMs.cbegin(); it != s.lastPlayedMs.cend(); ++it) {
        trackedKeys.insert(it.key());
    }
    for (auto it = s.lyricOffsetsMs.cbegin(); it != s.lyricOffsetsMs.cend(); ++it) {
        trackedKeys.insert(it.key());
    }
    for (auto it = s.customLyrics.cbegin(); it != s.customLyrics.cend(); ++it) {
        trackedKeys.insert(it.key());
    }
    for (const PlaylistRecord& pl : s.playlists) {
        for (const QString& k : pl.tracks) {
            trackedKeys.insert(k);
        }
    }
    for (auto it = s.trackPlayback.cbegin(); it != s.trackPlayback.cend(); ++it) {
        trackedKeys.insert(it.key());
    }
    for (auto it = s.trackMedia.cbegin(); it != s.trackMedia.cend(); ++it) {
        trackedKeys.insert(it.key());
    }
    for (auto it = s.trackRatings.cbegin(); it != s.trackRatings.cend(); ++it) {
        trackedKeys.insert(it.key());
    }
    for (auto it = s.trackMetaOverrides.cbegin(); it != s.trackMetaOverrides.cend(); ++it) {
        trackedKeys.insert(it.key());
    }
    for (auto it = s.trackTags.cbegin(); it != s.trackTags.cend(); ++it) {
        trackedKeys.insert(it.key());
    }
    for (auto it = s.trackBookmarks.cbegin(); it != s.trackBookmarks.cend(); ++it) {
        trackedKeys.insert(it.key());
    }
    for (auto it = s.trackKiai.cbegin(); it != s.trackKiai.cend(); ++it) {
        trackedKeys.insert(it.key());
    }

    QHash<QString, QString> remap;
    int missingCount = 0;
    for (const QString& oldKey : trackedKeys) {
        if (oldKey.isEmpty() || currentSet.contains(oldKey) || QFileInfo::exists(oldKey)) {
            continue;
        }
        QString candidate = byParentAndFile.value(parentAndFileTail(oldKey));
        if (candidate.isEmpty()) {
            candidate = byFileName.value(fileNameTail(oldKey));
        }
        if (!candidate.isEmpty() && candidate != oldKey) {
            remap.insert(oldKey, candidate);
        } else {
            ++missingCount;
        }
    }

    if (remap.isEmpty()) {
        return QVariantMap{{QStringLiteral("relinkedCount"), 0},
                           {QStringLiteral("missingCount"), missingCount}};
    }

    for (auto it = remap.cbegin(); it != remap.cend(); ++it) {
        const QString& oldKey = it.key();
        const QString& newKey = it.value();

        if (s.loved.remove(oldKey)) {
            s.loved.insert(newKey);
        }
        if (const auto cIt = s.playCounts.find(oldKey); cIt != s.playCounts.end()) {
            const int cnt = cIt.value();
            s.playCounts.erase(cIt);
            s.playCounts[newKey] += cnt;
        }
        if (const auto tIt = s.lastPlayedMs.find(oldKey); tIt != s.lastPlayedMs.end()) {
            const qint64 ts = tIt.value();
            s.lastPlayedMs.erase(tIt);
            s.lastPlayedMs[newKey] = std::max(s.lastPlayedMs.value(newKey, 0), ts);
        }
        if (const auto oIt = s.lyricOffsetsMs.find(oldKey); oIt != s.lyricOffsetsMs.end()) {
            const int off = oIt.value();
            s.lyricOffsetsMs.erase(oIt);
            if (!s.lyricOffsetsMs.contains(newKey)) {
                s.lyricOffsetsMs.insert(newKey, off);
            }
        }
        if (const auto lIt = s.customLyrics.find(oldKey); lIt != s.customLyrics.end()) {
            const QString lp = lIt.value();
            s.customLyrics.erase(lIt);
            if (!s.customLyrics.contains(newKey)) {
                s.customLyrics.insert(newKey, lp);
            }
        }
        if (const auto pIt = s.trackPlayback.find(oldKey); pIt != s.trackPlayback.end()) {
            const TrackPlaybackRecord pb = pIt.value();
            s.trackPlayback.erase(pIt);
            if (!s.trackPlayback.contains(newKey)) {
                s.trackPlayback.insert(newKey, pb);
            }
        }
        if (const auto mIt = s.trackMedia.find(oldKey); mIt != s.trackMedia.end()) {
            const TrackMediaRecord med = mIt.value();
            s.trackMedia.erase(mIt);
            if (!s.trackMedia.contains(newKey)) {
                s.trackMedia.insert(newKey, med);
            }
        }
        if (const auto rIt = s.trackRatings.find(oldKey); rIt != s.trackRatings.end()) {
            const int stars = rIt.value();
            s.trackRatings.erase(rIt);
            if (!s.trackRatings.contains(newKey)) {
                s.trackRatings.insert(newKey, stars);
            }
        }
        if (const auto moIt = s.trackMetaOverrides.find(oldKey); moIt != s.trackMetaOverrides.end()) {
            const TrackMetaOverrideData ov = moIt.value();
            s.trackMetaOverrides.erase(moIt);
            if (!s.trackMetaOverrides.contains(newKey)) {
                s.trackMetaOverrides.insert(newKey, ov);
            }
        }
        if (const auto tgIt = s.trackTags.find(oldKey); tgIt != s.trackTags.end()) {
            const QStringList tags = tgIt.value();
            s.trackTags.erase(tgIt);
            QStringList& dst = s.trackTags[newKey];
            for (const QString& t : tags) {
                if (!dst.contains(t)) {
                    dst.append(t);
                }
            }
            dst.sort();
        }
        if (const auto bmIt = s.trackBookmarks.find(oldKey); bmIt != s.trackBookmarks.end()) {
            const auto bms = bmIt.value();
            s.trackBookmarks.erase(bmIt);
            auto& dst = s.trackBookmarks[newKey];
            for (const auto& bm : bms) {
                dst.push_back(bm);
            }
            std::sort(dst.begin(), dst.end(),
                      [](const auto& a, const auto& b) { return a.positionSec < b.positionSec; });
        }
        if (const auto kiIt = s.trackKiai.find(oldKey); kiIt != s.trackKiai.end()) {
            const auto ivs = kiIt.value();
            s.trackKiai.erase(kiIt);
            auto& dst = s.trackKiai[newKey];
            for (const auto& iv : ivs) {
                dst.push_back(iv);
            }
            normalizeKiaiRecords(dst);
        }
    }

    for (PlaylistRecord& pl : s.playlists) {
        QStringList rebuilt;
        rebuilt.reserve(pl.tracks.size());
        QSet<QString> seen;
        for (const QString& key : pl.tracks) {
            const QString mapped = remap.value(key, key);
            if (!seen.contains(mapped)) {
                seen.insert(mapped);
                rebuilt.push_back(mapped);
            }
        }
        pl.tracks = std::move(rebuilt);
    }
    for (PlayEventRecord& ev : s.playEvents) {
        ev.trackKey = remap.value(ev.trackKey, ev.trackKey);
    }

    saveState();
    ++m_revision;
    emit lovedChanged();
    emit playCountChanged();
    emit playlistsChanged();
    emit metadataOverridesChanged();
    return QVariantMap{{QStringLiteral("relinkedCount"), static_cast<int>(remap.size())},
                       {QStringLiteral("missingCount"), missingCount}};
}

} // namespace opus::ui
