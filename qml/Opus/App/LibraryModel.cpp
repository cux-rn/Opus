// SPDX-License-Identifier: GPL-3.0-or-later
#include "LibraryModel.h"

#include "AppSettings.h"
#include "Fonts.h"
#include "UserLibrary.h"
#include "opus/audio/AudioHash.h"
#include "opus/audio/BeatGridEstimator.h"
#include "opus/audio/LoudnessAnalyzer.h"
#include "opus/audio/Tags.h"
#include "opus/library/Catalog.h"
#include "opus/library/HealthReportExporter.h"
#include "opus/library/LibraryDatabase.h"
#include "opus/library/SearchText.h"
#include "opus/library/SmartQuery.h"
#include "opus/lyrics/LrcParser.h"
#include "opus/sources/OsuCollectionParser.h"
#include "opus/sources/OsuDbParser.h"
#include "opus/sources/OsuLazerScanner.h"
#include "opus/sources/SongsFolderScanner.h"

#include <QtCore/QCollator>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtCore/QSet>
#include <QtCore/QSettings>
#include <QtCore/QStandardPaths>
#include <QtCore/QStorageInfo>
#include <QtCore/QThreadPool>
#include <QtCore/QTimer>
#include <QtCore/QUuid>
#include <QtCore/QVariantMap>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <filesystem>
#include <map>
#include <mutex>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace opus::ui {

namespace {

constexpr int kLegacyCacheVersion = 4;
constexpr int kRescanDelayMs = 2000;
constexpr int kWatchDebounceMs = 2000;
constexpr int kMaxWatchedDirs = 256;

std::filesystem::path toPath(const QString& path) {
    return std::filesystem::path(path.toStdWString());
}

QString fromPath(const std::filesystem::path& path) {
    return QDir::fromNativeSeparators(QString::fromStdWString(path.wstring()));
}

QString fromUtf8(const std::string& text) {
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

std::string toUtf8(const QString& text) {
    const QByteArray bytes = text.toUtf8();
    return {bytes.constData(), static_cast<std::size_t>(bytes.size())};
}

std::string normalizePathUtf8(const std::filesystem::path& path) {
    const std::u8string u8 = path.u8string();
    std::string out(u8.begin(), u8.end());
    for (char& c : out) {
        if (c == '\\') {
            c = '/';
        } else if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    while (out.size() > 3 && out.back() == '/') {
        out.pop_back();
    }
    return out;
}

std::string normalizePathString(const QString& path) {
    QString norm = QDir::fromNativeSeparators(path).trimmed().toLower();
    while (norm.size() > 3 && norm.endsWith(u'/')) {
        norm.chop(1);
    }
    return toUtf8(norm);
}

QString settingsFile() {
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) +
           QStringLiteral("/settings.ini");
}

QString legacyCacheFile() {
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/library.json");
}

std::filesystem::path libraryDbPathForProfile(const QString& profileId) {
    const QString path = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QLatin1Char('/') +
                         LibraryModel::profileDbFileName(profileId);
    return toPath(path);
}

QString chartFoldersKey(const QString& profileId) {
    return (profileId.isEmpty() || profileId == QLatin1String("default"))
               ? QStringLiteral("library/chartFolders")
               : QStringLiteral("library/profile_%1_chartFolders").arg(profileId);
}

QString musicFoldersKey(const QString& profileId) {
    return (profileId.isEmpty() || profileId == QLatin1String("default"))
               ? QStringLiteral("library/musicFolders")
               : QStringLiteral("library/profile_%1_musicFolders").arg(profileId);
}

std::vector<LibraryModel::LibraryProfile> loadProfilesFromSettings(const QSettings& settings) {
    std::vector<LibraryModel::LibraryProfile> out;
    out.push_back({QStringLiteral("default"), QStringLiteral("Default")});
    const QStringList ids = settings.value(QStringLiteral("library/profileIds")).toStringList();
    QSet<QString> seen{QStringLiteral("default")};
    for (const QString& rawId : ids) {
        const QString id = rawId.trimmed();
        if (id.isEmpty() || seen.contains(id)) {
            continue;
        }
        seen.insert(id);
        const QString name =
            settings.value(QStringLiteral("library/profile_%1_name").arg(id)).toString().trimmed();
        out.push_back({id, name.isEmpty() ? id : name});
    }
    return out;
}

/// A rhythm-game songs folder holds chart folders: some subfolder has a .osu or .mc file within
/// two levels (Malody keeps charts in <set>/0/), or it is an osu! lazer data folder (`client.realm`
/// + `files/` or `storage.ini`). Looks at the first 200 subfolders only.
bool isChartFolder(const QString& folder) {
    if (sources::resolveOsuLazerRoot(toPath(folder)).has_value()) {
        return true;
    }
    std::error_code ec;
    int looked = 0;
    for (const auto& set : std::filesystem::directory_iterator(toPath(folder), ec)) {
        std::error_code typeError;
        if (!set.is_directory(typeError)) {
            continue;
        }
        if (++looked > 200) {
            break;
        }
        std::error_code walkError;
        for (auto it = std::filesystem::recursive_directory_iterator(set.path(), walkError);
             !walkError && it != std::filesystem::recursive_directory_iterator(); it.increment(walkError)) {
            if (it.depth() > 2) {
                it.disable_recursion_pending();
            }
            const auto ext = it->path().extension();
            if (ext == ".osu" || ext == ".mc" || ext == ".sm" || ext == ".ssc" || ext == ".qua" ||
                ext == ".tja") {
                return true;
            }
        }
    }
    return false;
}

/// osu! and Malody song folders in the places installers put them.
QStringList rhythmGameCandidates() {
    QStringList roots;
    for (const QStorageInfo& volume : QStorageInfo::mountedVolumes()) {
        if (volume.isValid() && volume.isReady()) {
            roots << volume.rootPath();
        }
    }
    QStringList candidates;
    const QString localAppData = QDir::fromNativeSeparators(qEnvironmentVariable("LOCALAPPDATA"));
    if (!localAppData.isEmpty()) {
        candidates << localAppData + QStringLiteral("/osu!/Songs")
                   << localAppData + QStringLiteral("/GeometryDash");
    }
    for (QString root : roots) {
        if (!root.endsWith(u'/')) {
            root += u'/';
        }
        candidates << root + QStringLiteral("osu!/Songs") << root + QStringLiteral("Games/osu!/Songs")
                   << root + QStringLiteral("Malody/beatmap") << root + QStringLiteral("Games/Malody/beatmap")
                   << root + QStringLiteral("StepMania 5/Songs")
                   << root + QStringLiteral("Games/StepMania 5/Songs")
                   << root + QStringLiteral("Etterna/Songs") << root + QStringLiteral("ITGmania/Songs")
                   << root + QStringLiteral("Program Files (x86)/Steam/steamapps/common/Quaver/Songs")
                   << root + QStringLiteral("SteamLibrary/steamapps/common/Quaver/Songs")
                   << root + QStringLiteral("Quaver/Songs") << root + QStringLiteral("OpenTaiko/Songs")
                   << root + QStringLiteral("TJAPlayer3/Songs")
                   << root +
                          QStringLiteral("Program Files (x86)/Steam/steamapps/common/Geometry Dash/Resources")
                   << root + QStringLiteral("SteamLibrary/steamapps/common/Geometry Dash/Resources");
    }
    QStringList found;
    auto addFound = [&found](const QString& path) {
        if (!path.isEmpty() && !found.contains(path, Qt::CaseInsensitive)) {
            found << path;
        }
    };
    // osu! lazer stores its data dir in %APPDATA%/osu (or redirects via storage.ini -> FullPath).
    const QString appData = QDir::fromNativeSeparators(qEnvironmentVariable("APPDATA"));
    if (!appData.isEmpty()) {
        if (const auto lazerRoot = sources::resolveOsuLazerRoot(toPath(appData + QStringLiteral("/osu")))) {
            addFound(fromPath(*lazerRoot));
        }
    }
    for (QString root : roots) {
        if (!root.endsWith(u'/')) {
            root += u'/';
        }
        for (const QString& sub : {QStringLiteral("osu!lazer"), QStringLiteral("Games/osu!lazer")}) {
            if (const auto lazerRoot = sources::resolveOsuLazerRoot(toPath(root + sub))) {
                addFound(fromPath(*lazerRoot));
            }
        }
    }
    for (const QString& candidate : candidates) {
        if (QFileInfo(candidate).isDir()) {
            addFound(candidate);
        }
    }
    return found;
}

LibraryModel::Entry toEntry(const library::Song& song) {
    LibraryModel::Entry e;
    e.title = fromUtf8(song.title);
    e.artist = fromUtf8(song.artist);
    e.album = fromUtf8(song.album);
    e.mapper = fromUtf8(song.mapper);
    e.path = fromPath(song.audio);
    e.parentDir = fromPath(song.audio.parent_path());
    switch (song.source) {
    case library::SongSource::Osu:
        e.source = QStringLiteral("osu");
        break;
    case library::SongSource::OsuLazer:
        e.source = QStringLiteral("lazer");
        break;
    case library::SongSource::Malody:
        e.source = QStringLiteral("malody");
        break;
    case library::SongSource::StepMania:
        e.source = QStringLiteral("stepmania");
        break;
    case library::SongSource::Quaver:
        e.source = QStringLiteral("quaver");
        break;
    case library::SongSource::Taiko:
        e.source = QStringLiteral("taiko");
        break;
    case library::SongSource::GeometryDash:
        e.source = QStringLiteral("gd");
        break;
    case library::SongSource::Folder:
        e.source = QStringLiteral("folder");
        break;
    }
    if (!song.artwork.empty()) {
        e.artwork = fromPath(song.artwork);
    } else if (song.embeddedArtwork) {
        e.artwork = e.path;
        e.embeddedArtwork = true;
    }
    e.bpm = song.bpm;
    e.starRating = song.starRating;
    e.gameMode = song.gameMode;
    e.previewTimeMs = song.previewTimeMs;
    e.originSource = fromUtf8(song.originSource);
    e.beatmapTags = fromUtf8(song.beatmapTags);
    e.duration = song.durationSeconds;
    e.cueStart = song.cueStartSeconds;
    e.cueEnd = song.cueEndSeconds;
    e.trackNumber = song.trackNumber;
    e.discNumber = song.discNumber;
    e.speedVersions = song.speedVersions;
    e.hasVideo = song.hasVideo;
    if (!song.video.empty()) {
        e.videoPath = fromPath(song.video);
        e.videoOffsetMs = song.videoOffsetMs;
    }
    if (!song.storyboard.empty()) {
        e.storyboardPath = fromPath(song.storyboard);
    }
    e.addedAt = song.addedAt;
    e.fileMtime = song.fileMtime;
    e.fileSize = song.fileSize;
    e.beatmapHashes.reserve(static_cast<qsizetype>(song.beatmapHashes.size()));
    for (const std::string& hash : song.beatmapHashes) {
        e.beatmapHashes.append(fromUtf8(hash));
    }
    std::string searchKey = library::buildSearchKey(song.title, song.artist, song.album, song.mapper,
                                                    song.altTitle, song.altArtist);
    auto appendSearchMeta = [&](const std::string& raw, std::string& phoneticOut) {
        if (raw.empty()) {
            return;
        }
        const std::string norm = library::normalizeSearchText(raw);
        if (!norm.empty()) {
            if (!searchKey.empty()) {
                searchKey.push_back(' ');
            }
            searchKey.append(norm);
            if (!phoneticOut.empty()) {
                phoneticOut.push_back(' ');
            }
            phoneticOut.append(norm);
        }
        const std::string ph = library::toPhoneticTokens(raw);
        if (!ph.empty()) {
            if (!searchKey.empty()) {
                searchKey.push_back(' ');
            }
            searchKey.append(ph);
            if (!phoneticOut.empty()) {
                phoneticOut.push_back(' ');
            }
            phoneticOut.append(ph);
        }
    };
    std::string phonetic = library::toPhoneticTokens(song.title);
    if (const std::string p = library::toPhoneticTokens(song.artist); !p.empty()) {
        if (!phonetic.empty()) {
            phonetic.push_back(' ');
        }
        phonetic.append(p);
    }
    if (const std::string p = library::toPhoneticTokens(song.album); !p.empty()) {
        if (!phonetic.empty()) {
            phonetic.push_back(' ');
        }
        phonetic.append(p);
    }
    if (!song.altTitle.empty()) {
        if (!phonetic.empty()) {
            phonetic.push_back(' ');
        }
        phonetic.append(library::normalizeSearchText(song.altTitle));
    }
    if (!song.altArtist.empty()) {
        if (!phonetic.empty()) {
            phonetic.push_back(' ');
        }
        phonetic.append(library::normalizeSearchText(song.altArtist));
    }
    appendSearchMeta(song.originSource, phonetic);
    appendSearchMeta(song.beatmapTags, phonetic);
    e.searchKey = fromUtf8(searchKey);
    e.phonetic = fromUtf8(phonetic);
    return e;
}

library::TrackRecord toRecord(const LibraryModel::Entry& e) {
    library::TrackRecord r;
    r.path = toUtf8(e.path);
    r.normPath = normalizePathString(e.path);
    if (e.cueStart > 0.0 || e.cueEnd >= 0.0) {
        r.normPath += "#cue=" + std::to_string(e.trackNumber) + "@" +
                      std::to_string(static_cast<std::int64_t>(std::llround(e.cueStart * 1000.0)));
    }
    r.parentDir = normalizePathString(e.parentDir.isEmpty() ? QFileInfo(e.path).path() : e.parentDir);
    r.title = toUtf8(e.title);
    r.artist = toUtf8(e.artist);
    r.album = toUtf8(e.album);
    r.mapper = toUtf8(e.mapper);
    r.source = toUtf8(e.source);
    r.searchKey = toUtf8(e.searchKey);
    r.phonetic = toUtf8(e.phonetic);
    r.artwork = toUtf8(e.artwork);
    r.embeddedArtwork = e.embeddedArtwork;
    r.bpm = e.bpm;
    r.duration = e.duration;
    r.cueStart = e.cueStart;
    r.cueEnd = e.cueEnd;
    r.trackNumber = e.trackNumber;
    r.discNumber = e.discNumber;
    r.speedVersions = e.speedVersions;
    r.hasVideo = e.hasVideo;
    r.videoPath = toUtf8(e.videoPath);
    r.videoOffsetMs = e.videoOffsetMs;
    r.storyboardPath = toUtf8(e.storyboardPath);
    r.addedAt = e.addedAt;
    r.fileMtime = e.fileMtime;
    r.fileSize = e.fileSize;
    r.starRating = e.starRating;
    r.gameMode = e.gameMode;
    r.previewTimeMs = e.previewTimeMs;
    r.originSource = toUtf8(e.originSource);
    r.beatmapTags = toUtf8(e.beatmapTags);
    r.beatmapHashes.reserve(static_cast<std::size_t>(e.beatmapHashes.size()));
    for (const QString& h : e.beatmapHashes) {
        r.beatmapHashes.push_back(toUtf8(h));
    }
    return r;
}

LibraryModel::Entry fromRecord(const library::TrackRecord& r) {
    LibraryModel::Entry e;
    e.title = fromUtf8(r.title);
    e.artist = fromUtf8(r.artist);
    e.album = fromUtf8(r.album);
    e.mapper = fromUtf8(r.mapper);
    e.path = fromUtf8(r.path);
    e.parentDir = fromUtf8(r.parentDir);
    e.source = fromUtf8(r.source);
    e.searchKey = fromUtf8(r.searchKey);
    e.phonetic = fromUtf8(r.phonetic);
    e.artwork = fromUtf8(r.artwork);
    e.embeddedArtwork = r.embeddedArtwork;
    e.bpm = r.bpm;
    e.duration = r.duration;
    e.cueStart = r.cueStart;
    e.cueEnd = r.cueEnd;
    e.trackNumber = r.trackNumber;
    e.discNumber = r.discNumber;
    e.speedVersions = r.speedVersions;
    e.hasVideo = r.hasVideo;
    e.videoPath = fromUtf8(r.videoPath);
    e.videoOffsetMs = r.videoOffsetMs;
    e.storyboardPath = fromUtf8(r.storyboardPath);
    e.addedAt = r.addedAt;
    e.fileMtime = r.fileMtime;
    e.fileSize = r.fileSize;
    e.starRating = r.starRating;
    e.gameMode = r.gameMode;
    e.previewTimeMs = r.previewTimeMs;
    e.originSource = fromUtf8(r.originSource);
    e.beatmapTags = fromUtf8(r.beatmapTags);
    e.beatmapHashes.reserve(static_cast<qsizetype>(r.beatmapHashes.size()));
    for (const std::string& h : r.beatmapHashes) {
        e.beatmapHashes.append(fromUtf8(h));
    }
    return e;
}

library::Song songFromRecord(const library::TrackRecord& r) {
    library::Song s;
    s.audio = toPath(fromUtf8(r.path));
    s.title = r.title;
    s.artist = r.artist;
    s.album = r.album;
    s.mapper = r.mapper;
    if (r.source == "osu") {
        s.source = library::SongSource::Osu;
    } else if (r.source == "lazer") {
        s.source = library::SongSource::OsuLazer;
    } else if (r.source == "malody") {
        s.source = library::SongSource::Malody;
    } else if (r.source == "stepmania") {
        s.source = library::SongSource::StepMania;
    } else if (r.source == "quaver") {
        s.source = library::SongSource::Quaver;
    } else if (r.source == "taiko") {
        s.source = library::SongSource::Taiko;
    } else if (r.source == "gd") {
        s.source = library::SongSource::GeometryDash;
    } else {
        s.source = library::SongSource::Folder;
    }
    if (!r.embeddedArtwork && !r.artwork.empty()) {
        s.artwork = toPath(fromUtf8(r.artwork));
    }
    s.embeddedArtwork = r.embeddedArtwork;
    s.bpm = r.bpm;
    s.durationSeconds = r.duration;
    s.cueStartSeconds = r.cueStart;
    s.cueEndSeconds = r.cueEnd;
    s.trackNumber = r.trackNumber;
    s.discNumber = r.discNumber;
    s.speedVersions = r.speedVersions;
    s.hasVideo = r.hasVideo;
    if (!r.videoPath.empty()) {
        s.video = toPath(fromUtf8(r.videoPath));
        s.videoOffsetMs = r.videoOffsetMs;
    }
    if (!r.storyboardPath.empty()) {
        s.storyboard = toPath(fromUtf8(r.storyboardPath));
        s.hasStoryboard = true;
    }
    s.addedAt = r.addedAt;
    s.fileMtime = r.fileMtime;
    s.fileSize = r.fileSize;
    s.starRating = r.starRating;
    s.gameMode = r.gameMode;
    s.previewTimeMs = r.previewTimeMs;
    s.originSource = r.originSource;
    s.beatmapTags = r.beatmapTags;
    s.beatmapHashes = r.beatmapHashes;
    return s;
}

LibraryModel::Entry fromLegacyJson(const QJsonObject& o) {
    LibraryModel::Entry e;
    e.title = o.value(QStringLiteral("t")).toString();
    e.artist = o.value(QStringLiteral("a")).toString();
    e.album = o.value(QStringLiteral("al")).toString();
    e.mapper = o.value(QStringLiteral("m")).toString();
    e.path = o.value(QStringLiteral("p")).toString();
    e.parentDir = QDir::fromNativeSeparators(QFileInfo(e.path).path());
    e.source = o.value(QStringLiteral("s")).toString();
    e.artwork = o.value(QStringLiteral("w")).toString();
    e.embeddedArtwork = o.value(QStringLiteral("we")).toBool();
    e.bpm = o.value(QStringLiteral("b")).toDouble();
    e.duration = o.value(QStringLiteral("d")).toDouble();
    e.trackNumber = o.value(QStringLiteral("tn")).toInt();
    e.discNumber = o.value(QStringLiteral("dn")).toInt();
    e.speedVersions = o.value(QStringLiteral("v")).toInt();
    e.hasVideo = o.value(QStringLiteral("vid")).toBool();
    e.addedAt = static_cast<std::int64_t>(o.value(QStringLiteral("at")).toDouble());
    const QJsonArray hashes = o.value(QStringLiteral("h")).toArray();
    e.beatmapHashes.reserve(hashes.size());
    for (const QJsonValue& h : hashes) {
        e.beatmapHashes.append(h.toString());
    }
    // Enrich legacy entries with Pinyin + Kana-Romaji immediately on migration.
    const std::string legacyKey = toUtf8(o.value(QStringLiteral("k")).toString());
    const std::string built =
        library::buildSearchKey(toUtf8(e.title), toUtf8(e.artist), toUtf8(e.album), toUtf8(e.mapper));
    e.searchKey = fromUtf8(built.empty() ? legacyKey : (built + " " + legacyKey));
    e.phonetic = fromUtf8(library::toPhoneticTokens(toUtf8(e.title + u' ' + e.artist + u' ' + e.album)));
    return e;
}

void sortForDisplay(std::vector<LibraryModel::Entry>& entries) {
    QCollator collator;
    collator.setNumericMode(true);
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    std::stable_sort(entries.begin(), entries.end(), [&](const auto& a, const auto& b) {
        const int byTitle = collator.compare(a.title, b.title);
        return byTitle != 0 ? byTitle < 0 : collator.compare(a.artist, b.artist) < 0;
    });
}

std::vector<LibraryModel::Entry> readInitialCatalog(const QString& profileId) {
    if (auto db = library::LibraryDatabase::open(libraryDbPathForProfile(profileId))) {
        if (auto rows = db->loadAll(); rows && !rows->empty()) {
            std::vector<LibraryModel::Entry> entries;
            entries.reserve(rows->size());
            for (const library::TrackRecord& r : *rows) {
                entries.push_back(fromRecord(r));
            }
            return entries;
        }
    }
    if (!profileId.isEmpty() && profileId != QLatin1String("default")) {
        return {};
    }
    // One-time read-only fallback from legacy library.json until the first SQLite scan finishes.
    QFile file(legacyCacheFile());
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    if (root.value(QStringLiteral("version")).toInt() != kLegacyCacheVersion) {
        return {};
    }
    std::vector<LibraryModel::Entry> entries;
    const QJsonArray array = root.value(QStringLiteral("entries")).toArray();
    entries.reserve(static_cast<std::size_t>(array.size()));
    for (const QJsonValue& v : array) {
        entries.push_back(fromLegacyJson(v.toObject()));
    }
    return entries;
}

void writeCatalogToDb(const std::filesystem::path& dbPath, const std::vector<LibraryModel::Entry>& entries,
                      const std::unordered_map<std::string, std::int64_t>& folderMtimes) {
    auto db = library::LibraryDatabase::open(dbPath);
    if (!db) {
        return;
    }
    std::vector<library::TrackRecord> records;
    records.reserve(entries.size());
    for (const LibraryModel::Entry& e : entries) {
        records.push_back(toRecord(e));
    }
    (void)db->replaceAll(records, folderMtimes);
}

struct Folders {
    QStringList charts;
    QStringList music;
};

using RawOsuCollections = std::vector<std::pair<QString, QStringList>>;

/// Enriches scanned osu! tracks with exact NoMod Star Rating & mode from osu! stable's `osu!.db`
/// and osu! lazer's `client.realm` (strictly read-only, matched by beatmap MD5).
void enrichOsuStarRatings(const QStringList& chartFolders, std::vector<LibraryModel::Entry>& entries) {
    std::unordered_map<std::string, double> srByMd5;
    std::unordered_map<std::string, int> modeByMd5;
    for (const QString& folder : chartFolders) {
        const std::filesystem::path folderPath = toPath(folder);
        if (const auto lazerRoot = sources::resolveOsuLazerRoot(folderPath)) {
            if (auto srs = sources::readOsuLazerStarRatings(*lazerRoot)) {
                for (const auto& [md5, sr] : *srs) {
                    if (sr > srByMd5[md5]) {
                        srByMd5[md5] = sr;
                    }
                }
            }
        } else {
            if (auto db = sources::readOsuDb(folderPath.parent_path() / "osu!.db")) {
                for (const auto& [md5, info] : *db) {
                    if (info.starRating > srByMd5[md5]) {
                        srByMd5[md5] = info.starRating;
                    }
                    if (info.mode >= 0) {
                        modeByMd5.emplace(md5, info.mode);
                    }
                }
            }
        }
    }
    if (srByMd5.empty() && modeByMd5.empty()) {
        return;
    }
    for (LibraryModel::Entry& e : entries) {
        if (e.beatmapHashes.isEmpty()) {
            continue;
        }
        double bestSr = e.starRating;
        for (const QString& rawHash : e.beatmapHashes) {
            const std::string key = toUtf8(rawHash.trimmed().toLower());
            if (const auto it = srByMd5.find(key); it != srByMd5.end() && it->second > bestSr) {
                bestSr = it->second;
            }
            if (e.gameMode < 0) {
                if (const auto mIt = modeByMd5.find(key); mIt != modeByMd5.end()) {
                    e.gameMode = mIt->second;
                }
            }
        }
        e.starRating = bestSr;
    }
}

/// Reads osu! stable's collection.db and osu! lazer's client.realm collections (strictly read-only).
RawOsuCollections readCollectionsForFolders(const QStringList& chartFolders) {
    RawOsuCollections result;
    QSet<QString> seenNames;
    for (const QString& folder : chartFolders) {
        const std::filesystem::path folderPath = toPath(folder);
        const auto lazerRoot = sources::resolveOsuLazerRoot(folderPath);
        const auto parsed = lazerRoot
                                ? sources::readOsuLazerCollections(*lazerRoot)
                                : sources::readOsuCollections(folderPath.parent_path() / "collection.db");
        if (!parsed) {
            continue;
        }
        for (const sources::OsuCollection& col : parsed->collections) {
            const QString name = fromUtf8(col.name).trimmed();
            if (name.isEmpty() || seenNames.contains(name)) {
                continue;
            }
            seenNames.insert(name);
            QStringList hashes;
            hashes.reserve(static_cast<qsizetype>(col.beatmaps.size()));
            for (const std::string& h : col.beatmaps) {
                hashes.append(fromUtf8(h));
            }
            result.emplace_back(name, std::move(hashes));
        }
    }
    return result;
}

QString normalizeTrackKey(const QString& path) {
    return QDir::fromNativeSeparators(path).trimmed().toCaseFolded();
}

} // namespace

LibraryModel::LibraryModel(QObject* parent)
    : QAbstractListModel(parent) {
    m_watchDebounce.setSingleShot(true);
    m_watchDebounce.setInterval(kWatchDebounceMs);
    connect(&m_watchDebounce, &QTimer::timeout, this, &LibraryModel::rescan);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this,
            [this](const QString&) { m_watchDebounce.start(); });

    // Settings, SQLite library.db and (on the very first start) folder detection all touch the
    // disk, so they run on a worker; the window shows its first frame meanwhile.
    m_profiles = {{QStringLiteral("default"), QStringLiteral("Default")}};
    const std::uint64_t startEpoch = m_profileEpoch;
    m_scanThread = QThread::create([this, startEpoch] {
        QSettings settings(settingsFile(), QSettings::IniFormat);
        std::vector<LibraryProfile> loadedProfiles = loadProfilesFromSettings(settings);
        QString activeId = settings.value(QStringLiteral("library/activeProfile"), QStringLiteral("default"))
                               .toString()
                               .trimmed();
        const bool validActive = std::any_of(loadedProfiles.begin(), loadedProfiles.end(),
                                             [&](const LibraryProfile& p) { return p.id == activeId; });
        if (!validActive) {
            activeId = QStringLiteral("default");
        }
        Folders folders{settings.value(chartFoldersKey(activeId)).toStringList(),
                        settings.value(musicFoldersKey(activeId)).toStringList()};
        const bool savedHideDuplicates =
            settings.value(QStringLiteral("library/hideDuplicates"), false).toBool();
        const bool firstStart = activeId == QLatin1String("default") &&
                                !settings.value(QStringLiteral("library/configured")).toBool();
        if (firstStart) {
            folders.charts = rhythmGameCandidates();
            const QString music = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
            if (QFileInfo(music).isDir()) {
                folders.music << QDir::fromNativeSeparators(music);
            }
        }
        std::vector<Entry> cached = readInitialCatalog(activeId);
        RawOsuCollections rawCollections = readCollectionsForFolders(folders.charts);
        QMetaObject::invokeMethod(
            this,
            [this, startEpoch, activeId, loadedProfiles = std::move(loadedProfiles), folders,
             savedHideDuplicates, firstStart, cached = std::move(cached),
             rawCollections = std::move(rawCollections)]() mutable {
                auto deliver = [this, startEpoch, activeId, loadedProfiles = std::move(loadedProfiles),
                                folders, savedHideDuplicates, firstStart, cached = std::move(cached),
                                rawCollections = std::move(rawCollections)]() mutable {
                    if (m_profileEpoch != startEpoch) {
                        return;
                    }
                    m_profiles = std::move(loadedProfiles);
                    m_activeProfile = activeId;
                    m_chartFolders = folders.charts;
                    m_musicFolders = folders.music;
                    if (m_hideDuplicates != savedHideDuplicates) {
                        m_hideDuplicates = savedHideDuplicates;
                        emit hideDuplicatesChanged();
                    }
                    if (firstStart) {
                        saveSettings();
                    }
                    // Defer filesystem watcher registration so startup disk stat calls never block UI.
                    QTimer::singleShot(400, this, &LibraryModel::updateWatchedFolders);
                    emit profilesChanged();
                    emit foldersChanged();
                    const bool haveList = !cached.empty();
                    m_rawOsuCollections = std::move(rawCollections);
                    applyEntries(std::move(cached));
                    if (haveList) {
                        // The cached list is on screen: refresh it once startup is over, so the scan's
                        // disk and CPU load never competes with the first frame.
                        QTimer::singleShot(kRescanDelayMs, this, &LibraryModel::rescan);
                    } else {
                        m_rescanPending = true; // nothing to show yet: scan as soon as possible
                    }
                };
                if (m_firstFrameRendered) {
                    deliver();
                } else {
                    m_pendingInitialDelivery =
                        [fn = std::make_shared<decltype(deliver)>(std::move(deliver))]() mutable {
                            (*fn)();
                        };
                    // Safety fallback when LibraryModel is hosted without Main.qml / StartupProbe.
                    QTimer::singleShot(500, this, &LibraryModel::notifyFirstFrameRendered);
                }
            },
            Qt::QueuedConnection);
    });
    connect(m_scanThread, &QThread::finished, this, [this] {
        m_scanThread->deleteLater();
        m_scanThread = nullptr;
        if (m_rescanPending) {
            rescan();
        } else {
            emit scanningChanged();
        }
    });
    m_scanThread->start(QThread::LowPriority);
}

LibraryModel::~LibraryModel() {
    m_cancel->store(true);
    if (m_loudnessCancel) {
        m_loudnessCancel->store(true, std::memory_order_relaxed);
    }
    if (m_audioHashCancel) {
        m_audioHashCancel->store(true, std::memory_order_relaxed);
    }
    if (m_beatGridCancel) {
        m_beatGridCancel->store(true, std::memory_order_relaxed);
    }
    if (m_scanThread) {
        m_scanThread->wait();
    }
    if (m_loudnessThread) {
        m_loudnessThread->wait();
    }
    if (m_audioHashThread) {
        m_audioHashThread->wait();
    }
    if (m_beatGridThread) {
        m_beatGridThread->wait();
    }
}

int LibraryModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : count();
}

const LibraryModel::Entry& LibraryModel::visibleEntryAt(int idx) const {
    const auto u = static_cast<std::size_t>(idx);
    if (u < m_entries.size()) {
        return m_entries[u];
    }
    return m_syntheticOnlineEntries[u - m_entries.size()];
}

QVariant LibraryModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() >= count()) {
        return {};
    }
    const Entry& e = visibleEntryAt(m_visible[static_cast<std::size_t>(index.row())]);
    switch (role) {
    case TitleRole:
        return e.title;
    case ArtistRole:
        return e.artist;
    case AlbumRole:
        return e.album;
    case SourceRole:
        return e.source;
    case ArtworkRole:
        return artworkUrl(e);
    case MapperRole:
        return e.mapper;
    case BpmRole:
        return e.bpm;
    case SpeedVersionsRole:
        return e.speedVersions;
    case HasVideoRole:
        return e.hasVideo;
    case DurationRole:
        return e.duration;
    case TitleFontRole:
        return design::Fonts::familyForText(e.title);
    case ArtistFontRole:
        return design::Fonts::familyForText(e.artist);
    case PathRole:
        return e.path;
    case StarRatingRole:
        return e.starRating;
    case GameModeRole:
        return e.gameMode;
    default:
        return {};
    }
}

QHash<int, QByteArray> LibraryModel::roleNames() const {
    return {{TitleRole, "title"},
            {ArtistRole, "artist"},
            {AlbumRole, "album"},
            {SourceRole, "source"},
            {ArtworkRole, "artwork"},
            {MapperRole, "mapper"},
            {BpmRole, "bpm"},
            {SpeedVersionsRole, "speedVersions"},
            {HasVideoRole, "hasVideo"},
            {DurationRole, "duration"},
            {TitleFontRole, "titleFont"},
            {ArtistFontRole, "artistFont"},
            {PathRole, "path"},
            {StarRatingRole, "starRating"},
            {GameModeRole, "gameMode"}};
}

bool isLosslessPath(const QString& path) {
    const QString lower = path.toLower();
    return lower.endsWith(QLatin1String(".flac")) || lower.endsWith(QLatin1String(".wav")) ||
           lower.endsWith(QLatin1String(".wv")) || lower.endsWith(QLatin1String(".ape")) ||
           lower.endsWith(QLatin1String(".aiff")) || lower.endsWith(QLatin1String(".aif")) ||
           lower.endsWith(QLatin1String(".tta")) || lower.endsWith(QLatin1String(".dsf")) ||
           lower.endsWith(QLatin1String(".dff"));
}

bool matchesQuickFilter(const LibraryModel::Entry& e, const QString& quickFilter,
                        const QString& quickDirPrefix, const library::SmartQuery* customQuery) {
    if (quickFilter.isEmpty()) {
        return true;
    }
    if (quickFilter.startsWith(QLatin1String("dir:"))) {
        if (quickDirPrefix.isEmpty()) {
            return true;
        }
        const QString normPath = QDir::fromNativeSeparators(e.path);
        return normPath.startsWith(quickDirPrefix, Qt::CaseInsensitive);
    }
    if (quickFilter.startsWith(QLatin1String("custom:"))) {
        if (customQuery == nullptr || customQuery->isEmpty()) {
            return true;
        }
        return LibraryModel::matchesParsedQuery(e, *customQuery);
    }
    if (quickFilter == QLatin1String("osu") || quickFilter == QLatin1String("lazer") ||
        quickFilter == QLatin1String("malody") || quickFilter == QLatin1String("stepmania") ||
        quickFilter == QLatin1String("quaver") || quickFilter == QLatin1String("taiko") ||
        quickFilter == QLatin1String("gd") || quickFilter == QLatin1String("folder")) {
        return e.source == quickFilter;
    }
    if (quickFilter == QLatin1String("lossless")) {
        return isLosslessPath(e.path);
    }
    if (quickFilter == QLatin1String("highBpm")) {
        return e.bpm >= 180.0;
    }
    if (quickFilter == QLatin1String("visuals")) {
        return e.hasVideo || !e.storyboardPath.isEmpty();
    }
    if (quickFilter == QLatin1String("topRated")) {
        return UserLibrary::trackRatingValue(e.path) >= 4;
    }
    if (quickFilter == QLatin1String("unheard")) {
        return UserLibrary::trackPlayCountValue(e.path) == 0;
    }
    return true;
}

void LibraryModel::setFilter(const QString& filter) {
    if (filter == m_filter) {
        return;
    }
    m_filter = filter;
    const QString trimmed = m_filter.trimmed();
    if (trimmed.isEmpty()) {
        m_parsedQuery.reset();
    } else {
        m_parsedQuery = std::make_unique<library::SmartQuery>(library::parseSmartQuery(toUtf8(trimmed)));
    }
    emit filterChanged();
    refilter();
}

void LibraryModel::setQuickFilter(const QString& quickFilter) {
    if (quickFilter == m_quickFilter) {
        return;
    }
    m_quickFilter = quickFilter;
    m_parsedQuickQuery.reset();
    m_quickDirPrefix.clear();
    if (m_quickFilter.startsWith(QLatin1String("dir:"))) {
        QString dir = QDir::fromNativeSeparators(m_quickFilter.mid(4).trimmed());
        while (dir.endsWith(QLatin1Char('/')) && dir.size() > 1) {
            dir.chop(1);
        }
        if (!dir.isEmpty()) {
            m_quickDirPrefix = dir + QLatin1Char('/');
        }
    } else if (m_quickFilter.startsWith(QLatin1String("custom:"))) {
        const QString q = AppSettings::customSongCategoryQuery(m_quickFilter.mid(7)).trimmed();
        if (!q.isEmpty()) {
            m_parsedQuickQuery = std::make_unique<library::SmartQuery>(library::parseSmartQuery(toUtf8(q)));
        }
    }
    emit quickFilterChanged();
    refilter();
}

void LibraryModel::refreshQuickFilter() {
    if (m_quickFilter.isEmpty()) {
        return;
    }
    if (m_quickFilter.startsWith(QLatin1String("custom:"))) {
        const QString q = AppSettings::customSongCategoryQuery(m_quickFilter.mid(7)).trimmed();
        if (q.isEmpty()) {
            setQuickFilter({});
            return;
        }
        m_parsedQuickQuery = std::make_unique<library::SmartQuery>(library::parseSmartQuery(toUtf8(q)));
        refilter();
    } else if (m_quickFilter.startsWith(QLatin1String("dir:"))) {
        const QString target = m_quickFilter.mid(4);
        if (!folders().contains(target, Qt::CaseInsensitive)) {
            setQuickFilter({});
        }
    }
}

void LibraryModel::setHideDuplicates(bool hide) {
    if (hide == m_hideDuplicates) {
        return;
    }
    m_hideDuplicates = hide;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("library/hideDuplicates"), m_hideDuplicates);
    emit hideDuplicatesChanged();
    refilter();
}

void LibraryModel::setSortBy(const QString& field) {
    const QString normalized = (field == QStringLiteral("artist") || field == QStringLiteral("duration") ||
                                field == QStringLiteral("added") || field == QStringLiteral("bpm") ||
                                field == QStringLiteral("stars") || field == QStringLiteral("rating") ||
                                field == QStringLiteral("plays"))
                                   ? field
                                   : QStringLiteral("title");
    if (normalized == m_sortBy) {
        setSortDescending(!m_sortDescending);
        return;
    }
    m_sortBy = normalized;
    m_sortDescending = (normalized == QStringLiteral("added") || normalized == QStringLiteral("bpm") ||
                        normalized == QStringLiteral("stars") || normalized == QStringLiteral("rating") ||
                        normalized == QStringLiteral("plays"));
    emit sortChanged();
    refilter();
}

void LibraryModel::setSortDescending(bool descending) {
    if (descending == m_sortDescending) {
        return;
    }
    m_sortDescending = descending;
    emit sortChanged();
    refilter();
}

QStringList LibraryModel::folders() const {
    return m_chartFolders + m_musicFolders;
}

QVariantList LibraryModel::folderEntries() const {
    QVariantList list;
    list.reserve(m_chartFolders.size() + m_musicFolders.size());
    const auto appendEntry = [&list](const QString& path, const QString& kind) {
        list.append(QVariantMap{{QStringLiteral("path"), path},
                                {QStringLiteral("displayPath"), QDir::toNativeSeparators(path)},
                                {QStringLiteral("kind"), kind}});
    };
    for (const QString& folder : m_chartFolders) {
        appendEntry(folder, QStringLiteral("charts"));
    }
    for (const QString& folder : m_musicFolders) {
        appendEntry(folder, QStringLiteral("music"));
    }
    return list;
}

void LibraryModel::addFolder(const QUrl& folder) {
    const QString path = QDir::fromNativeSeparators(folder.toLocalFile());
    if (path.isEmpty() || folders().contains(path, Qt::CaseInsensitive)) {
        return;
    }
    (isChartFolder(path) ? m_chartFolders : m_musicFolders) << path;
    saveSettings();
    updateWatchedFolders();
    emit foldersChanged();
    rescan();
}

void LibraryModel::removeFolder(const QString& folder) {
    m_chartFolders.removeAll(folder);
    m_musicFolders.removeAll(folder);
    if (m_quickFilter.startsWith(QLatin1String("dir:")) &&
        m_quickFilter.mid(4).compare(folder, Qt::CaseInsensitive) == 0) {
        m_quickFilter.clear();
        m_quickDirPrefix.clear();
        emit quickFilterChanged();
    }
    saveSettings();
    updateWatchedFolders();
    emit foldersChanged();
    rescan();
}

QVariantMap LibraryModel::moveTrackToTrash(const QString& path) {
    const QString cleaned = QDir::fromNativeSeparators(path.trimmed());
    if (cleaned.isEmpty() || cleaned.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) ||
        cleaned.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
        return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), tr("Invalid local file path.")}};
    }
    const QFileInfo fi(cleaned);
    if (!fi.exists() || !fi.isFile()) {
        return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), tr("Audio file no longer exists on disk.")}};
    }

    const QString normTarget = cleaned.toLower();
    bool isCueSubtrack = false;
    bool isPlainFolderTrack = true;
    for (const Entry& e : m_entries) {
        if (QDir::fromNativeSeparators(e.path).toLower() == normTarget) {
            if (e.cueStart > 0.01 || e.cueEnd > 0.01) {
                isCueSubtrack = true;
            }
            if (e.source != QLatin1String("folder")) {
                isPlainFolderTrack = false;
            }
        }
    }
    if (isCueSubtrack) {
        return {{QStringLiteral("ok"), false},
                {QStringLiteral("error"),
                 tr("Cannot delete a single CUE sheet track because it shares a single album image file.")}};
    }

    QString trashedPath;
    if (!QFile::moveToTrash(cleaned, &trashedPath)) {
        return {{QStringLiteral("ok"), false},
                {QStringLiteral("error"),
                 tr("Failed to move file to Recycle Bin (it may be open in another program).")}};
    }

    // For plain music-folder tracks, also move an exact-stem sibling .lrc sidecar to the Recycle Bin.
    if (isPlainFolderTrack) {
        const QString lrcCandidate = fi.dir().filePath(fi.completeBaseName() + QStringLiteral(".lrc"));
        if (QFileInfo::exists(lrcCandidate)) {
            (void)QFile::moveToTrash(lrcCandidate);
        }
    }

    // Immediately remove matching entries from in-memory model so the UI updates with zero lag.
    const auto oldSize = m_entries.size();
    std::erase_if(m_entries, [&](const Entry& e) {
        return QDir::fromNativeSeparators(e.path).toLower() == normTarget;
    });
    if (m_entries.size() != oldSize) {
        invalidateLookupIndexes();
        refilter();
        rebuildLibraryHealth();
        emit entriesChanged();
    }
    rescan();

    return {{QStringLiteral("ok"), true}, {QStringLiteral("trashedPath"), trashedPath}};
}

int LibraryModel::findRhythmGameFolders() {
    int added = 0;
    for (const QString& candidate : rhythmGameCandidates()) {
        if (!folders().contains(candidate, Qt::CaseInsensitive)) {
            m_chartFolders << candidate;
            ++added;
        }
    }
    if (added > 0) {
        saveSettings();
        updateWatchedFolders();
        emit foldersChanged();
        rescan();
    }
    return added;
}

void LibraryModel::updateWatchedFolders() {
    const QStringList existing = m_watcher.directories();
    if (!existing.isEmpty()) {
        m_watcher.removePaths(existing);
    }
    QStringList toWatch;
    auto addDir = [&toWatch](const QString& dir) {
        if (toWatch.size() >= kMaxWatchedDirs) {
            return;
        }
        if (QFileInfo(dir).isDir() && !toWatch.contains(dir, Qt::CaseInsensitive)) {
            toWatch.append(dir);
        }
    };
    for (const QString& root : m_chartFolders) {
        addDir(root);
    }
    for (const QString& root : m_musicFolders) {
        addDir(root);
        const QDir dir(root);
        for (const QFileInfo& sub : dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            addDir(QDir::fromNativeSeparators(sub.absoluteFilePath()));
        }
    }
    if (!toWatch.isEmpty()) {
        m_watcher.addPaths(toWatch);
    }
}

void LibraryModel::rescan() {
    if (m_scanThread) {
        m_rescanPending = true; // after the one running now
        return;
    }
    m_rescanPending = false;
    const Folders folders{m_chartFolders, m_musicFolders};
    const std::filesystem::path dbPath = libraryDbPathForProfile(m_activeProfile);
    const std::uint64_t scanEpoch = m_profileEpoch;
    m_scanThread = QThread::create([this, folders, dbPath, scanEpoch, cancel = m_cancel] {
        // Load previously cached records and directory mtimes from SQLite library.db so unchanged
        // beatmap directories and unchanged music files are reused without re-parsing or re-probing.
        std::unordered_map<std::string, std::int64_t> prevDirMtimes;
        std::unordered_map<std::string, std::vector<Entry>> prevChartEntriesByDir;
        std::unordered_map<std::string, library::CachedMusicFile> prevMusicFiles;
        if (auto db = library::LibraryDatabase::open(dbPath)) {
            if (auto mtimes = db->loadFolderMtimes()) {
                prevDirMtimes = std::move(*mtimes);
            }
            if (auto rows = db->loadAll()) {
                for (const library::TrackRecord& r : *rows) {
                    if (r.source == "folder") {
                        if (r.fileMtime != 0 && r.fileSize > 0) {
                            prevMusicFiles.emplace(
                                r.normPath,
                                library::CachedMusicFile{r.fileMtime, r.fileSize, songFromRecord(r)});
                        }
                    } else if (!r.parentDir.empty()) {
                        prevChartEntriesByDir[r.parentDir].push_back(fromRecord(r));
                    }
                }
            }
        }

        std::vector<Entry> entries;
        std::unordered_map<std::string, std::int64_t> newDirMtimes;
        std::unordered_set<std::string> reusedDirs;
        const bool chartDurReady = prevDirMtimes.find("__charts_dur_v1__") != prevDirMtimes.end();
        newDirMtimes.emplace("__charts_dur_v1__", 1);

        for (const QString& folder : folders.charts) {
            if (cancel->load()) {
                return;
            }
            if (const auto lazerRoot = sources::resolveOsuLazerRoot(toPath(folder))) {
                std::error_code mtimeEc;
                const auto ft = std::filesystem::last_write_time(*lazerRoot / "client.realm", mtimeEc);
                const std::int64_t realmMtime =
                    mtimeEc ? 0
                            : std::chrono::duration_cast<std::chrono::seconds>(
                                  std::chrono::clock_cast<std::chrono::system_clock>(ft).time_since_epoch())
                                  .count();
                // Versioned cache key ensures upgrading past the Realm ArrayKey +1 fix,
                // osu! lazer storyboard indexing (incl. quote-aware CSV asset checks), and chart
                // duration extraction rescans osu! lazer automatically once without disturbing
                // osu! stable's cached folders.
                const std::string normLazerRoot = normalizePathUtf8(*lazerRoot) + "|lazer-v6";
                const std::string normFilesPrefix = normalizePathUtf8(*lazerRoot / "files") + "/";
                bool reusedLazer = false;
                if (realmMtime != 0) {
                    const auto mIt = prevDirMtimes.find(normLazerRoot);
                    if (mIt != prevDirMtimes.end() && mIt->second == realmMtime) {
                        std::size_t reusedCount = 0;
                        for (const auto& [dirKey, cachedList] : prevChartEntriesByDir) {
                            if (dirKey.rfind(normFilesPrefix, 0) == 0 && reusedDirs.insert(dirKey).second) {
                                for (const Entry& cached : cachedList) {
                                    entries.push_back(cached);
                                    ++reusedCount;
                                }
                            }
                        }
                        reusedLazer = reusedCount > 0;
                    }
                }
                if (!reusedLazer) {
                    sources::ScanOptions options;
                    options.cancel = cancel.get();
                    const std::vector<library::Song> part = library::songsFromChartSets(
                        sources::scanOsuLazerFolder(*lazerRoot, options), cancel.get());
                    for (const library::Song& song : part) {
                        entries.push_back(toEntry(song));
                    }
                }
                if (realmMtime != 0) {
                    newDirMtimes.emplace(normLazerRoot, realmMtime);
                }
                continue;
            }
            std::map<std::filesystem::path, std::int64_t> visitedMtimes;
            sources::ScanOptions options;
            options.cancel = cancel.get();
            options.visitedDirMtimes = &visitedMtimes;
            options.shouldSkipDir = [&](const std::filesystem::path& dir, std::int64_t mtime) {
                if (!chartDurReady) {
                    return false;
                }
                const std::string normDir = normalizePathUtf8(dir);
                const auto mIt = prevDirMtimes.find(normDir);
                if (mIt == prevDirMtimes.end() || mIt->second != mtime) {
                    return false;
                }
                const auto eIt = prevChartEntriesByDir.find(normDir);
                if (eIt == prevChartEntriesByDir.end()) {
                    // Only skip leaf chart directories that directly hold cached tracks; parent
                    // wrapper folders (e.g. Malody <set>/ containing 0/) must still be descended.
                    return false;
                }
                if (reusedDirs.insert(normDir).second) {
                    for (const Entry& cached : eIt->second) {
                        entries.push_back(cached);
                    }
                }
                return true;
            };
            const std::vector<library::Song> part =
                library::songsFromChartSets(sources::scanSongsFolder(toPath(folder), options), cancel.get());
            for (const library::Song& song : part) {
                entries.push_back(toEntry(song));
            }
            for (const auto& [dirPath, mtime] : visitedMtimes) {
                newDirMtimes.emplace(normalizePathUtf8(dirPath), mtime);
            }
        }

        // Deduplicate overlapping music roots (e.g. D:/Music + D:/Music/VipSongsDownload) so
        // nested subdirectories are never scanned or inserted twice.
        QStringList uniqueMusicRoots;
        {
            QStringList sortedRoots = folders.music;
            std::sort(sortedRoots.begin(), sortedRoots.end(),
                      [](const QString& a, const QString& b) { return a.size() < b.size(); });
            std::vector<std::string> normRoots;
            for (const QString& raw : sortedRoots) {
                const std::string norm = normalizePathUtf8(toPath(raw));
                if (norm.empty()) {
                    continue;
                }
                const bool covered =
                    std::any_of(normRoots.begin(), normRoots.end(), [&](const std::string& p) {
                        return norm == p || (norm.size() > p.size() && norm.rfind(p + "/", 0) == 0);
                    });
                if (!covered) {
                    normRoots.push_back(norm);
                    uniqueMusicRoots.append(raw);
                }
            }
        }

        for (const QString& folder : uniqueMusicRoots) {
            if (cancel->load()) {
                return;
            }
            const std::vector<library::Song> part =
                library::scanMusicFolderIncremental(toPath(folder), prevMusicFiles, cancel.get());
            for (const library::Song& song : part) {
                entries.push_back(toEntry(song));
            }
        }

        if (cancel->load()) {
            return; // closing: a partial list must neither be shown nor cached
        }
        // Final defensive deduplication by (normalized path, cue start ms) across all sources.
        {
            QSet<QString> seenTrackKeys;
            seenTrackKeys.reserve(static_cast<qsizetype>(entries.size()));
            std::vector<Entry> deduped;
            deduped.reserve(entries.size());
            for (Entry& e : entries) {
                const QString k =
                    normalizeTrackKey(e.path) + u'@' + QString::number(std::llround(e.cueStart * 1000.0));
                if (seenTrackKeys.contains(k)) {
                    continue;
                }
                seenTrackKeys.insert(k);
                deduped.push_back(std::move(e));
            }
            entries = std::move(deduped);
        }
        enrichOsuStarRatings(folders.charts, entries);
        // Backfill cached BeatGridEstimator BPMs onto untagged tracks so rescans never erase
        // analyzed tempos from `tracks.bpm`.
        if (auto db = library::LibraryDatabase::open(dbPath)) {
            if (auto grids = db->loadAllBeatGrids(); grids && !grids->empty()) {
                for (Entry& e : entries) {
                    if (e.rawBpm > 0.5 || e.bpm > 0.5) {
                        continue;
                    }
                    std::string key = normalizePathString(e.path);
                    if (e.cueStart > 0.0 || e.cueEnd >= 0.0) {
                        key += "#" +
                               std::to_string(static_cast<std::int64_t>(std::llround(e.cueStart * 1000.0)));
                    }
                    const auto it = grids->find(key);
                    if (it != grids->end() && it->second.fileMtime == e.fileMtime &&
                        it->second.fileSize == e.fileSize &&
                        it->second.algoVersion == audio::kBeatGridAlgoVersion &&
                        it->second.primaryBpm >= 40.0 && it->second.primaryBpm <= 300.0) {
                        e.rawBpm = it->second.primaryBpm;
                        e.bpm = it->second.primaryBpm;
                    }
                }
            }
        }
        sortForDisplay(entries);
        writeCatalogToDb(dbPath, entries, newDirMtimes);
        RawOsuCollections rawCollections = readCollectionsForFolders(folders.charts);
        QMetaObject::invokeMethod(
            this,
            [this, scanEpoch, entries = std::move(entries),
             rawCollections = std::move(rawCollections)]() mutable {
                if (m_profileEpoch != scanEpoch) {
                    return;
                }
                m_rawOsuCollections = std::move(rawCollections);
                applyEntries(std::move(entries));
            },
            Qt::QueuedConnection);
    });
    connect(m_scanThread, &QThread::finished, this, [this] {
        m_scanThread->deleteLater();
        m_scanThread = nullptr;
        emit scanningChanged();
        if (m_rescanPending) {
            rescan();
        }
    });
    m_scanThread->start(QThread::LowPriority);
    emit scanningChanged();
}

std::vector<LibraryModel::Entry> LibraryModel::visibleEntries() const {
    std::vector<Entry> out;
    out.reserve(m_visible.size());
    for (const int i : m_visible) {
        out.push_back(visibleEntryAt(i));
    }
    return out;
}

QUrl LibraryModel::artworkUrl(const Entry& entry) {
    if (entry.artwork.isEmpty()) {
        return {};
    }
    if (entry.artwork.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) ||
        entry.artwork.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
        return QUrl(entry.artwork);
    }
    // The path travels base64url-encoded, so no character in it can confuse URL parsing.
    const QByteArray id =
        (entry.embeddedArtwork ? QByteArrayLiteral("e:") : QByteArrayLiteral("f:")) +
        entry.artwork.toUtf8().toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
    return QUrl(QStringLiteral("image://cover/") + QString::fromLatin1(id));
}

QString LibraryModel::profileDbFileName(const QString& profileId) {
    const QString trimmed = profileId.trimmed();
    if (trimmed.isEmpty() || trimmed == QLatin1String("default")) {
        return QStringLiteral("library.db");
    }
    QString safe;
    safe.reserve(trimmed.size());
    for (const QChar ch : trimmed) {
        if (ch.isLetterOrNumber() || ch == u'-' || ch == u'_') {
            safe.append(ch.toLower());
        }
    }
    if (safe.isEmpty() || safe == QLatin1String("default")) {
        return QStringLiteral("library.db");
    }
    return QStringLiteral("library_%1.db").arg(safe);
}

QVariantList LibraryModel::profiles() const {
    QVariantList out;
    out.reserve(static_cast<qsizetype>(m_profiles.size()));
    for (const LibraryProfile& p : m_profiles) {
        out.append(
            QVariantMap{{QStringLiteral("id"), p.id},
                        {QStringLiteral("name"), p.id == QLatin1String("default") ? tr("Default") : p.name},
                        {QStringLiteral("isDefault"), p.id == QLatin1String("default")}});
    }
    return out;
}

QString LibraryModel::createProfile(const QString& name) {
    const QString cleaned = name.trimmed();
    if (cleaned.isEmpty()) {
        return {};
    }
    const QString id = QUuid::createUuid().toString(QUuid::Id128).left(8);
    m_profiles.push_back({id, cleaned});
    saveSettings();
    emit profilesChanged();
    switchProfile(id);
    return id;
}

void LibraryModel::switchProfile(const QString& profileId) {
    const QString targetId = profileId.trimmed().isEmpty() ? QStringLiteral("default") : profileId.trimmed();
    const bool exists = std::any_of(m_profiles.begin(), m_profiles.end(),
                                    [&](const LibraryProfile& p) { return p.id == targetId; });
    if (!exists || targetId == m_activeProfile) {
        return;
    }

    saveSettings();
    stopLoudnessScan();
    stopAudioHashScan();
    ++m_profileEpoch;
    m_activeProfile = targetId;

    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("library/activeProfile"), m_activeProfile);
    m_chartFolders = settings.value(chartFoldersKey(m_activeProfile)).toStringList();
    m_musicFolders = settings.value(musicFoldersKey(m_activeProfile)).toStringList();

    updateWatchedFolders();
    clearScope();
    m_rawOsuCollections.clear();
    m_osuCollections.clear();
    emit osuCollectionsChanged();
    emit profilesChanged();
    emit foldersChanged();

    // Immediately show cached entries for this profile (if any), then incrementally refresh.
    std::vector<Entry> cached = readInitialCatalog(m_activeProfile);
    applyEntries(std::move(cached));
    rescan();
}

void LibraryModel::deleteProfile(const QString& profileId) {
    const QString targetId = profileId.trimmed();
    if (targetId.isEmpty() || targetId == QLatin1String("default")) {
        return;
    }
    const auto oldSize = m_profiles.size();
    std::erase_if(m_profiles, [&](const LibraryProfile& p) { return p.id == targetId; });
    if (m_profiles.size() == oldSize) {
        return;
    }

    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.remove(QStringLiteral("library/profile_%1_name").arg(targetId));
    settings.remove(chartFoldersKey(targetId));
    settings.remove(musicFoldersKey(targetId));

    // Delete isolated profile SQLite cache files (never touches user.db or user music files).
    const std::filesystem::path dbPath = libraryDbPathForProfile(targetId);
    std::error_code ec;
    std::filesystem::remove(dbPath, ec);
    std::filesystem::path walPath = dbPath;
    walPath += "-wal";
    std::filesystem::remove(walPath, ec);
    std::filesystem::path shmPath = dbPath;
    shmPath += "-shm";
    std::filesystem::remove(shmPath, ec);

    if (m_activeProfile == targetId) {
        switchProfile(QStringLiteral("default"));
    }
    saveSettings();
    emit profilesChanged();
}

void LibraryModel::saveSettings() const {
    QSettings settings(settingsFile(), QSettings::IniFormat);
    if (m_activeProfile == QLatin1String("default")) {
        settings.setValue(QStringLiteral("library/configured"), true);
    }
    settings.setValue(QStringLiteral("library/activeProfile"), m_activeProfile);
    settings.setValue(chartFoldersKey(m_activeProfile), m_chartFolders);
    settings.setValue(musicFoldersKey(m_activeProfile), m_musicFolders);

    QStringList customIds;
    for (const LibraryProfile& p : m_profiles) {
        if (p.id != QLatin1String("default")) {
            customIds.append(p.id);
            settings.setValue(QStringLiteral("library/profile_%1_name").arg(p.id), p.name);
        }
    }
    settings.setValue(QStringLiteral("library/profileIds"), customIds);
}

void overlayUserMetadata(LibraryModel::Entry& e) {
    const UserLibrary::TrackMetaOverrideData ov = UserLibrary::trackMetaOverrideData(e.path);
    const QString nextTitle = !ov.title.isEmpty() ? ov.title : e.rawTitle;
    const QString nextArtist = !ov.artist.isEmpty() ? ov.artist : e.rawArtist;
    const QString nextAlbum = !ov.album.isEmpty() ? ov.album : e.rawAlbum;
    const double nextBpm = ov.bpm > 0.0 ? ov.bpm : e.rawBpm;
    const bool textChanged = nextTitle != e.title || nextArtist != e.artist || nextAlbum != e.album;
    e.title = nextTitle;
    e.artist = nextArtist;
    e.album = nextAlbum;
    e.bpm = nextBpm;
    const QString customArt = UserLibrary::trackCustomArtworkPath(e.path);
    if (!customArt.isEmpty()) {
        e.artwork = customArt;
        e.embeddedArtwork = false;
    } else {
        e.artwork = e.rawArtwork;
        e.embeddedArtwork = e.rawEmbeddedArtwork;
    }
    if (textChanged) {
        e.searchKey = fromUtf8(
            library::buildSearchKey(toUtf8(e.title), toUtf8(e.artist), toUtf8(e.album), toUtf8(e.mapper)));
    }
}

void LibraryModel::notifyFirstFrameRendered() {
    if (m_firstFrameRendered) {
        return;
    }
    m_firstFrameRendered = true;
    if (m_pendingInitialDelivery) {
        auto deliver = std::move(m_pendingInitialDelivery);
        m_pendingInitialDelivery = nullptr;
        deliver();
    }
}

void LibraryModel::applyEntries(std::vector<Entry> entries) {
    QStringList livePaths;
    livePaths.reserve(static_cast<qsizetype>(entries.size()));
    for (const Entry& e : entries) {
        if (!e.path.isEmpty()) {
            livePaths.append(e.path);
        }
    }
    (void)UserLibrary::syncWithLibraryPaths(livePaths);

    const bool hasOverrides = UserLibrary::hasMetadataOverrides();
    for (Entry& e : entries) {
        e.rawTitle = e.title;
        e.rawArtist = e.artist;
        e.rawAlbum = e.album;
        e.rawBpm = e.bpm;
        e.rawArtwork = e.artwork;
        e.rawEmbeddedArtwork = e.embeddedArtwork;
        if (hasOverrides) {
            overlayUserMetadata(e);
        }
    }
    m_entries = std::move(entries);
    invalidateLookupIndexes();
    rebuildOsuCollections(m_rawOsuCollections);
    refilter();
    emit entriesChanged();
    if (!m_ready) {
        m_ready = true;
        emit readyChanged();
    }
    // Defer duplicate/health summary & loudness DB probe slightly so initial song list renders immediately.
    QTimer::singleShot(300, this, [this] {
        rebuildLibraryHealth();
        refreshLoudnessCountAsync();
    });
}

void LibraryModel::applyMetadataOverrides() {
    for (Entry& e : m_entries) {
        overlayUserMetadata(e);
    }
    invalidateLookupIndexes();
    rebuildLibraryHealth();
    refilter();
    emit entriesChanged();
}

void LibraryModel::updateTrackBpm(const QString& path, double cueStart, double bpm) {
    if (path.isEmpty() || bpm < 40.0 || bpm > 300.0) {
        return;
    }
    const std::string target = normalizePathString(path);
    bool updatedAny = false;
    for (std::size_t i = 0; i < m_entries.size(); ++i) {
        Entry& e = m_entries[i];
        if (e.rawBpm > 0.5) {
            continue;
        }
        if (normalizePathString(e.path) == target && std::abs(e.cueStart - cueStart) < 0.01) {
            e.rawBpm = bpm;
            overlayUserMetadata(e);
            updatedAny = true;
            for (std::size_t row = 0; row < m_visible.size(); ++row) {
                if (m_visible[row] == static_cast<int>(i)) {
                    const QModelIndex idx = index(static_cast<int>(row));
                    emit dataChanged(idx, idx, {BpmRole});
                }
            }
        }
    }
    if (updatedAny) {
        double bpmSum = 0.0;
        int bpmCount = 0;
        for (int idx : m_visible) {
            if (idx >= 0 && static_cast<std::size_t>(idx) < m_entries.size() && m_entries[idx].bpm > 0.5) {
                bpmSum += m_entries[idx].bpm;
                ++bpmCount;
            }
        }
        const int nextAvg =
            bpmCount > 0 ? static_cast<int>(std::lround(bpmSum / static_cast<double>(bpmCount))) : 0;
        if (nextAvg != m_visibleAverageBpm) {
            m_visibleAverageBpm = nextAvg;
            emit countChanged();
        }
    }
}

QVariantMap LibraryModel::entryMetadata(const QString& path) const {
    const std::string target = normalizePathString(path);
    for (const Entry& e : m_entries) {
        if (normalizePathString(e.path) == target) {
            return QVariantMap{{QStringLiteral("title"), e.title},
                               {QStringLiteral("artist"), e.artist},
                               {QStringLiteral("album"), e.album},
                               {QStringLiteral("bpm"), e.bpm}};
        }
    }
    return {};
}

QVariantMap LibraryModel::entryArtwork(const QString& path) const {
    const std::string target = normalizePathString(path);
    for (const Entry& e : m_entries) {
        if (normalizePathString(e.path) == target) {
            return QVariantMap{{QStringLiteral("artworkFile"), e.artwork},
                               {QStringLiteral("embeddedArtwork"), e.embeddedArtwork},
                               {QStringLiteral("artworkUrl"), artworkUrl(e)}};
        }
    }
    return {};
}

QStringList LibraryModel::allTrackPaths() const {
    QStringList out;
    out.reserve(static_cast<qsizetype>(m_entries.size()));
    for (const Entry& e : m_entries) {
        out.push_back(e.path);
    }
    return out;
}

void LibraryModel::markDuplicatePreferences(std::vector<Entry>& entries) {
    QHash<QString, std::vector<std::size_t>> hashGroups;
    QHash<QString, std::vector<std::size_t>> metaGroups;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        Entry& e = entries[i];
        e.isDuplicate = false;
        e.isPreferredCopy = true;
        if (!e.audioHash.isEmpty()) {
            hashGroups[e.audioHash].push_back(i);
        }
        const QString titleKey = e.title.trimmed().toCaseFolded();
        const QString artistKey = e.artist.trimmed().toCaseFolded();
        if (!titleKey.isEmpty() && !artistKey.isEmpty()) {
            metaGroups[titleKey + QLatin1Char('\x1F') + artistKey].push_back(i);
        }
    }

    auto isBetterCopy = [](const Entry& cand, const Entry& best) {
        const bool candLossless = isLosslessPath(cand.path);
        const bool bestLossless = isLosslessPath(best.path);
        if (candLossless != bestLossless) {
            return candLossless;
        }
        if (cand.fileSize != best.fileSize) {
            return cand.fileSize > best.fileSize;
        }
        const bool candArt = !cand.artwork.isEmpty();
        const bool bestArt = !best.artwork.isEmpty();
        if (candArt != bestArt) {
            return candArt;
        }
        const bool candVa =
            cand.artist.trimmed().compare(QLatin1String("Various Artists"), Qt::CaseInsensitive) == 0;
        const bool bestVa =
            best.artist.trimmed().compare(QLatin1String("Various Artists"), Qt::CaseInsensitive) == 0;
        if (candVa != bestVa) {
            return !candVa;
        }
        return cand.path.size() < best.path.size();
    };

    auto applyGroup = [&](const std::vector<std::size_t>& group) {
        if (group.size() <= 1) {
            return;
        }
        std::size_t bestIdx = group.front();
        for (std::size_t idx : group) {
            entries[idx].isDuplicate = true;
            if (isBetterCopy(entries[idx], entries[bestIdx])) {
                bestIdx = idx;
            }
        }
        for (std::size_t idx : group) {
            if (idx != bestIdx) {
                entries[idx].isPreferredCopy = false;
            }
        }
    };

    for (auto it = hashGroups.cbegin(); it != hashGroups.cend(); ++it) {
        applyGroup(it.value());
    }
    for (auto it = metaGroups.cbegin(); it != metaGroups.cend(); ++it) {
        applyGroup(it.value());
    }
}

void LibraryModel::rebuildLibraryHealth() {
    const int total = static_cast<int>(m_entries.size());
    int lossless = 0;
    int osuStable = 0;
    int lazer = 0;
    int osu = 0;
    int malody = 0;
    int stepmania = 0;
    int quaver = 0;
    int taiko = 0;
    int gd = 0;
    int folder = 0;
    int missingArtwork = 0;
    int withVideo = 0;
    int withStoryboard = 0;
    double totalSec = 0.0;

    QHash<QString, int> titleArtistCounts;
    titleArtistCounts.reserve(total);
    for (const Entry& e : m_entries) {
        if (isLosslessPath(e.path)) {
            ++lossless;
        }
        if (e.source == QLatin1String("osu")) {
            ++osuStable;
            ++osu;
        } else if (e.source == QLatin1String("lazer")) {
            ++lazer;
            ++osu;
        } else if (e.source == QLatin1String("malody")) {
            ++malody;
        } else if (e.source == QLatin1String("stepmania")) {
            ++stepmania;
        } else if (e.source == QLatin1String("quaver")) {
            ++quaver;
        } else if (e.source == QLatin1String("taiko")) {
            ++taiko;
        } else if (e.source == QLatin1String("gd")) {
            ++gd;
        } else {
            ++folder;
        }
        if (e.artwork.isEmpty()) {
            ++missingArtwork;
        }
        if (e.hasVideo) {
            ++withVideo;
        }
        if (!e.storyboardPath.isEmpty()) {
            ++withStoryboard;
        }
        if (e.duration > 0.0) {
            totalSec += e.duration;
        }
        const QString titleKey = e.title.trimmed().toCaseFolded();
        const QString artistKey = e.artist.trimmed().toCaseFolded();
        if (!titleKey.isEmpty() && !artistKey.isEmpty()) {
            ++titleArtistCounts[titleKey + QLatin1Char('\x1F') + artistKey];
        }
    }

    QHash<QString, int> exactHashCounts;
    int audioHashedCount = 0;
    for (const Entry& e : m_entries) {
        if (!e.audioHash.isEmpty()) {
            ++audioHashedCount;
            ++exactHashCounts[e.audioHash];
        }
    }

    markDuplicatePreferences(m_entries);

    int duplicateGroups = 0;
    int duplicateExtras = 0;
    for (auto it = titleArtistCounts.cbegin(); it != titleArtistCounts.cend(); ++it) {
        if (it.value() > 1) {
            ++duplicateGroups;
            duplicateExtras += (it.value() - 1);
        }
    }
    int exactDuplicateGroups = 0;
    int exactDuplicateExtras = 0;
    for (auto it = exactHashCounts.cbegin(); it != exactHashCounts.cend(); ++it) {
        if (it.value() > 1) {
            ++exactDuplicateGroups;
            exactDuplicateExtras += (it.value() - 1);
        }
    }

    const int analyzed = std::min(m_loudnessCachedCount, total);
    const int losslessPct = total > 0 ? static_cast<int>(std::lround(100.0 * lossless / total)) : 0;
    const int loudnessPct = total > 0 ? static_cast<int>(std::lround(100.0 * analyzed / total)) : 0;
    const int audioHashedPct =
        total > 0 ? static_cast<int>(std::lround(100.0 * audioHashedCount / total)) : 0;
    const double hours = std::round((totalSec / 3600.0) * 10.0) / 10.0;

    m_libraryHealth = QVariantMap{
        {QStringLiteral("totalSongs"), total},
        {QStringLiteral("losslessCount"), lossless},
        {QStringLiteral("lossyCount"), total - lossless},
        {QStringLiteral("losslessPercent"), losslessPct},
        {QStringLiteral("osuCount"), osu},
        {QStringLiteral("osuStableCount"), osuStable},
        {QStringLiteral("lazerCount"), lazer},
        {QStringLiteral("malodyCount"), malody},
        {QStringLiteral("stepmaniaCount"), stepmania},
        {QStringLiteral("quaverCount"), quaver},
        {QStringLiteral("taikoCount"), taiko},
        {QStringLiteral("gdCount"), gd},
        {QStringLiteral("folderCount"), folder},
        {QStringLiteral("missingArtworkCount"), missingArtwork},
        {QStringLiteral("withVideoCount"), withVideo},
        {QStringLiteral("withStoryboardCount"), withStoryboard},
        {QStringLiteral("duplicateGroups"), std::max(duplicateGroups, exactDuplicateGroups)},
        {QStringLiteral("duplicateExtras"), std::max(duplicateExtras, exactDuplicateExtras)},
        {QStringLiteral("exactDuplicateGroups"), exactDuplicateGroups},
        {QStringLiteral("exactDuplicateExtras"), exactDuplicateExtras},
        {QStringLiteral("audioHashedCount"), audioHashedCount},
        {QStringLiteral("audioHashedPercent"), audioHashedPct},
        {QStringLiteral("loudnessAnalyzedCount"), analyzed},
        {QStringLiteral("loudnessPercent"), loudnessPct},
        {QStringLiteral("totalHours"), hours},
    };
    emit libraryHealthChanged();
}

void LibraryModel::refreshLoudnessCountAsync() {
    const std::filesystem::path dbPath = libraryDbPathForProfile(m_activeProfile);
    const std::uint64_t epoch = m_profileEpoch;
    QPointer<LibraryModel> self(this);
    QThreadPool::globalInstance()->start([self, dbPath, epoch] {
        int count = 0;
        std::unordered_map<std::string, library::AudioHashEntry> hashes;
        std::unordered_map<std::string, library::BeatGridCacheEntry> beatGrids;
        if (auto db = library::LibraryDatabase::open(dbPath)) {
            count = static_cast<int>(db->loudnessCount());
            if (auto all = db->loadAllAudioHashes()) {
                hashes = std::move(*all);
            }
            if (auto allGrids = db->loadAllBeatGrids()) {
                beatGrids = std::move(*allGrids);
            }
        }
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self,
            [self, epoch, count, hashes = std::move(hashes), beatGrids = std::move(beatGrids)] {
                if (!self || self->m_profileEpoch != epoch) {
                    return;
                }
                bool changed = count != self->m_loudnessCachedCount;
                self->m_loudnessCachedCount = count;
                if (!hashes.empty()) {
                    for (Entry& e : self->m_entries) {
                        std::string key = normalizePathString(e.path);
                        if (e.cueStart > 0.0 || e.cueEnd >= 0.0) {
                            key += "#" + std::to_string(
                                             static_cast<std::int64_t>(std::llround(e.cueStart * 1000.0)));
                        }
                        const auto it = hashes.find(key);
                        if (it != hashes.end() && it->second.fileMtime == e.fileMtime &&
                            it->second.fileSize == e.fileSize) {
                            const QString h = fromUtf8(it->second.audioHash);
                            if (e.audioHash != h) {
                                e.audioHash = h;
                                changed = true;
                            }
                        }
                    }
                }
                bool bpmChanged = false;
                if (!beatGrids.empty()) {
                    for (Entry& e : self->m_entries) {
                        if (e.rawBpm > 0.5) {
                            continue;
                        }
                        std::string key = normalizePathString(e.path);
                        if (e.cueStart > 0.0 || e.cueEnd >= 0.0) {
                            key += "#" + std::to_string(
                                             static_cast<std::int64_t>(std::llround(e.cueStart * 1000.0)));
                        }
                        const auto it = beatGrids.find(key);
                        if (it != beatGrids.end() && it->second.fileMtime == e.fileMtime &&
                            it->second.fileSize == e.fileSize &&
                            it->second.algoVersion == audio::kBeatGridAlgoVersion &&
                            it->second.primaryBpm >= 40.0 && it->second.primaryBpm <= 300.0) {
                            e.rawBpm = it->second.primaryBpm;
                            overlayUserMetadata(e);
                            bpmChanged = true;
                        }
                    }
                }
                if (bpmChanged && !self->m_visible.empty()) {
                    emit self->dataChanged(
                        self->index(0), self->index(static_cast<int>(self->m_visible.size()) - 1), {BpmRole});
                    double bpmSum = 0.0;
                    int bpmCount = 0;
                    for (int idx : self->m_visible) {
                        if (idx >= 0 && static_cast<std::size_t>(idx) < self->m_entries.size() &&
                            self->m_entries[idx].bpm > 0.5) {
                            bpmSum += self->m_entries[idx].bpm;
                            ++bpmCount;
                        }
                    }
                    const int nextAvg =
                        bpmCount > 0 ? static_cast<int>(std::lround(bpmSum / static_cast<double>(bpmCount)))
                                     : 0;
                    if (nextAvg != self->m_visibleAverageBpm) {
                        self->m_visibleAverageBpm = nextAvg;
                        emit self->countChanged();
                    }
                }
                if (changed) {
                    self->rebuildLibraryHealth();
                }
            },
            Qt::QueuedConnection);
    });
}

void LibraryModel::copyLibraryHealthReport() const {
    const QVariantMap h = m_libraryHealth;
    library::LibraryAuditSnapshot snap{};
    snap.profileName = m_activeProfile.isEmpty() ? "Default" : m_activeProfile.toStdString();
    snap.totalSongs = h.value(QStringLiteral("totalSongs")).toInt();
    snap.totalHours = h.value(QStringLiteral("totalHours")).toDouble();
    snap.losslessCount = h.value(QStringLiteral("losslessCount")).toInt();
    snap.lossyCount = h.value(QStringLiteral("lossyCount")).toInt();
    snap.losslessPercent = h.value(QStringLiteral("losslessPercent")).toInt();
    snap.missingArtworkCount = h.value(QStringLiteral("missingArtworkCount")).toInt();
    snap.loudnessAnalyzedCount = h.value(QStringLiteral("loudnessAnalyzedCount")).toInt();
    snap.loudnessPercent = h.value(QStringLiteral("loudnessPercent")).toInt();
    snap.audioHashedCount = h.value(QStringLiteral("audioHashedCount")).toInt();
    snap.audioHashedPercent = h.value(QStringLiteral("audioHashedPercent")).toInt();
    snap.withVideoCount = h.value(QStringLiteral("withVideoCount")).toInt();
    snap.withStoryboardCount = h.value(QStringLiteral("withStoryboardCount")).toInt();
    snap.osuCount = h.value(QStringLiteral("osuCount")).toInt();
    snap.malodyCount = h.value(QStringLiteral("malodyCount")).toInt();
    snap.stepmaniaCount = h.value(QStringLiteral("stepmaniaCount")).toInt();
    snap.quaverCount = h.value(QStringLiteral("quaverCount")).toInt();
    snap.taikoCount = h.value(QStringLiteral("taikoCount")).toInt();
    snap.gdCount = h.value(QStringLiteral("gdCount")).toInt();
    snap.folderCount = h.value(QStringLiteral("folderCount")).toInt();
    snap.duplicateGroups = h.value(QStringLiteral("duplicateGroups")).toInt();
    snap.duplicateExtras = h.value(QStringLiteral("duplicateExtras")).toInt();
    snap.exactDuplicateGroups = h.value(QStringLiteral("exactDuplicateGroups")).toInt();
    snap.exactDuplicateExtras = h.value(QStringLiteral("exactDuplicateExtras")).toInt();

    QHash<QString, int> extCounts;
    for (const Entry& e : m_entries) {
        const QString ext = QFileInfo(e.path).suffix().toUpper();
        extCounts[ext.isEmpty() ? QStringLiteral("UNKNOWN") : ext] += 1;
    }
    snap.formats.reserve(static_cast<std::size_t>(extCounts.size()));
    for (auto it = extCounts.cbegin(); it != extCounts.cend(); ++it) {
        snap.formats.push_back({it.key().toStdString(), it.value()});
    }

    const QString text = QString::fromStdString(library::formatHealthMarkdown(snap));
    if (auto* clipboard = QGuiApplication::clipboard()) {
        clipboard->setText(text);
    }
}

bool LibraryModel::exportHealthReport(const QUrl& fileUrl, const QString& format) const {
    const QString localPath = fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString();
    if (localPath.isEmpty()) {
        return false;
    }
    const QVariantMap h = m_libraryHealth;
    library::LibraryAuditSnapshot snap{};
    snap.profileName = m_activeProfile.isEmpty() ? "Default" : m_activeProfile.toStdString();
    snap.totalSongs = h.value(QStringLiteral("totalSongs")).toInt();
    snap.totalHours = h.value(QStringLiteral("totalHours")).toDouble();
    snap.losslessCount = h.value(QStringLiteral("losslessCount")).toInt();
    snap.lossyCount = h.value(QStringLiteral("lossyCount")).toInt();
    snap.losslessPercent = h.value(QStringLiteral("losslessPercent")).toInt();
    snap.missingArtworkCount = h.value(QStringLiteral("missingArtworkCount")).toInt();
    snap.loudnessAnalyzedCount = h.value(QStringLiteral("loudnessAnalyzedCount")).toInt();
    snap.loudnessPercent = h.value(QStringLiteral("loudnessPercent")).toInt();
    snap.audioHashedCount = h.value(QStringLiteral("audioHashedCount")).toInt();
    snap.audioHashedPercent = h.value(QStringLiteral("audioHashedPercent")).toInt();
    snap.withVideoCount = h.value(QStringLiteral("withVideoCount")).toInt();
    snap.withStoryboardCount = h.value(QStringLiteral("withStoryboardCount")).toInt();
    snap.osuCount = h.value(QStringLiteral("osuCount")).toInt();
    snap.malodyCount = h.value(QStringLiteral("malodyCount")).toInt();
    snap.stepmaniaCount = h.value(QStringLiteral("stepmaniaCount")).toInt();
    snap.quaverCount = h.value(QStringLiteral("quaverCount")).toInt();
    snap.taikoCount = h.value(QStringLiteral("taikoCount")).toInt();
    snap.gdCount = h.value(QStringLiteral("gdCount")).toInt();
    snap.folderCount = h.value(QStringLiteral("folderCount")).toInt();
    snap.duplicateGroups = h.value(QStringLiteral("duplicateGroups")).toInt();
    snap.duplicateExtras = h.value(QStringLiteral("duplicateExtras")).toInt();
    snap.exactDuplicateGroups = h.value(QStringLiteral("exactDuplicateGroups")).toInt();
    snap.exactDuplicateExtras = h.value(QStringLiteral("exactDuplicateExtras")).toInt();

    QHash<QString, int> extCounts;
    for (const Entry& e : m_entries) {
        const QString ext = QFileInfo(e.path).suffix().toUpper();
        extCounts[ext.isEmpty() ? QStringLiteral("UNKNOWN") : ext] += 1;
    }
    snap.formats.reserve(static_cast<std::size_t>(extCounts.size()));
    for (auto it = extCounts.cbegin(); it != extCounts.cend(); ++it) {
        snap.formats.push_back({it.key().toStdString(), it.value()});
    }

    const std::string payload = format.compare(QStringLiteral("csv"), Qt::CaseInsensitive) == 0
                                    ? library::formatHealthCsv(snap)
                                    : library::formatHealthMarkdown(snap);
    QSaveFile out(localPath);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    const qint64 written = out.write(payload.data(), static_cast<qint64>(payload.size()));
    if (written != static_cast<qint64>(payload.size())) {
        out.cancelWriting();
        return false;
    }
    return out.commit();
}

QVariantList LibraryModel::duplicateGroups(int limit) const {
    const int cap = std::clamp(limit, 1, 100);
    QHash<QString, std::vector<int>> byHash;
    QHash<QString, std::vector<int>> byMeta;
    for (int i = 0; i < static_cast<int>(m_entries.size()); ++i) {
        const Entry& e = m_entries[static_cast<std::size_t>(i)];
        if (!e.audioHash.isEmpty()) {
            byHash[e.audioHash].push_back(i);
        }
        const QString titleKey = e.title.trimmed().toCaseFolded();
        const QString artistKey = e.artist.trimmed().toCaseFolded();
        if (!titleKey.isEmpty() && !artistKey.isEmpty()) {
            byMeta[titleKey + QLatin1Char('\x1F') + artistKey].push_back(i);
        }
    }

    struct RawGroup {
        bool exactHash = false;
        bool mixedQuality = false;
        std::vector<int> indices;
    };
    std::vector<RawGroup> groups;
    QSet<int> claimed;

    auto pushGroup = [&](bool exactHash, std::vector<int> idxList) {
        if (idxList.size() < 2) {
            return;
        }
        std::sort(idxList.begin(), idxList.end(), [this](int a, int b) {
            const Entry& ea = m_entries[static_cast<std::size_t>(a)];
            const Entry& eb = m_entries[static_cast<std::size_t>(b)];
            const bool la = isLosslessPath(ea.path);
            const bool lb = isLosslessPath(eb.path);
            if (la != lb) {
                return la;
            }
            if (ea.fileSize != eb.fileSize) {
                return ea.fileSize > eb.fileSize;
            }
            return ea.duration > eb.duration;
        });
        bool hasLossless = false;
        bool hasLossy = false;
        for (int idx : idxList) {
            if (isLosslessPath(m_entries[static_cast<std::size_t>(idx)].path)) {
                hasLossless = true;
            } else {
                hasLossy = true;
            }
        }
        groups.push_back({exactHash, hasLossless && hasLossy, std::move(idxList)});
    };

    for (auto it = byHash.cbegin(); it != byHash.cend(); ++it) {
        if (it.value().size() > 1) {
            for (int idx : it.value()) {
                claimed.insert(idx);
            }
            pushGroup(true, it.value());
        }
    }
    for (auto it = byMeta.cbegin(); it != byMeta.cend(); ++it) {
        if (it.value().size() > 1) {
            std::vector<int> rem;
            for (int idx : it.value()) {
                if (!claimed.contains(idx)) {
                    rem.push_back(idx);
                }
            }
            if (rem.size() > 1) {
                pushGroup(false, std::move(rem));
            }
        }
    }

    std::sort(groups.begin(), groups.end(), [](const RawGroup& a, const RawGroup& b) {
        if (a.exactHash != b.exactHash) {
            return a.exactHash;
        }
        if (a.mixedQuality != b.mixedQuality) {
            return a.mixedQuality;
        }
        return a.indices.size() > b.indices.size();
    });

    QVariantList result;
    const int n = std::min<int>(cap, static_cast<int>(groups.size()));
    result.reserve(n);
    for (int g = 0; g < n; ++g) {
        const RawGroup& rg = groups[static_cast<std::size_t>(g)];
        const Entry& lead = m_entries[static_cast<std::size_t>(rg.indices.front())];
        QVariantList items;
        items.reserve(static_cast<qsizetype>(rg.indices.size()));
        for (int idx : rg.indices) {
            const Entry& e = m_entries[static_cast<std::size_t>(idx)];
            const int dot = e.path.lastIndexOf(QLatin1Char('.'));
            const QString ext = dot >= 0 ? e.path.mid(dot + 1).toUpper() : QStringLiteral("AUDIO");
            const QString folderName = QFileInfo(e.parentDir).fileName();
            const QString sizeText = e.fileSize > 0
                                         ? QStringLiteral("%1 MB").arg(
                                               static_cast<double>(e.fileSize) / (1024.0 * 1024.0), 0, 'f', 1)
                                         : QString();
            items.append(QVariantMap{
                {QStringLiteral("entryIndex"), idx},
                {QStringLiteral("path"), e.path},
                {QStringLiteral("format"), ext},
                {QStringLiteral("lossless"), isLosslessPath(e.path)},
                {QStringLiteral("sizeText"), sizeText},
                {QStringLiteral("folder"), folderName.isEmpty() ? e.parentDir : folderName},
                {QStringLiteral("source"), e.source},
            });
        }
        result.append(QVariantMap{
            {QStringLiteral("title"), lead.title},
            {QStringLiteral("artist"), lead.artist},
            {QStringLiteral("exactHash"), rg.exactHash},
            {QStringLiteral("mixedQuality"), rg.mixedQuality},
            {QStringLiteral("count"), static_cast<int>(rg.indices.size())},
            {QStringLiteral("items"), items},
        });
    }
    return result;
}

void LibraryModel::rebuildOsuCollections(const std::vector<std::pair<QString, QStringList>>& rawCollections) {
    QHash<QString, QString> hashToTrack;
    for (const Entry& e : m_entries) {
        if (e.beatmapHashes.isEmpty()) {
            continue;
        }
        const QString key = normalizeTrackKey(e.path);
        for (const QString& h : e.beatmapHashes) {
            hashToTrack.insert(h, key);
        }
    }
    m_osuCollections.clear();
    m_osuCollections.reserve(rawCollections.size());
    for (const auto& [name, hashes] : rawCollections) {
        QSet<QString> seen;
        QStringList matched;
        for (const QString& h : hashes) {
            const auto it = hashToTrack.constFind(h);
            if (it != hashToTrack.constEnd() && !seen.contains(*it)) {
                seen.insert(*it);
                matched.append(*it);
            }
        }
        if (!matched.isEmpty()) {
            m_osuCollections.push_back({name, std::move(matched)});
        }
    }
    emit osuCollectionsChanged();
}

QVariantList LibraryModel::osuCollections() const {
    QVariantList list;
    list.reserve(static_cast<qsizetype>(m_osuCollections.size()));
    for (const OsuCollectionEntry& c : m_osuCollections) {
        list.append(QVariantMap{{QStringLiteral("name"), c.name},
                                {QStringLiteral("count"), static_cast<int>(c.trackKeys.size())}});
    }
    return list;
}

QStringList LibraryModel::osuCollectionTrackPaths(const QString& name) const {
    for (const OsuCollectionEntry& c : m_osuCollections) {
        if (c.name == name) {
            return c.trackKeys;
        }
    }
    return {};
}

QVariantMap LibraryModel::exportPlaylistToOsuCollectionDb(const QString& collectionName,
                                                          const QStringList& trackPaths,
                                                          const QUrl& dbFileUrl) const {
    const QString cleanedName = collectionName.trimmed();
    const QString localPath = dbFileUrl.isLocalFile() ? dbFileUrl.toLocalFile() : dbFileUrl.toString();
    if (cleanedName.isEmpty() || localPath.isEmpty()) {
        return QVariantMap{{QStringLiteral("ok"), false},
                           {QStringLiteral("error"), tr("Invalid collection name or destination path.")}};
    }

    QSet<QString> wantedKeys;
    wantedKeys.reserve(trackPaths.size());
    for (const QString& p : trackPaths) {
        const QString key = normalizeTrackKey(p);
        if (!key.isEmpty()) {
            wantedKeys.insert(key);
        }
    }

    sources::OsuCollection col;
    col.name = toUtf8(cleanedName);
    QSet<QString> seenHashes;
    for (const Entry& e : m_entries) {
        if (e.beatmapHashes.isEmpty()) {
            continue;
        }
        if (!wantedKeys.contains(normalizeTrackKey(e.path))) {
            continue;
        }
        for (const QString& h : e.beatmapHashes) {
            const QString lower = h.trimmed().toLower();
            if (!lower.isEmpty() && !seenHashes.contains(lower)) {
                seenHashes.insert(lower);
                col.beatmaps.push_back(toUtf8(lower));
            }
        }
    }

    if (col.beatmaps.empty()) {
        return QVariantMap{
            {QStringLiteral("ok"), false},
            {QStringLiteral("error"), tr("This playlist contains no osu! beatmaps to export.")}};
    }

    const auto exported = sources::exportOsuCollectionDb(toPath(localPath), col);
    if (!exported) {
        return QVariantMap{{QStringLiteral("ok"), false},
                           {QStringLiteral("error"), QString::fromStdString(exported.error().message)}};
    }

    return QVariantMap{{QStringLiteral("ok"), true},
                       {QStringLiteral("exportedBeatmaps"), exported->exportedBeatmaps},
                       {QStringLiteral("totalCollections"), exported->totalCollections},
                       {QStringLiteral("backupPath"), fromPath(exported->backupPath)},
                       {QStringLiteral("replacedExisting"), exported->replacedExisting}};
}

bool LibraryModel::matchesParsedQuery(const Entry& entry, const library::SmartQuery& query) {
    if (query.isEmpty()) {
        return true;
    }
    const std::string searchKeyUtf8 = toUtf8(entry.searchKey);
    const std::string titleUtf8 = toUtf8(entry.title.toLower());
    const std::string artistUtf8 = toUtf8(entry.artist.toLower());
    const std::string albumUtf8 = toUtf8(entry.album.toLower());
    const std::string mapperUtf8 = toUtf8(entry.mapper.toLower());
    const std::string pathUtf8 =
        (!query.pathTerms.empty() || !query.excludedPathTerms.empty())
            ? toUtf8(QDir::fromNativeSeparators(entry.path).toLower())
            : std::string{};
    const std::string sourceUtf8 = toUtf8(entry.source.toLower());
    const int dot = entry.path.lastIndexOf(QLatin1Char('.'));
    const std::string extUtf8 = dot >= 0 ? toUtf8(entry.path.mid(dot + 1).toLower()) : std::string{};
    const std::string tagsUtf8 =
        (!query.tagTerms.empty() || !query.excludedTagTerms.empty())
            ? UserLibrary::trackTagsJoinedLower(entry.path)
            : std::string{};

    library::SmartQueryTrackView view;
    view.searchKey = searchKeyUtf8;
    view.titleLower = titleUtf8;
    view.artistLower = artistUtf8;
    view.albumLower = albumUtf8;
    view.mapperLower = mapperUtf8;
    view.pathLower = pathUtf8;
    view.sourceLower = sourceUtf8;
    const std::string_view modeSv = entry.gameMode == 0   ? "osu"
                                    : entry.gameMode == 1 ? "taiko"
                                    : entry.gameMode == 2 ? "catch"
                                    : entry.gameMode == 3 ? "mania"
                                                          : "";
    view.modeLower = modeSv;
    view.extLower = extUtf8;
    view.tagsLower = tagsUtf8;
    view.bpm = entry.bpm;
    view.starRating = entry.starRating;
    view.duration = entry.duration;
    if (query.addedAgeRange || query.excludedAddedAgeRange) {
        if (entry.addedAt > 0) {
            const std::int64_t nowSec = QDateTime::currentSecsSinceEpoch();
            view.addedAgeSeconds = static_cast<double>(std::max<std::int64_t>(0, nowSec - entry.addedAt));
        } else {
            view.addedAgeSeconds = -1.0;
        }
    }
    view.fileSize = entry.fileSize;
    view.rating = query.ratingRange ? UserLibrary::trackRatingValue(entry.path) : 0;
    view.playCount = query.playCountRange ? UserLibrary::trackPlayCountValue(entry.path) : 0;
    view.lossless = query.losslessFilter ? isLosslessPath(entry.path) : false;
    view.loved = query.lovedFilter ? UserLibrary::pathIsLoved(entry.path) : false;
    view.hasVideo = entry.hasVideo;
    view.hasStoryboard = !entry.storyboardPath.isEmpty();
    view.isDuplicate = entry.isDuplicate;
    view.hasArtwork = !entry.artwork.isEmpty();
    view.hasRates = entry.speedVersions > 0;
    view.isCue = entry.cueStart > 0.0 || entry.cueEnd > 0.0;
    return query.matches(view);
}

bool LibraryModel::matchesFilter(const Entry& entry) const {
    if (!m_parsedQuery || m_parsedQuery->isEmpty()) {
        return true;
    }
    return matchesParsedQuery(entry, *m_parsedQuery);
}

QString LibraryModel::groupKey(const Entry& entry, const QString& kind) {
    const QString artist = entry.artist.trimmed().toCaseFolded();
    if (kind == QStringLiteral("artist")) {
        return artist;
    }
    if (kind == QStringLiteral("folder")) {
        if (entry.source == QLatin1String("lazer")) {
            return QStringLiteral("osu!lazer");
        }
        const QString dir = entry.parentDir.trimmed();
        return dir.isEmpty() ? QFileInfo(entry.path).absolutePath().toCaseFolded() : dir.toCaseFolded();
    }
    if (kind == QStringLiteral("album") && !entry.album.trimmed().isEmpty()) {
        // Group compilation packs (osu!/Malody) by album name so a multi-artist pack stays one
        // album instead of splitting into one tile per song; plain music folders group by album +
        // folder (so multi-artist OSTs in one folder stay together while distinct albums with a
        // common title like "Greatest Hits" stay separate).
        const QString albumKey = entry.album.trimmed().toCaseFolded();
        if (entry.source != QLatin1String("folder")) {
            return albumKey;
        }
        return albumKey + QChar(0x1F) + entry.parentDir.trimmed().toCaseFolded();
    }
    return {};
}

QStringList LibraryModel::artistNames(const Entry& entry) {
    QString raw = entry.artist.trimmed();
    if (raw.isEmpty()) {
        return {};
    }
    // Unwrap parenthesized collaborations such as "Camellia (feat. Hatsune Miku)" into split tokens.
    static const QRegularExpression parenFeat(
        QStringLiteral(R"(\(\s*(?:feat\.?|ft\.?|featuring|with|cv\.?:?)\s+([^)]+)\))"),
        QRegularExpression::CaseInsensitiveOption);
    raw.replace(parenFeat, QStringLiteral(" ; \\1 "));

    static const QRegularExpression splitter(
        QStringLiteral(R"(\s*(?:;\s*|、\s*|\s+/\s+|\s+(?:feat\.?|ft\.?|featuring|vs\.?|with)\s+)\s*)"),
        QRegularExpression::CaseInsensitiveOption);

    static const QSet<QString> kPlaceholders{
        QStringLiteral("-"),
        QStringLiteral("--"),
        QStringLiteral("n/a"),
        QStringLiteral("none"),
        QStringLiteral("unknown"),
        QStringLiteral("unknown artist"),
        QStringLiteral("various"),
        QStringLiteral("various artist"),
        QStringLiteral("various artists"),
        QStringLiteral("va"),
        QStringLiteral("v.a."),
        QStringLiteral("v.a"),
    };

    QStringList result;
    QSet<QString> seen;
    for (QString part : raw.split(splitter, Qt::SkipEmptyParts)) {
        part = part.trimmed();
        while (part.endsWith(u',') || part.endsWith(u';') || part.endsWith(u'/')) {
            part.chop(1);
            part = part.trimmed();
        }
        const QString folded = part.toCaseFolded();
        if (folded.isEmpty() || kPlaceholders.contains(folded) || seen.contains(folded)) {
            continue;
        }
        seen.insert(folded);
        result.append(part);
    }
    return result;
}

QStringList LibraryModel::artistKeys(const Entry& entry) {
    QStringList keys;
    const QStringList names = artistNames(entry);
    keys.reserve(names.size());
    for (const QString& n : names) {
        keys.append(n.toCaseFolded());
    }
    return keys;
}

void LibraryModel::setScope(const QString& kind, const QString& key, const QString& name) {
    m_scopeKind = kind;
    m_scopeKey = key;
    m_scopeName = name;
    emit scopeChanged();
    refilter();
}

void LibraryModel::clearScope() {
    if (m_scopeKind.isEmpty()) {
        return;
    }
    setScope({}, {}, {});
}

void LibraryModel::refreshScope() {
    if (m_scopeKind == QLatin1String("loved") || m_scopeKind == QLatin1String("playlist") ||
        m_scopeKind == QLatin1String("history") || m_scopeKind == QLatin1String("mostPlayed")) {
        refilter();
    }
}

void LibraryModel::refreshPlayCountScope() {
    if (m_scopeKind == QLatin1String("history") || m_scopeKind == QLatin1String("mostPlayed")) {
        refilter();
    }
}

void LibraryModel::refilter() {
    beginResetModel();
    m_visible.clear();
    m_syntheticOnlineEntries.clear();
    auto buildOnlineEntry = [](const UserLibrary::OnlineTrackData& rec) {
        Entry e;
        e.path = rec.key;
        e.title = !rec.title.isEmpty() ? rec.title : rec.key;
        e.artist = rec.artist;
        e.album = rec.album;
        e.rawTitle = e.title;
        e.rawArtist = e.artist;
        e.rawAlbum = e.album;
        e.source = rec.source.isEmpty() ? QStringLiteral("online") : (QStringLiteral("online:") + rec.source);
        e.originSource = rec.source;
        e.artwork = rec.coverUrl;
        e.rawArtwork = rec.coverUrl;
        e.duration = rec.duration;
        e.searchKey = fromUtf8(
            library::buildSearchKey(toUtf8(e.title), toUtf8(e.artist), toUtf8(e.album), toUtf8(rec.source)));
        return e;
    };
    m_totalDurationSeconds = 0.0;
    m_visibleLosslessPercent = 0;
    m_visibleAverageBpm = 0;
    int visibleLosslessCount = 0;
    double visibleBpmSum = 0.0;
    int visibleBpmCount = 0;
    auto accumulateStats = [&](const Entry& e) {
        if (e.duration > 0.0) {
            m_totalDurationSeconds += e.duration;
        }
        if (isLosslessPath(e.path)) {
            ++visibleLosslessCount;
        }
        if (e.bpm > 0.5) {
            visibleBpmSum += e.bpm;
            ++visibleBpmCount;
        }
    };
    auto finalizeStats = [&]() {
        if (!m_visible.empty()) {
            m_visibleLosslessPercent = static_cast<int>(std::lround(
                100.0 * static_cast<double>(visibleLosslessCount) / static_cast<double>(m_visible.size())));
        }
        if (visibleBpmCount > 0) {
            m_visibleAverageBpm =
                static_cast<int>(std::lround(visibleBpmSum / static_cast<double>(visibleBpmCount)));
        }
    };

    if (m_scopeKind == QLatin1String("playlist") || m_scopeKind == QLatin1String("history")) {
        QHash<QString, int> byKey;
        byKey.reserve(static_cast<int>(m_entries.size()));
        for (std::size_t i = 0; i < m_entries.size(); ++i) {
            byKey.insert(normalizeTrackKey(m_entries[i].path), static_cast<int>(i));
        }
        const QStringList keys = m_scopeKind == QLatin1String("playlist")
                                     ? UserLibrary::playlistTracks(m_scopeKey)
                                     : UserLibrary::recentHistoryPaths();
        for (const QString& key : keys) {
            const auto it = byKey.constFind(key);
            if (it != byKey.constEnd()) {
                if (matchesFilter(m_entries[static_cast<std::size_t>(*it)])) {
                    m_visible.push_back(*it);
                    accumulateStats(m_entries[static_cast<std::size_t>(*it)]);
                }
            } else if (key.startsWith(QLatin1String("online://")) && UserLibrary::hasOnlineTrackData(key)) {
                Entry oe = buildOnlineEntry(UserLibrary::onlineTrackData(key));
                if (matchesFilter(oe)) {
                    const int synIdx = static_cast<int>(m_entries.size() + m_syntheticOnlineEntries.size());
                    m_syntheticOnlineEntries.push_back(std::move(oe));
                    m_visible.push_back(synIdx);
                    accumulateStats(m_syntheticOnlineEntries.back());
                }
            }
        }
        finalizeStats();
        endResetModel();
        emit countChanged();
        return;
    }

    QSet<QString> osuCollectionTracks;
    const bool osuColOnly = m_scopeKind == QLatin1String("osuCollection");
    if (osuColOnly) {
        for (const QString& key : osuCollectionTrackPaths(m_scopeKey)) {
            osuCollectionTracks.insert(key);
        }
    }
    const bool lovedOnly = m_scopeKind == QLatin1String("loved");
    const bool mostPlayedOnly = m_scopeKind == QLatin1String("mostPlayed");
    const bool groupFilter = m_scopeKind == QLatin1String("artist") ||
                             m_scopeKind == QLatin1String("album") || m_scopeKind == QLatin1String("folder");
    const bool applyQuick = m_scopeKind.isEmpty() && !m_quickFilter.isEmpty();
    const bool collapseDups = m_scopeKind.isEmpty() && m_hideDuplicates;
    for (std::size_t i = 0; i < m_entries.size(); ++i) {
        const Entry& entry = m_entries[i];
        if (collapseDups && !entry.isPreferredCopy) {
            continue;
        }
        if (lovedOnly && !UserLibrary::pathIsLoved(entry.path)) {
            continue;
        }
        if (mostPlayedOnly && UserLibrary::trackPlayCount(entry.path) <= 0) {
            continue;
        }
        if (applyQuick && !matchesQuickFilter(entry, m_quickFilter, m_quickDirPrefix, m_parsedQuickQuery.get())) {
            continue;
        }
        if (osuColOnly && !osuCollectionTracks.contains(normalizeTrackKey(entry.path))) {
            continue;
        }
        if (m_scopeKind == QLatin1String("artist")) {
            if (!artistKeys(entry).contains(m_scopeKey)) {
                continue;
            }
        } else if (groupFilter && groupKey(entry, m_scopeKind) != m_scopeKey) {
            continue;
        }
        if (matchesFilter(entry)) {
            m_visible.push_back(static_cast<int>(i));
            accumulateStats(entry);
        }
    }
    if (lovedOnly || mostPlayedOnly) {
        const QStringList onlineKeys = UserLibrary::onlineTrackKeys();
        for (const QString& key : onlineKeys) {
            if (lovedOnly && !UserLibrary::pathIsLoved(key)) {
                continue;
            }
            if (mostPlayedOnly && UserLibrary::trackPlayCount(key) <= 0) {
                continue;
            }
            Entry oe = buildOnlineEntry(UserLibrary::onlineTrackData(key));
            if (matchesFilter(oe)) {
                const int synIdx = static_cast<int>(m_entries.size() + m_syntheticOnlineEntries.size());
                m_syntheticOnlineEntries.push_back(std::move(oe));
                m_visible.push_back(synIdx);
                accumulateStats(m_syntheticOnlineEntries.back());
            }
        }
    }
    if (m_scopeKind == QLatin1String("recent")) {
        std::stable_sort(m_visible.begin(), m_visible.end(), [this](int a, int b) {
            return visibleEntryAt(a).addedAt > visibleEntryAt(b).addedAt;
        });
    } else if (m_scopeKind == QLatin1String("mostPlayed")) {
        std::stable_sort(m_visible.begin(), m_visible.end(), [this](int a, int b) {
            const int ca = UserLibrary::trackPlayCount(visibleEntryAt(a).path);
            const int cb = UserLibrary::trackPlayCount(visibleEntryAt(b).path);
            return ca > cb;
        });
    } else if (m_scopeKind == QLatin1String("album")) {
        std::stable_sort(m_visible.begin(), m_visible.end(), [this](int a, int b) {
            const Entry& ea = visibleEntryAt(a);
            const Entry& eb = visibleEntryAt(b);
            const int da = ea.discNumber > 0 ? ea.discNumber : 1;
            const int db = eb.discNumber > 0 ? eb.discNumber : 1;
            if (da != db) {
                return da < db;
            }
            const int ta = ea.trackNumber > 0 ? ea.trackNumber : 999999;
            const int tb = eb.trackNumber > 0 ? eb.trackNumber : 999999;
            return ta < tb;
        });
    } else if (m_sortBy != QLatin1String("title") || m_sortDescending) {
        const bool desc = m_sortDescending;
        const QString by = m_sortBy;
        std::stable_sort(m_visible.begin(), m_visible.end(), [this, desc, &by](int a, int b) {
            const Entry& ea = visibleEntryAt(a);
            const Entry& eb = visibleEntryAt(b);
            int cmp = 0;
            if (by == QLatin1String("artist")) {
                cmp = QString::compare(ea.artist, eb.artist, Qt::CaseInsensitive);
                if (cmp == 0) {
                    cmp = QString::compare(ea.title, eb.title, Qt::CaseInsensitive);
                }
            } else if (by == QLatin1String("duration")) {
                cmp = ea.duration < eb.duration ? -1 : (ea.duration > eb.duration ? 1 : 0);
            } else if (by == QLatin1String("added")) {
                cmp = ea.addedAt < eb.addedAt ? -1 : (ea.addedAt > eb.addedAt ? 1 : 0);
            } else if (by == QLatin1String("bpm")) {
                const bool aHas = ea.bpm > 0.5;
                const bool bHas = eb.bpm > 0.5;
                if (aHas != bHas) {
                    return aHas; // tracks with known BPM always precede 0-BPM tracks
                }
                cmp = ea.bpm < eb.bpm ? -1 : (ea.bpm > eb.bpm ? 1 : 0);
            } else if (by == QLatin1String("stars")) {
                const bool aHas = ea.starRating > 0.01;
                const bool bHas = eb.starRating > 0.01;
                if (aHas != bHas) {
                    return aHas; // tracks with known osu! SR always precede unrated tracks
                }
                cmp = ea.starRating < eb.starRating ? -1 : (ea.starRating > eb.starRating ? 1 : 0);
            } else if (by == QLatin1String("rating")) {
                const int ra = UserLibrary::trackRatingValue(ea.path);
                const int rb = UserLibrary::trackRatingValue(eb.path);
                cmp = ra < rb ? -1 : (ra > rb ? 1 : 0);
                if (cmp == 0) {
                    return QString::compare(ea.title, eb.title, Qt::CaseInsensitive) < 0;
                }
            } else if (by == QLatin1String("plays")) {
                const int pa = UserLibrary::trackPlayCountValue(ea.path);
                const int pb = UserLibrary::trackPlayCountValue(eb.path);
                cmp = pa < pb ? -1 : (pa > pb ? 1 : 0);
                if (cmp == 0) {
                    return QString::compare(ea.title, eb.title, Qt::CaseInsensitive) < 0;
                }
            } else {
                cmp = QString::compare(ea.title, eb.title, Qt::CaseInsensitive);
            }
            return desc ? (cmp > 0) : (cmp < 0);
        });
    }
    finalizeStats();
    endResetModel();
    emit countChanged();
}

QVariantList LibraryModel::visibleTrackMetadata() const {
    QVariantList out;
    out.reserve(static_cast<qsizetype>(m_visible.size()));
    const std::size_t totalValid = m_entries.size() + m_syntheticOnlineEntries.size();
    for (int idx : m_visible) {
        if (idx < 0 || static_cast<std::size_t>(idx) >= totalValid) {
            continue;
        }
        const Entry& e = visibleEntryAt(idx);
        out.append(QVariantMap{
            {QStringLiteral("path"), e.path},
            {QStringLiteral("title"), e.title},
            {QStringLiteral("artist"), e.artist},
            {QStringLiteral("duration"), e.duration},
            {QStringLiteral("audioHash"), e.audioHash},
            {QStringLiteral("fileSize"), static_cast<qint64>(e.fileSize)},
        });
    }
    return out;
}

QStringList LibraryModel::sortedVisiblePaths(const QString& field, bool descending) const {
    std::vector<int> order = m_visible;
    std::stable_sort(order.begin(), order.end(), [this, &field, descending](int a, int b) {
        const Entry& ea = visibleEntryAt(a);
        const Entry& eb = visibleEntryAt(b);
        int cmp = 0;
        if (field == QLatin1String("bpm")) {
            const bool aHas = ea.bpm > 0.5;
            const bool bHas = eb.bpm > 0.5;
            if (aHas != bHas) {
                return aHas;
            }
            cmp = ea.bpm < eb.bpm ? -1 : (ea.bpm > eb.bpm ? 1 : 0);
        } else if (field == QLatin1String("artist")) {
            cmp = QString::compare(ea.artist, eb.artist, Qt::CaseInsensitive);
            if (cmp == 0) {
                cmp = QString::compare(ea.title, eb.title, Qt::CaseInsensitive);
            }
        } else if (field == QLatin1String("duration")) {
            cmp = ea.duration < eb.duration ? -1 : (ea.duration > eb.duration ? 1 : 0);
        } else if (field == QLatin1String("rating")) {
            const int ra = UserLibrary::trackRatingValue(ea.path);
            const int rb = UserLibrary::trackRatingValue(eb.path);
            cmp = ra < rb ? -1 : (ra > rb ? 1 : 0);
        } else if (field == QLatin1String("plays")) {
            const int pa = UserLibrary::trackPlayCountValue(ea.path);
            const int pb = UserLibrary::trackPlayCountValue(eb.path);
            cmp = pa < pb ? -1 : (pa > pb ? 1 : 0);
        } else {
            cmp = QString::compare(ea.title, eb.title, Qt::CaseInsensitive);
        }
        return descending ? (cmp > 0) : (cmp < 0);
    });
    QStringList out;
    out.reserve(static_cast<qsizetype>(order.size()));
    const std::size_t totalValid = m_entries.size() + m_syntheticOnlineEntries.size();
    for (int idx : order) {
        if (idx >= 0 && static_cast<std::size_t>(idx) < totalValid) {
            out.append(visibleEntryAt(idx).path);
        }
    }
    return out;
}

void LibraryModel::startLoudnessScan() {
    if (m_loudnessThread != nullptr || m_entries.empty()) {
        return;
    }

    struct ScanTarget {
        QString path;
        std::string normPath;
        std::string albumKey;
        std::int64_t mtime = 0;
        std::int64_t size = 0;
    };
    std::vector<ScanTarget> targets;
    std::unordered_set<std::string> seen;
    targets.reserve(m_entries.size());
    for (const Entry& e : m_entries) {
        if (e.path.isEmpty()) {
            continue;
        }
        std::string norm = normalizePathString(e.path);
        if (seen.insert(norm).second) {
            const std::string albumKey = e.album.trimmed().toLower().toUtf8().toStdString();
            targets.push_back({e.path, std::move(norm), albumKey, e.fileMtime, e.fileSize});
        }
    }
    if (targets.empty()) {
        return;
    }

    m_loudnessCancel = std::make_shared<std::atomic_bool>(false);
    m_loudnessScanned = 0;
    m_loudnessTotal = static_cast<int>(targets.size());
    m_loudnessEtaText.clear();
    auto cancel = m_loudnessCancel;
    auto appCancel = m_cancel;

    const std::filesystem::path dbPath = libraryDbPathForProfile(m_activeProfile);
    m_loudnessThread =
        QThread::create([this, dbPath, targets = std::move(targets), cancel, appCancel]() mutable {
            auto isStopped = [&]() noexcept {
                return cancel->load(std::memory_order_relaxed) || appCancel->load(std::memory_order_relaxed);
            };

            std::unordered_map<std::string, library::LoudnessEntry> cached;
            std::unordered_map<std::string, library::AlbumLoudnessEntry> cachedAlbums;
            auto writerDb = library::LibraryDatabase::open(dbPath);
            if (writerDb) {
                if (auto all = writerDb->loadAllLoudness()) {
                    cached = std::move(*all);
                }
                if (auto allAlb = writerDb->loadAllAlbumLoudness()) {
                    cachedAlbums = std::move(*allAlb);
                }
            }

            // Count tracks per non-empty album to identify multi-track albums that need BS.1770 pooling.
            std::unordered_map<std::string, int> albumCounts;
            albumCounts.reserve(targets.size() / 4 + 1);
            for (const ScanTarget& t : targets) {
                if (!t.albumKey.empty()) {
                    ++albumCounts[t.albumKey];
                }
            }

            struct AlbumState {
                std::string albumKey;
                int totalTracks = 0;
                int completed = 0;
                bool aborted = false;
                double maxPeak = 0.0;
                std::vector<double> blocks;
                std::mutex mu;
            };
            std::deque<AlbumState> albumStates;
            std::unordered_map<std::string, AlbumState*> albumStateByKey;
            for (const auto& [key, count] : albumCounts) {
                if (count < 2) {
                    continue;
                }
                const auto foundAlb = cachedAlbums.find(key);
                if (foundAlb != cachedAlbums.end() && foundAlb->second.trackCount == count) {
                    continue;
                }
                auto& st = albumStates.emplace_back();
                st.albumKey = key;
                st.totalTracks = count;
                albumStateByKey.emplace(key, &st);
            }

            struct WorkItem {
                ScanTarget target;
                bool trackCached = false;
                AlbumState* albumState = nullptr;
            };
            std::vector<WorkItem> workItems;
            workItems.reserve(targets.size());
            int skippedCount = 0;

            for (ScanTarget& t : targets) {
                const auto found = cached.find(t.normPath);
                const bool trackCached = found != cached.end() && found->second.fileMtime == t.mtime &&
                                         found->second.fileSize == t.size;
                AlbumState* albState = nullptr;
                if (!t.albumKey.empty()) {
                    if (const auto it = albumStateByKey.find(t.albumKey); it != albumStateByKey.end()) {
                        albState = it->second;
                    }
                }
                if (trackCached && albState == nullptr) {
                    ++skippedCount;
                } else {
                    workItems.push_back({std::move(t), trackCached, albState});
                }
            }

            // Group album tracks contiguously so each multi-track album finishes quickly and frees its
            // gating blocks right away, keeping peak RAM bounded even on 50,000-track libraries.
            std::stable_sort(workItems.begin(), workItems.end(), [](const WorkItem& a, const WorkItem& b) {
                if (a.albumState == b.albumState) {
                    return false;
                }
                if (a.albumState == nullptr) {
                    return false;
                }
                if (b.albumState == nullptr) {
                    return true;
                }
                return a.albumState < b.albumState;
            });

            const int totalCount = static_cast<int>(workItems.size()) + skippedCount;
            const int workTotal = static_cast<int>(workItems.size());

            auto formatEta = [totalCount, workTotal](int doneAll, int doneWork, double elapsedSec) -> QString {
                const int pct = totalCount > 0 ? std::clamp((doneAll * 100) / totalCount, 0, 100) : 100;
                if (doneWork >= 4 && elapsedSec >= 0.4 && doneWork < workTotal) {
                    const double rate = static_cast<double>(doneWork) / elapsedSec;
                    if (rate > 0.05) {
                        const int etaSec =
                            std::max(1, static_cast<int>(std::ceil(static_cast<double>(workTotal - doneWork) / rate)));
                        QString etaStr;
                        if (etaSec >= 3600) {
                            etaStr = QStringLiteral("~%1h %2m").arg(etaSec / 3600).arg((etaSec % 3600) / 60);
                        } else if (etaSec >= 60) {
                            etaStr = QStringLiteral("~%1m %2s").arg(etaSec / 60).arg(etaSec % 60);
                        } else {
                            etaStr = QStringLiteral("~%1s").arg(etaSec);
                        }
                        return QStringLiteral("%1% · %2/s · %3")
                            .arg(pct)
                            .arg(rate >= 10.0 ? QString::number(static_cast<int>(std::llround(rate)))
                                              : QString::number(rate, 'f', 1))
                            .arg(etaStr);
                    }
                }
                return QStringLiteral("%1%").arg(pct);
            };

            if (workItems.empty()) {
                QMetaObject::invokeMethod(
                    this,
                    [this, totalCount] {
                        m_loudnessScanned = totalCount;
                        m_loudnessEtaText.clear();
                        emit loudnessScanChanged();
                    },
                    Qt::QueuedConnection);
                return;
            }

            // Publish initial skipped-cache progress immediately so resuming feels instantaneous.
            if (skippedCount > 0) {
                const QString initEta = formatEta(skippedCount, 0, 0.0);
                QMetaObject::invokeMethod(
                    this,
                    [this, skippedCount, initEta] {
                        m_loudnessScanned = skippedCount;
                        m_loudnessEtaText = initEta;
                        emit loudnessScanChanged();
                    },
                    Qt::QueuedConnection);
            }

            std::mutex dbMu;
            std::vector<std::pair<std::string, library::LoudnessEntry>> pendingTrackWrites;
            std::vector<std::pair<std::string, library::AlbumLoudnessEntry>> pendingAlbumWrites;
            pendingTrackWrites.reserve(64);
            pendingAlbumWrites.reserve(16);

            auto flushDbLocked = [&]() {
                if (!writerDb) {
                    writerDb = library::LibraryDatabase::open(dbPath);
                }
                if (writerDb) {
                    if (!pendingTrackWrites.empty()) {
                        (void)writerDb->saveLoudnessBatch(pendingTrackWrites);
                    }
                    if (!pendingAlbumWrites.empty()) {
                        (void)writerDb->saveAlbumLoudnessBatch(pendingAlbumWrites);
                    }
                }
                pendingTrackWrites.clear();
                pendingAlbumWrites.clear();
            };

            auto enqueueTrack = [&](std::string normPath, library::LoudnessEntry entry) {
                std::scoped_lock lk(dbMu);
                pendingTrackWrites.emplace_back(std::move(normPath), entry);
                if (pendingTrackWrites.size() >= 64) {
                    flushDbLocked();
                }
            };

            auto enqueueAlbum = [&](std::string albumKey, library::AlbumLoudnessEntry entry) {
                std::scoped_lock lk(dbMu);
                pendingAlbumWrites.emplace_back(std::move(albumKey), entry);
                if (pendingAlbumWrites.size() >= 8) {
                    flushDbLocked();
                }
            };

            std::atomic<std::size_t> nextIdx{0};
            std::atomic<int> doneWorkCount{0};
            std::mutex progressMu;
            const auto startClock = std::chrono::steady_clock::now();
            auto lastPublishClock = startClock - std::chrono::milliseconds(500);

            auto publishProgress = [&](int doneWork) {
                const auto now = std::chrono::steady_clock::now();
                const int doneAll = skippedCount + doneWork;
                const bool isFinal = (doneWork == workTotal);
                QString etaText;
                {
                    std::scoped_lock lk(progressMu);
                    if (!isFinal &&
                        std::chrono::duration_cast<std::chrono::milliseconds>(now - lastPublishClock).count() < 180) {
                        return;
                    }
                    lastPublishClock = now;
                    const double elapsedSec =
                        std::chrono::duration<double>(now - startClock).count();
                    etaText = formatEta(doneAll, doneWork, elapsedSec);
                }
                QMetaObject::invokeMethod(
                    this,
                    [this, doneAll, etaText] {
                        m_loudnessScanned = doneAll;
                        m_loudnessEtaText = etaText;
                        emit loudnessScanChanged();
                    },
                    Qt::QueuedConnection);
            };

            const unsigned hw = std::thread::hardware_concurrency();
            const int desiredWorkers = std::clamp<int>(hw > 2 ? static_cast<int>(hw) - 2 : 2, 2, 8);
            const int workerCount = std::min(desiredWorkers, workTotal);

            std::vector<std::thread> workers;
            workers.reserve(static_cast<std::size_t>(workerCount));
            for (int w = 0; w < workerCount; ++w) {
                workers.emplace_back([&]() {
#ifdef _WIN32
                    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
                    while (!isStopped()) {
                        const std::size_t idx = nextIdx.fetch_add(1, std::memory_order_relaxed);
                        if (idx >= workItems.size()) {
                            break;
                        }
                        const WorkItem& item = workItems[idx];
                        const std::filesystem::path fsPath = toPath(item.target.path);

                        if (item.albumState != nullptr) {
                            // Single-pass decode feeds both track cache and BS.1770 album pooling.
                            auto detailed = audio::LoudnessAnalyzer::analyzeFileDetailed(fsPath, cancel.get());
                            if (detailed && detailed->track.valid) {
                                if (!item.trackCached) {
                                    enqueueTrack(item.target.normPath,
                                                 library::LoudnessEntry{item.target.mtime, item.target.size,
                                                                        detailed->track.replayGainDb,
                                                                        detailed->track.samplePeak});
                                }
                                bool finalizeAlbum = false;
                                double finalPeak = 0.0;
                                std::vector<double> finalBlocks;
                                {
                                    std::scoped_lock lk(item.albumState->mu);
                                    if (!item.albumState->aborted) {
                                        item.albumState->maxPeak =
                                            std::max(item.albumState->maxPeak, detailed->track.samplePeak);
                                        item.albumState->blocks.insert(item.albumState->blocks.end(),
                                                                       detailed->gatingBlocks.begin(),
                                                                       detailed->gatingBlocks.end());
                                    }
                                    ++item.albumState->completed;
                                    if (item.albumState->completed == item.albumState->totalTracks &&
                                        !item.albumState->aborted) {
                                        finalizeAlbum = true;
                                        finalPeak = item.albumState->maxPeak;
                                        finalBlocks = std::move(item.albumState->blocks);
                                        item.albumState->blocks.clear();
                                        item.albumState->blocks.shrink_to_fit();
                                    }
                                }
                                if (finalizeAlbum && !finalBlocks.empty()) {
                                    const audio::LoudnessResult alb =
                                        audio::LoudnessAnalyzer::finishFromBlocks(finalBlocks, finalPeak);
                                    if (alb.valid) {
                                        enqueueAlbum(item.albumState->albumKey,
                                                     library::AlbumLoudnessEntry{item.albumState->totalTracks,
                                                                                 alb.replayGainDb,
                                                                                 alb.samplePeak});
                                    }
                                }
                            } else {
                                std::scoped_lock lk(item.albumState->mu);
                                item.albumState->aborted = true;
                                item.albumState->blocks.clear();
                                item.albumState->blocks.shrink_to_fit();
                            }
                        } else {
                            // Standalone track (or album already cached): fast ReplayGain tag check first,
                            // caching tag-derived values so subsequent scans skip the file in 0 ms.
                            const audio::ReplayGainInfo rg = audio::readReplayGain(fsPath);
                            if (rg.trackGainDb) {
                                enqueueTrack(item.target.normPath,
                                             library::LoudnessEntry{item.target.mtime, item.target.size,
                                                                    *rg.trackGainDb,
                                                                    rg.trackPeak.value_or(0.0)});
                            } else if (rg.albumGainDb) {
                                enqueueTrack(item.target.normPath,
                                             library::LoudnessEntry{item.target.mtime, item.target.size,
                                                                    *rg.albumGainDb,
                                                                    rg.albumPeak.value_or(0.0)});
                            } else {
                                auto res = audio::LoudnessAnalyzer::analyzeFile(fsPath, cancel.get());
                                if (res && res->valid) {
                                    enqueueTrack(item.target.normPath,
                                                 library::LoudnessEntry{item.target.mtime, item.target.size,
                                                                        res->replayGainDb, res->samplePeak});
                                }
                            }
                        }

                        const int doneNow = doneWorkCount.fetch_add(1, std::memory_order_relaxed) + 1;
                        publishProgress(doneNow);
                    }
                });
            }

            for (std::thread& t : workers) {
                if (t.joinable()) {
                    t.join();
                }
            }
            {
                std::scoped_lock lk(dbMu);
                flushDbLocked();
            }
        });

    connect(m_loudnessThread, &QThread::finished, this, [this] {
        if (m_loudnessThread) {
            m_loudnessThread->deleteLater();
            m_loudnessThread = nullptr;
        }
        m_loudnessEtaText.clear();
        refreshLoudnessCountAsync();
        emit loudnessScanChanged();
    });
    m_loudnessThread->start(QThread::LowPriority);
    emit loudnessScanChanged();
}

void LibraryModel::stopLoudnessScan() {
    if (m_loudnessCancel) {
        m_loudnessCancel->store(true, std::memory_order_relaxed);
    }
}

void LibraryModel::startAudioHashScan() {
    if (m_audioHashThread != nullptr || m_entries.empty()) {
        return;
    }

    struct HashTarget {
        QString path;
        std::string cacheKey;
        std::int64_t mtime = 0;
        std::int64_t size = 0;
        double cueStart = 0.0;
        double cueEnd = -1.0;
    };
    std::vector<HashTarget> targets;
    std::unordered_set<std::string> seen;
    targets.reserve(m_entries.size());
    for (const Entry& e : m_entries) {
        if (e.path.isEmpty()) {
            continue;
        }
        std::string key = normalizePathString(e.path);
        if (e.cueStart > 0.0 || e.cueEnd >= 0.0) {
            key += "#" + std::to_string(static_cast<std::int64_t>(std::llround(e.cueStart * 1000.0)));
        }
        if (seen.insert(key).second) {
            targets.push_back({e.path, std::move(key), e.fileMtime, e.fileSize, e.cueStart, e.cueEnd});
        }
    }
    if (targets.empty()) {
        return;
    }

    m_audioHashCancel = std::make_shared<std::atomic_bool>(false);
    m_audioHashScanned = 0;
    m_audioHashTotal = static_cast<int>(targets.size());
    auto cancel = m_audioHashCancel;
    auto appCancel = m_cancel;

    const std::filesystem::path dbPath = libraryDbPathForProfile(m_activeProfile);
    m_audioHashThread =
        QThread::create([this, dbPath, targets = std::move(targets), cancel, appCancel]() mutable {
            std::unordered_map<std::string, library::AudioHashEntry> cached;
            if (auto db = library::LibraryDatabase::open(dbPath)) {
                if (auto all = db->loadAllAudioHashes()) {
                    cached = std::move(*all);
                }
            }

            std::vector<std::pair<std::string, library::AudioHashEntry>> pendingWrites;
            pendingWrites.reserve(32);
            int done = 0;
            int lastPublished = -1;

            auto flushBatch = [&pendingWrites, &dbPath] {
                if (pendingWrites.empty()) {
                    return;
                }
                if (auto db = library::LibraryDatabase::open(dbPath)) {
                    (void)db->saveAudioHashBatch(pendingWrites);
                }
                pendingWrites.clear();
            };

            for (const HashTarget& target : targets) {
                if (cancel->load(std::memory_order_relaxed) || appCancel->load(std::memory_order_relaxed)) {
                    break;
                }
                const auto found = cached.find(target.cacheKey);
                const bool alreadyCached = found != cached.end() && found->second.fileMtime == target.mtime &&
                                           found->second.fileSize == target.size &&
                                           !found->second.audioHash.empty();
                if (!alreadyCached) {
                    const auto res = audio::computeAudioHash(toPath(target.path), target.cueStart,
                                                             target.cueEnd, cancel.get());
                    if (res && !res->empty()) {
                        pendingWrites.emplace_back(target.cacheKey,
                                                   library::AudioHashEntry{target.mtime, target.size, *res});
                        if (pendingWrites.size() >= 32) {
                            flushBatch();
                        }
                    }
                }
                ++done;
                if (done - lastPublished >= 8 || done == static_cast<int>(targets.size())) {
                    lastPublished = done;
                    QMetaObject::invokeMethod(
                        this,
                        [this, done] {
                            m_audioHashScanned = done;
                            emit audioHashScanChanged();
                        },
                        Qt::QueuedConnection);
                }
            }
            flushBatch();
        });

    connect(m_audioHashThread, &QThread::finished, this, [this] {
        if (m_audioHashThread) {
            m_audioHashThread->deleteLater();
            m_audioHashThread = nullptr;
        }
        refreshLoudnessCountAsync();
        emit audioHashScanChanged();
    });
    m_audioHashThread->start(QThread::LowestPriority);
    emit audioHashScanChanged();
}

void LibraryModel::stopAudioHashScan() {
    if (m_audioHashCancel) {
        m_audioHashCancel->store(true, std::memory_order_relaxed);
    }
}

void LibraryModel::startBeatGridScan() {
    if (m_beatGridThread != nullptr || m_entries.empty()) {
        return;
    }

    struct BeatTarget {
        QString path;
        std::string normPath;
        std::string cacheKey;
        std::int64_t mtime = 0;
        std::int64_t size = 0;
        double cueStart = 0.0;
        double cueEnd = -1.0;
    };
    std::vector<BeatTarget> targets;
    targets.reserve(m_entries.size());
    std::unordered_set<std::string> seen;
    for (const Entry& e : m_entries) {
        // Only analyze local folder tracks lacking an authored/tagged BPM; beatmap tracks already
        // carry exact chart timing points.
        if (e.source != QLatin1String("folder") || e.rawBpm > 0.5 || e.fileMtime == 0 || e.fileSize <= 0) {
            continue;
        }
        std::string norm = normalizePathString(e.path);
        std::string key = norm;
        if (e.cueStart > 0.0 || e.cueEnd >= 0.0) {
            key += "#" + std::to_string(static_cast<std::int64_t>(std::llround(e.cueStart * 1000.0)));
        }
        if (seen.insert(key).second) {
            targets.push_back(
                {e.path, std::move(norm), std::move(key), e.fileMtime, e.fileSize, e.cueStart, e.cueEnd});
        }
    }
    if (targets.empty()) {
        return;
    }

    m_beatGridCancel = std::make_shared<std::atomic_bool>(false);
    m_beatGridScanned = 0;
    m_beatGridTotal = static_cast<int>(targets.size());
    const std::filesystem::path dbPath = libraryDbPathForProfile(m_activeProfile);
    const std::uint64_t epoch = m_profileEpoch;

    m_beatGridThread = QThread::create(
        [this, targets = std::move(targets), dbPath, epoch, cancel = m_beatGridCancel, appCancel = m_cancel] {
            std::unordered_map<std::string, library::BeatGridCacheEntry> cached;
            if (auto db = library::LibraryDatabase::open(dbPath)) {
                if (auto all = db->loadAllBeatGrids()) {
                    cached = std::move(*all);
                }
            }

            auto serializeSegments = [](const audio::BeatGrid& grid) -> std::string {
                QStringList parts;
                if (!grid.segments.empty()) {
                    parts.reserve(static_cast<qsizetype>(grid.segments.size()));
                    for (const auto& seg : grid.segments) {
                        parts.push_back(QString::number(seg.timeMs, 'f', 3) + u',' +
                                        QString::number(seg.beatLengthMs, 'f', 4) + u',' +
                                        QString::number(std::clamp(seg.meter, 1, 16)));
                    }
                } else {
                    parts.push_back(QString::number(grid.offsetMs, 'f', 3) + u',' +
                                    QString::number(grid.beatLengthMs, 'f', 4) + QStringLiteral(",4"));
                }
                return parts.join(u';').toStdString();
            };

            int done = 0;
            for (const BeatTarget& target : targets) {
                if (cancel->load(std::memory_order_relaxed) || appCancel->load(std::memory_order_relaxed)) {
                    break;
                }
                const auto it = cached.find(target.cacheKey);
                const bool alreadyCached = it != cached.end() && it->second.fileMtime == target.mtime &&
                                           it->second.fileSize == target.size &&
                                           it->second.algoVersion == audio::kBeatGridAlgoVersion;
                double liveBpm = 0.0;
                if (alreadyCached) {
                    if (it->second.primaryBpm >= 40.0 && it->second.primaryBpm <= 300.0) {
                        liveBpm = it->second.primaryBpm;
                    }
                } else {
                    if (const auto grid = audio::estimateBeatGrid(toPath(target.path), target.cueStart,
                                                                  target.cueEnd, cancel.get());
                        grid && !cancel->load(std::memory_order_relaxed)) {
                        std::string blob;
                        if (grid->beatLengthMs >= 200.0 && grid->beatLengthMs <= 1200.0 &&
                            grid->confidence >= 0.08) {
                            liveBpm = 60000.0 / grid->beatLengthMs;
                            blob = serializeSegments(*grid);
                        }
                        if (auto db = library::LibraryDatabase::open(dbPath)) {
                            const library::BeatGridCacheEntry entry{
                                .fileMtime = target.mtime,
                                .fileSize = target.size,
                                .algoVersion = audio::kBeatGridAlgoVersion,
                                .primaryBpm = liveBpm,
                                .confidence = grid->confidence,
                                .segmentsBlob = std::move(blob),
                            };
                            (void)db->saveBeatGrid(target.cacheKey, entry);
                            if (liveBpm >= 40.0 && liveBpm <= 300.0) {
                                (void)db->backfillTrackBpm(target.normPath, target.cueStart, liveBpm);
                            }
                        }
                    }
                }
                ++done;
                const QString trackPath = target.path;
                const double cueStart = target.cueStart;
                QMetaObject::invokeMethod(
                    this,
                    [this, epoch, done, trackPath, cueStart, liveBpm] {
                        if (m_profileEpoch != epoch) {
                            return;
                        }
                        if (liveBpm >= 40.0 && liveBpm <= 300.0) {
                            updateTrackBpm(trackPath, cueStart, liveBpm);
                        }
                        m_beatGridScanned = done;
                        emit beatGridScanChanged();
                    },
                    Qt::QueuedConnection);
            }
        });

    connect(m_beatGridThread, &QThread::finished, this, [this] {
        if (m_beatGridThread) {
            m_beatGridThread->deleteLater();
            m_beatGridThread = nullptr;
        }
        emit beatGridScanChanged();
    });
    m_beatGridThread->start(QThread::LowestPriority);
    emit beatGridScanChanged();
}

void LibraryModel::stopBeatGridScan() {
    if (m_beatGridCancel) {
        m_beatGridCancel->store(true, std::memory_order_relaxed);
    }
}

void LibraryModel::rebuildLibrary() {
    const std::filesystem::path dbPath = libraryDbPathForProfile(m_activeProfile);
    auto* thread = QThread::create([dbPath] {
        if (auto db = library::LibraryDatabase::open(dbPath)) {
            (void)db->clearIndex();
        }
    });
    connect(thread, &QThread::finished, this, [this, thread] {
        thread->deleteLater();
        rescan();
    });
    thread->start(QThread::LowPriority);
}

void LibraryModel::clearCoverCache() {
    const QString thumbsDir =
        QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/thumbs");
    auto* thread = QThread::create([thumbsDir] {
        QDir dir(thumbsDir);
        if (dir.exists()) {
            (void)dir.removeRecursively();
        }
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start(QThread::LowestPriority);
}

QVariantList LibraryModel::quickSearch(const QString& query, int maxResults) const {
    QVariantList out;
    const QString trimmed = query.trimmed();
    if (trimmed.isEmpty() || maxResults <= 0) {
        return out;
    }
    const std::string normalized = library::normalizeSearchText(toUtf8(trimmed));
    const QStringList terms = fromUtf8(normalized).split(u' ', Qt::SkipEmptyParts);
    if (terms.isEmpty()) {
        return out;
    }
    out.reserve(maxResults);
    for (std::size_t i = 0; i < m_entries.size(); ++i) {
        const Entry& e = m_entries[i];
        bool allMatch = true;
        for (const QString& term : terms) {
            if (!e.searchKey.contains(term)) {
                allMatch = false;
                break;
            }
        }
        if (!allMatch) {
            continue;
        }
        out.append(QVariantMap{
            {QStringLiteral("entryIndex"), static_cast<int>(i)},
            {QStringLiteral("title"), e.title},
            {QStringLiteral("artist"), e.artist},
            {QStringLiteral("titleFont"), design::Fonts::familyForText(e.title)},
            {QStringLiteral("artistFont"), design::Fonts::familyForText(e.artist)},
            {QStringLiteral("artwork"), artworkUrl(e)},
            {QStringLiteral("detail"),
             !e.album.isEmpty() ? e.album
                                : (e.source == QLatin1String("osu")     ? QStringLiteral("osu!")
                                   : e.source == QLatin1String("lazer") ? QStringLiteral("osu! lazer")
                                                                        : e.source)},
        });
        if (out.size() >= maxResults) {
            break;
        }
    }
    return out;
}

QVariantMap LibraryModel::groupInfoForPath(const QString& path, const QString& kind) const {
    if (path.isEmpty() || (kind != QLatin1String("album") && kind != QLatin1String("artist"))) {
        return {};
    }
    const QString target = QDir::cleanPath(path);
    for (const Entry& e : m_entries) {
        if (QDir::cleanPath(e.path).compare(target, Qt::CaseInsensitive) != 0) {
            continue;
        }
        if (kind == QLatin1String("album")) {
            const QString key = groupKey(e, QStringLiteral("album"));
            const QString name = e.album.trimmed();
            if (key.isEmpty() || name.isEmpty()) {
                return {};
            }
            return {{QStringLiteral("key"), key}, {QStringLiteral("name"), name}};
        }
        const QStringList artists = artistNames(e);
        if (artists.isEmpty()) {
            return {};
        }
        const QString name = artists.first();
        return {{QStringLiteral("key"), name.toCaseFolded()}, {QStringLiteral("name"), name}};
    }
    return {};
}

int LibraryModel::rowOfPath(const QString& path) const {
    if (path.isEmpty() || m_visible.empty()) {
        return -1;
    }
    for (std::size_t row = 0; row < m_visible.size(); ++row) {
        if (visibleEntryAt(m_visible[row]).path == path) {
            return static_cast<int>(row);
        }
    }
    const QString target = QDir::cleanPath(path);
    for (std::size_t row = 0; row < m_visible.size(); ++row) {
        if (QDir::cleanPath(visibleEntryAt(m_visible[row]).path).compare(target, Qt::CaseInsensitive) == 0) {
            return static_cast<int>(row);
        }
    }
    return -1;
}

QString LibraryModel::pathAt(int row) const {
    if (row < 0 || static_cast<std::size_t>(row) >= m_visible.size()) {
        return {};
    }
    return visibleEntryAt(m_visible[static_cast<std::size_t>(row)]).path;
}

namespace {

QString normalizeCompanionMeta(QString text, bool stripParenFeat) {
    text = text.trimmed().toCaseFolded();
    if (stripParenFeat) {
        // Strip "(feat. ...)", "(ft. ...)", "(with ...)" suffixes while preserving core song title.
        static const QRegularExpression kFeatRe(
            QStringLiteral(R"(\s*[\(\[\{]\s*(?:feat\.?|ft\.?|featuring|with)\b[^\)\]\}]*[\)\]\}])"),
            QRegularExpression::CaseInsensitiveOption);
        text.remove(kFeatRe);
    }
    QString out;
    out.reserve(text.size());
    for (const QChar ch : text) {
        if (ch.isLetterOrNumber()) {
            out.append(ch);
        }
    }
    return out;
}

QString normalizeLyricTitleKey(QString text) {
    text = text.trimmed().toCaseFolded();
    static const QRegularExpression kSuffixRe(
        QStringLiteral(
            R"(\s*[\(\[\{]\s*(?:tv\s*size|short\s*ver\.?|full\s*ver\.?|game\s*ver\.?|cut(?:\s*ver\.?)?|nightcore|sped\s*up|slowed|official\s*(?:music\s*)?video|mv|pv|hd|hq|flac|lossless|\d+(?:\.\d+)?x|(?:feat\.?|ft\.?|featuring|with)\b[^\)\]\}]*)\s*[\)\]\}]|\s+(?:feat\.?|ft\.?|featuring)\s+.+$)"),
        QRegularExpression::CaseInsensitiveOption);
    text.remove(kSuffixRe);
    QString out;
    out.reserve(text.size());
    for (const QChar ch : text) {
        if (ch.isLetterOrNumber()) {
            out.append(ch);
        }
    }
    return out;
}

unsigned trackVersionQualifierMask(const QString& raw) {
    const QString s = raw.toCaseFolded();
    unsigned mask = 0;
    static const QRegularExpression kInst(
        QStringLiteral(R"((?:\binstrumental\b|\boff[\s-]*vocal\b|\binst\.?\b|\bkaraoke\b|伴奏|纯音乐))"));
    static const QRegularExpression kLive(QStringLiteral(R"((?:\blive\b|\bconcert\b|现场版?))"));
    static const QRegularExpression kRemix(
        QStringLiteral(R"((?:\bremix\b|\bbootleg\b|\bmashup\b|\bvip\s+mix\b))"));
    static const QRegularExpression kShort(
        QStringLiteral(R"((?:\btv[\s-]*size\b|\bshort[\s-]*ver|\bgame[\s-]*ver|\banime[\s-]*size\b|\bcut[\s-]*ver))"));
    static const QRegularExpression kAcoustic(
        QStringLiteral(R"((?:\bacoustic\b|\bunplugged\b|\bpiano\s+ver))"));
    static const QRegularExpression kSpeed(
        QStringLiteral(R"((?:\bnightcore\b|\bsped[\s-]*up\b|\bslowed\b))"));
    static const QRegularExpression kCover(QStringLiteral(R"((?:\bcover\b|翻唱))"));
    if (kInst.match(s).hasMatch()) mask |= 1u << 0;
    if (kLive.match(s).hasMatch()) mask |= 1u << 1;
    if (kRemix.match(s).hasMatch()) mask |= 1u << 2;
    if (kShort.match(s).hasMatch()) mask |= 1u << 3;
    if (kAcoustic.match(s).hasMatch()) mask |= 1u << 4;
    if (kSpeed.match(s).hasMatch()) mask |= 1u << 5;
    if (kCover.match(s).hasMatch()) mask |= 1u << 6;
    return mask;
}

} // namespace

void LibraryModel::invalidateLookupIndexes() const {
    m_companionIndexBuilt = false;
    m_companionByNormTitle.clear();
    m_lyricTitleIndexBuilt = false;
    m_entriesByLyricTitle.clear();
    m_trackMatchIndexBuilt = false;
    m_trackMatchMeta.clear();
    m_entriesByMatchTitle.clear();
}

void LibraryModel::ensureCompanionIndex() const {
    if (m_companionIndexBuilt) {
        return;
    }
    m_companionByNormTitle.clear();
    for (std::size_t i = 0; i < m_entries.size(); ++i) {
        const Entry& e = m_entries[i];
        if (e.source != QLatin1String("osu") && e.source != QLatin1String("osu_lazer") &&
            e.source != QLatin1String("malody")) {
            continue;
        }
        const QString ct = normalizeCompanionMeta(e.title, true);
        if (ct.size() >= 3) {
            m_companionByNormTitle[ct].push_back(i);
        }
    }
    m_companionIndexBuilt = true;
}

void LibraryModel::ensureLyricTitleIndex() const {
    if (m_lyricTitleIndexBuilt) {
        return;
    }
    m_entriesByLyricTitle.clear();
    for (std::size_t i = 0; i < m_entries.size(); ++i) {
        const QString et = normalizeLyricTitleKey(m_entries[i].title);
        if (et.size() >= 2) {
            m_entriesByLyricTitle[et].push_back(i);
        }
    }
    m_lyricTitleIndexBuilt = true;
}

void LibraryModel::ensureTrackMatchIndex() const {
    if (m_trackMatchIndexBuilt) {
        return;
    }
    m_trackMatchMeta.clear();
    m_entriesByMatchTitle.clear();
    m_trackMatchMeta.reserve(m_entries.size());
    for (std::size_t i = 0; i < m_entries.size(); ++i) {
        const Entry& e = m_entries[i];
        TrackMatchMeta meta;
        meta.normTitle = normalizeCompanionMeta(e.title, true);
        meta.normArtist = normalizeCompanionMeta(e.artist, false);
        meta.qualMask = trackVersionQualifierMask(e.title);
        if (meta.normTitle.size() >= 2) {
            m_entriesByMatchTitle[meta.normTitle].push_back(i);
        }
        m_trackMatchMeta.push_back(std::move(meta));
    }
    m_trackMatchIndexBuilt = true;
}

int LibraryModel::companionMatchScore(const QString& localTitle, const QString& localArtist,
                                      double localDurationSec, const QString& chartSource,
                                      const QString& chartTitle, const QString& chartArtist,
                                      double chartDurationSec, bool hasStoryboard, bool hasVideo) {
    if (chartSource != QLatin1String("osu") && chartSource != QLatin1String("osu_lazer") &&
        chartSource != QLatin1String("malody")) {
        return 0;
    }
    const QString lt = normalizeCompanionMeta(localTitle, true);
    const QString ct = normalizeCompanionMeta(chartTitle, true);
    if (lt.size() < 3 || ct.size() < 3 || lt != ct) {
        return 0;
    }

    // Duration sanity guard: reject TV-size vs full-version mismatches (> 12 s delta).
    double durPenalty = 0.0;
    if (localDurationSec > 10.0 && chartDurationSec > 10.0) {
        const double diff = std::abs(localDurationSec - chartDurationSec);
        if (diff > 12.0) {
            return 0;
        }
        durPenalty = diff;
    }

    const QString la = normalizeCompanionMeta(localArtist, false);
    const QString ca = normalizeCompanionMeta(chartArtist, false);
    bool artistMatched = false;
    bool crossScriptArtist = false;
    if (!la.isEmpty() && !ca.isEmpty()) {
        if (la == ca || la.contains(ca) || ca.contains(la)) {
            artistMatched = true;
        } else {
            // Check shared primary artist token across comma/ampersand-separated collaborations.
            static const QRegularExpression kSep(QStringLiteral(R"([,&/、×x]+)"));
            const QStringList laParts = localArtist.toCaseFolded().split(kSep, Qt::SkipEmptyParts);
            const QStringList caParts = chartArtist.toCaseFolded().split(kSep, Qt::SkipEmptyParts);
            for (const QString& p : laParts) {
                const QString np = normalizeCompanionMeta(p, false);
                if (np.size() < 2) {
                    continue;
                }
                for (const QString& q : caParts) {
                    const QString nq = normalizeCompanionMeta(q, false);
                    if (nq.size() >= 2 && (np == nq || np.contains(nq) || nq.contains(np))) {
                        artistMatched = true;
                        break;
                    }
                }
                if (artistMatched) {
                    break;
                }
            }
            // Allow cross-script artist pairs (e.g. Japanese Kanji "三木谷奈々" vs Romanized osu!/Malody
            // "Sakuraba Ema (Mikitani Nana)") when the normalized title is identical and duration agrees
            // closely; PlaybackController still gates borrowing behind onset cross-correlation alignment.
            if (!artistMatched && localDurationSec > 10.0 && chartDurationSec > 10.0 &&
                std::abs(localDurationSec - chartDurationSec) <= 4.0) {
                auto hasNonAscii = [](const QString& s) {
                    for (QChar ch : s) {
                        if (ch.unicode() > 0x7Fu) {
                            return true;
                        }
                    }
                    return false;
                };
                if (hasNonAscii(la) != hasNonAscii(ca)) {
                    artistMatched = true;
                    crossScriptArtist = true;
                }
            }
        }
    } else if (localDurationSec > 10.0 && chartDurationSec > 10.0 &&
               std::abs(localDurationSec - chartDurationSec) <= 4.0) {
        artistMatched = true;
    }

    if (!artistMatched) {
        return 0;
    }

    int score = (chartSource == QLatin1String("malody")) ? 20 : 40;
    if (crossScriptArtist) {
        score = std::max(5, score - 10);
    }
    if (hasStoryboard) {
        score += 30;
    }
    if (hasVideo) {
        score += 20;
    }
    score += std::max(0, 12 - static_cast<int>(std::llround(durPenalty)));
    return score;
}

std::optional<LibraryModel::CompanionChart> LibraryModel::findCompanionChartFor(const QString& localPath,
                                                                                const QString& title,
                                                                                const QString& artist,
                                                                                double durationSec) const {
    if (title.trimmed().isEmpty() || m_entries.empty()) {
        return std::nullopt;
    }
    const QString lt = normalizeCompanionMeta(title, true);
    if (lt.size() < 3) {
        return std::nullopt;
    }
    ensureCompanionIndex();
    const auto bucketIt = m_companionByNormTitle.constFind(lt);
    if (bucketIt == m_companionByNormTitle.constEnd()) {
        return std::nullopt;
    }
    const QString cleanLocal = QDir::cleanPath(localPath);
    int bestScore = 0;
    const Entry* bestEntry = nullptr;
    for (const std::size_t idx : bucketIt.value()) {
        const Entry& e = m_entries[idx];
        if (QDir::cleanPath(e.path).compare(cleanLocal, Qt::CaseInsensitive) == 0) {
            continue;
        }
        const int s = companionMatchScore(title, artist, durationSec, e.source, e.title, e.artist, e.duration,
                                          !e.storyboardPath.isEmpty(), !e.videoPath.isEmpty());
        if (s > bestScore) {
            bestScore = s;
            bestEntry = &e;
        }
    }
    if (bestEntry == nullptr || bestScore <= 0) {
        return std::nullopt;
    }
    CompanionChart out;
    out.source = bestEntry->source;
    out.audioPath = bestEntry->path;
    out.videoPath = bestEntry->videoPath;
    out.videoOffsetMs = bestEntry->videoOffsetMs;
    out.storyboardPath = bestEntry->storyboardPath;
    out.previewTimeMs = bestEntry->previewTimeMs;
    return out;
}

QString LibraryModel::matchTrackHint(const QString& title, const QString& artist, double durationSec,
                                     bool allowSwappedOrder, bool allowSubstringFallback) const {
    if (m_entries.empty() || (title.trimmed().isEmpty() && artist.trimmed().isEmpty())) {
        return {};
    }
    ensureTrackMatchIndex();
    auto scoreCandidate = [&](const QString& qTitle, const QString& qArtist) -> std::pair<int, QString> {
        const QString nt = normalizeCompanionMeta(qTitle, true);
        if (nt.size() < 2) {
            return {0, {}};
        }
        const QString na = normalizeCompanionMeta(qArtist, false);
        static const QRegularExpression kSep(
            QStringLiteral(R"((?:\s*(?:[,&/、×]|\bx\b|\bvs\.?\b|\bfeat\.?\b|\bft\.?\b)\s*)+)"),
            QRegularExpression::CaseInsensitiveOption);
        QStringList qaNormParts;
        if (!na.isEmpty()) {
            const QStringList rawParts = qArtist.toCaseFolded().split(kSep, Qt::SkipEmptyParts);
            for (const QString& p : rawParts) {
                const QString np = normalizeCompanionMeta(p, false);
                if (np.size() >= 2) {
                    qaNormParts.append(np);
                }
            }
        }
        const unsigned qQualMask = trackVersionQualifierMask(qTitle);

        int bestScore = 0;
        QString bestPath;

        auto evaluateEntry = [&](std::size_t i, int titleScore) {
            const TrackMatchMeta& meta = m_trackMatchMeta[i];
            if (meta.qualMask != qQualMask) {
                return;
            }
            const Entry& e = m_entries[i];
            int artistScore = 0;
            if (!na.isEmpty()) {
                const QString& ea = meta.normArtist;
                if (!ea.isEmpty()) {
                    if (ea == na) {
                        artistScore = 70;
                    } else if (ea.contains(na) || na.contains(ea)) {
                        artistScore = 55;
                    } else if (!qaNormParts.isEmpty()) {
                        const QStringList eaParts = e.artist.toCaseFolded().split(kSep, Qt::SkipEmptyParts);
                        for (const QString& np : qaNormParts) {
                            for (const QString& q : eaParts) {
                                const QString nq = normalizeCompanionMeta(q, false);
                                if (nq.size() >= 2 && (np == nq || np.contains(nq) || nq.contains(np))) {
                                    artistScore = 50;
                                    break;
                                }
                            }
                            if (artistScore > 0) {
                                break;
                            }
                        }
                    }
                    // Never cross-match two tracks that explicitly name different artists.
                    if (artistScore == 0) {
                        return;
                    }
                } else {
                    // Local file has no artist tag: only accept exact long-title + tight duration match.
                    if (titleScore < 100 || nt.size() < 5) {
                        return;
                    }
                    if (durationSec > 10.0 && e.duration > 10.0 && std::abs(durationSec - e.duration) > 8.0) {
                        return;
                    }
                }
            }

            int durScore = 0;
            if (durationSec > 10.0 && e.duration > 10.0) {
                const double diff = std::abs(durationSec - e.duration);
                const double maxDiff = std::max(18.0, durationSec * 0.14);
                if (diff > maxDiff) {
                    return;
                }
                if (diff <= 5.0) {
                    durScore = 15;
                } else if (diff <= 12.0) {
                    durScore = 8;
                }
            }

            int qualityBonus = 0;
            if (e.isPreferredCopy) {
                qualityBonus += 12;
            }
            if (isLosslessPath(e.path)) {
                qualityBonus += 10;
            }
            if (e.source == QLatin1String("folder")) {
                qualityBonus += 5;
            }

            const int total = titleScore + artistScore + durScore + qualityBonus;
            if (total > bestScore) {
                bestScore = total;
                bestPath = e.path;
            }
        };

        // Fast path: O(1) exact normalized title lookup (resolves >95% of matches in microseconds).
        if (const auto bucketIt = m_entriesByMatchTitle.constFind(nt);
            bucketIt != m_entriesByMatchTitle.constEnd()) {
            for (const std::size_t idx : bucketIt.value()) {
                evaluateEntry(idx, 100);
            }
            if (bestScore >= 100) {
                return {bestScore, bestPath};
            }
        }

        // Secondary fallback: pre-normalized substring scan (zero regexes) when exact title missed.
        if (allowSubstringFallback && nt.size() >= 4) {
            const auto ntLen = nt.size();
            for (std::size_t i = 0; i < m_trackMatchMeta.size(); ++i) {
                const QString& et = m_trackMatchMeta[i].normTitle;
                if (et.size() < 4 || et == nt) {
                    continue;
                }
                const auto shorter = std::min(et.size(), ntLen);
                const auto longer = std::max(et.size(), ntLen);
                if (shorter * 2 >= longer && (et.contains(nt) || nt.contains(et))) {
                    evaluateEntry(i, 60);
                }
            }
        }
        return {bestScore, bestPath};
    };

    auto best = scoreCandidate(title, artist);
    if (allowSwappedOrder && !artist.trimmed().isEmpty()) {
        auto swapped = scoreCandidate(artist, title);
        if (swapped.first > best.first) {
            best = std::move(swapped);
        }
    }
    return best.first >= 80 ? best.second : QString();
}

void LibraryModel::setEntriesForTests(std::vector<Entry> entries) {
    applyEntries(std::move(entries));
}

QVariantList LibraryModel::findLocalLyricsMatches(const QString& title, const QString& artist,
                                                  const QString& excludePath,
                                                  double targetDurationSec) const {
    if (m_entries.empty() || title.trimmed().isEmpty()) {
        return {};
    }

    auto normalizeLyricTitle = [](QString text) -> QString {
        text = text.trimmed().toCaseFolded();
        static const QRegularExpression kSuffixRe(
            QStringLiteral(
                R"(\s*[\(\[\{]\s*(?:tv\s*size|short\s*ver\.?|full\s*ver\.?|game\s*ver\.?|cut(?:\s*ver\.?)?|nightcore|sped\s*up|slowed|official\s*(?:music\s*)?video|mv|pv|hd|hq|flac|lossless|\d+(?:\.\d+)?x|(?:feat\.?|ft\.?|featuring|with)\b[^\)\]\}]*)\s*[\)\]\}]|\s+(?:feat\.?|ft\.?|featuring)\s+.+$)"),
            QRegularExpression::CaseInsensitiveOption);
        text.remove(kSuffixRe);
        QString out;
        out.reserve(text.size());
        for (const QChar ch : text) {
            if (ch.isLetterOrNumber()) {
                out.append(ch);
            }
        }
        return out;
    };

    const QString nt = normalizeLyricTitle(title);
    if (nt.size() < 2) {
        return {};
    }

    const QString cleanExclude = excludePath.trimmed().isEmpty() ? QString() : QDir::cleanPath(excludePath);
    const QString na = normalizeCompanionMeta(artist, false);
    static const QRegularExpression kArtistSep(
        QStringLiteral(R"((?:[,&/、×x]+|\s+(?:feat\.?|ft\.?|featuring|vs\.?|with)\s+))"),
        QRegularExpression::CaseInsensitiveOption);
    const QStringList qaParts = artist.toCaseFolded().split(kArtistSep, Qt::SkipEmptyParts);

    QVariantList out;
    QSet<QString> seenPayloads;

    for (const Entry& e : m_entries) {
        if (!cleanExclude.isEmpty() &&
            QDir::cleanPath(e.path).compare(cleanExclude, Qt::CaseInsensitive) == 0) {
            continue;
        }
        const QString et = normalizeLyricTitle(e.title);
        if (et.size() < 2) {
            continue;
        }
        bool titleMatched = (et == nt);
        if (!titleMatched && nt.size() >= 6 && et.size() >= 6 && (et.contains(nt) || nt.contains(et))) {
            const qsizetype shorter = std::min(et.size(), nt.size());
            const qsizetype longer = std::max(et.size(), nt.size());
            titleMatched = (shorter * 2 >= longer);
        }
        if (!titleMatched) {
            continue;
        }

        std::string rawText;
        const QString customPath = UserLibrary::trackCustomLyricPath(e.path);
        if (!customPath.isEmpty()) {
            if (auto txt = lyrics::readLyricsFileText(std::filesystem::path(customPath.toStdWString()));
                txt && !txt->empty()) {
                rawText = std::move(*txt);
            }
        }
        const std::filesystem::path fsPath(e.path.toStdWString());
        if (rawText.empty()) {
            if (auto txt = lyrics::readSidecarLyricsText(fsPath); txt && !txt->empty()) {
                rawText = std::move(*txt);
            }
        }
        if (rawText.empty()) {
            if (auto embedded = audio::readEmbeddedLyrics(fsPath); embedded && !embedded->empty()) {
                rawText = std::move(*embedded);
            }
        }
        if (rawText.empty()) {
            continue;
        }

        const lyrics::Lyrics parsed = lyrics::parseLyrics(rawText);
        if (parsed.empty()) {
            continue;
        }

        const QString lyr =
            QString::fromUtf8(rawText.data(), static_cast<qsizetype>(rawText.size())).trimmed();
        const QString payloadKey = QString::number(lyr.size()) + QLatin1Char('|') + lyr.left(128);
        if (seenPayloads.contains(payloadKey)) {
            continue;
        }
        seenPayloads.insert(payloadKey);

        bool artistMatched = na.isEmpty();
        if (!artistMatched) {
            const QString ea = normalizeCompanionMeta(e.artist, false);
            if (!ea.isEmpty()) {
                if (ea == na || ea.contains(na) || na.contains(ea)) {
                    artistMatched = true;
                } else {
                    const QStringList eaParts = e.artist.toCaseFolded().split(kArtistSep, Qt::SkipEmptyParts);
                    for (const QString& p : qaParts) {
                        const QString np = normalizeCompanionMeta(p, false);
                        if (np.size() < 2) {
                            continue;
                        }
                        for (const QString& q : eaParts) {
                            const QString nq = normalizeCompanionMeta(q, false);
                            if (nq.size() >= 2 && (np == nq || np.contains(nq) || nq.contains(np))) {
                                artistMatched = true;
                                break;
                            }
                        }
                        if (artistMatched) {
                            break;
                        }
                    }
                }
            }
        }

        QStringList previewLines;
        for (const lyrics::LyricLine& line : parsed.lines) {
            if (line.isInterlude || line.text.empty()) {
                continue;
            }
            const QString t =
                QString::fromUtf8(line.text.data(), static_cast<qsizetype>(line.text.size())).trimmed();
            if (!t.isEmpty()) {
                previewLines.append(t);
                if (previewLines.size() >= 3) {
                    break;
                }
            }
        }

        const double delta =
            (targetDurationSec > 1.0 && e.duration > 1.0) ? std::abs(e.duration - targetDurationSec) : -1.0;

        out.append(QVariantMap{
            {QStringLiteral("title"), e.title},
            {QStringLiteral("artist"), e.artist},
            {QStringLiteral("album"), e.album},
            {QStringLiteral("source"), tr("Local Library")},
            {QStringLiteral("sourceId"), QStringLiteral("local")},
            {QStringLiteral("synced"), parsed.synced},
            {QStringLiteral("instrumental"), false},
            {QStringLiteral("artistMismatch"), !artistMatched},
            {QStringLiteral("durationSec"), e.duration},
            {QStringLiteral("durationDeltaSec"), delta},
            {QStringLiteral("preview"), previewLines.join(QStringLiteral(" / "))},
            {QStringLiteral("lyrics"), lyr},
            {QStringLiteral("trackPath"), e.path},
        });
        if (out.size() >= 8) {
            break;
        }
    }

    std::stable_sort(out.begin(), out.end(), [](const QVariant& a, const QVariant& b) {
        const QVariantMap ma = a.toMap();
        const QVariantMap mb = b.toMap();
        const bool misA = ma.value(QStringLiteral("artistMismatch")).toBool();
        const bool misB = mb.value(QStringLiteral("artistMismatch")).toBool();
        if (misA != misB) {
            return !misA;
        }
        const bool syncA = ma.value(QStringLiteral("synced")).toBool();
        const bool syncB = mb.value(QStringLiteral("synced")).toBool();
        if (syncA != syncB) {
            return syncA;
        }
        const double dA = ma.value(QStringLiteral("durationDeltaSec"), 1e9).toDouble();
        const double dB = mb.value(QStringLiteral("durationDeltaSec"), 1e9).toDouble();
        return (dA < 0.0 ? 1e9 : dA) < (dB < 0.0 ? 1e9 : dB);
    });
    return out;
}

void LibraryModel::requestSharedLocalLyricsAsync(const QString& title, const QString& artist,
                                                 const QString& excludePath, double targetDurationSec) {
    const std::uint64_t gen = ++m_sharedLyricsGeneration;
    if (m_entries.empty() || title.trimmed().isEmpty() || excludePath.trimmed().isEmpty()) {
        return;
    }
    const QString nt = normalizeLyricTitleKey(title);
    if (nt.size() < 2) {
        return;
    }
    ensureLyricTitleIndex();

    struct LyricCandidate {
        QString path;
        QString artist;
        QString customLyricPath;
        double duration = 0.0;
    };

    const QString cleanExclude = QDir::cleanPath(excludePath);
    std::vector<LyricCandidate> candidates;
    auto collectBucket = [&](const std::vector<std::size_t>& idxs) {
        for (const std::size_t idx : idxs) {
            const Entry& e = m_entries[idx];
            if (QDir::cleanPath(e.path).compare(cleanExclude, Qt::CaseInsensitive) == 0) {
                continue;
            }
            if (targetDurationSec > 1.0 && e.duration > 1.0 &&
                std::abs(e.duration - targetDurationSec) > 12.0) {
                continue;
            }
            candidates.push_back(
                {e.path, e.artist, UserLibrary::trackCustomLyricPath(e.path), e.duration});
            if (candidates.size() >= 16) {
                return;
            }
        }
    };

    if (const auto exactIt = m_entriesByLyricTitle.constFind(nt);
        exactIt != m_entriesByLyricTitle.constEnd()) {
        collectBucket(exactIt.value());
    }
    if (candidates.empty() && nt.size() >= 6) {
        for (auto it = m_entriesByLyricTitle.constBegin();
             it != m_entriesByLyricTitle.constEnd() && candidates.size() < 16; ++it) {
            const QString& et = it.key();
            if (et.size() < 6) {
                continue;
            }
            if (et.contains(nt) || nt.contains(et)) {
                const qsizetype shorter = std::min(et.size(), nt.size());
                const qsizetype longer = std::max(et.size(), nt.size());
                if (shorter * 2 >= longer) {
                    collectBucket(it.value());
                }
            }
        }
    }

    if (candidates.empty()) {
        return;
    }

    const QString na = normalizeCompanionMeta(artist, false);
    static const QRegularExpression kArtistSep(
        QStringLiteral(R"((?:[,&/、×x]+|\s+(?:feat\.?|ft\.?|featuring|vs\.?|with)\s+))"),
        QRegularExpression::CaseInsensitiveOption);
    const QStringList qaParts = artist.toCaseFolded().split(kArtistSep, Qt::SkipEmptyParts);
    QPointer<LibraryModel> self(this);
    QThreadPool::globalInstance()->start([self, gen, excludePath, targetDurationSec, na, qaParts,
                                          candidates = std::move(candidates)] {
        struct ScoredHit {
            bool synced = false;
            double delta = 1e9;
            QString text;
        };
        std::optional<ScoredHit> best;

        for (const LyricCandidate& c : candidates) {
            if (!self) {
                return;
            }
            bool artistMatched = na.isEmpty();
            if (!artistMatched) {
                const QString ea = normalizeCompanionMeta(c.artist, false);
                if (!ea.isEmpty()) {
                    if (ea == na || ea.contains(na) || na.contains(ea)) {
                        artistMatched = true;
                    } else {
                        static const QRegularExpression kSep(
                            QStringLiteral(R"((?:[,&/、×x]+|\s+(?:feat\.?|ft\.?|featuring|vs\.?|with)\s+))"),
                            QRegularExpression::CaseInsensitiveOption);
                        const QStringList eaParts =
                            c.artist.toCaseFolded().split(kSep, Qt::SkipEmptyParts);
                        for (const QString& p : qaParts) {
                            const QString np = normalizeCompanionMeta(p, false);
                            if (np.size() < 2) {
                                continue;
                            }
                            for (const QString& q : eaParts) {
                                const QString nq = normalizeCompanionMeta(q, false);
                                if (nq.size() >= 2 && (np == nq || np.contains(nq) || nq.contains(np))) {
                                    artistMatched = true;
                                    break;
                                }
                            }
                            if (artistMatched) {
                                break;
                            }
                        }
                    }
                }
            }
            if (!artistMatched) {
                continue;
            }

            std::string rawText;
            if (!c.customLyricPath.isEmpty()) {
                if (auto txt = lyrics::readLyricsFileText(
                        std::filesystem::path(c.customLyricPath.toStdWString()));
                    txt && !txt->empty()) {
                    rawText = std::move(*txt);
                }
            }
            const std::filesystem::path fsPath(c.path.toStdWString());
            if (rawText.empty()) {
                if (auto txt = lyrics::readSidecarLyricsText(fsPath); txt && !txt->empty()) {
                    rawText = std::move(*txt);
                }
            }
            if (rawText.empty()) {
                if (auto embedded = audio::readEmbeddedLyrics(fsPath); embedded && !embedded->empty()) {
                    rawText = std::move(*embedded);
                }
            }
            if (rawText.empty()) {
                continue;
            }

            const lyrics::Lyrics parsed = lyrics::parseLyrics(rawText);
            if (parsed.empty()) {
                continue;
            }
            const double delta = (targetDurationSec > 1.0 && c.duration > 1.0)
                                     ? std::abs(c.duration - targetDurationSec)
                                     : 1e8;
            const QString lyr =
                QString::fromUtf8(rawText.data(), static_cast<qsizetype>(rawText.size())).trimmed();
            if (!best || (parsed.synced && !best->synced) ||
                (parsed.synced == best->synced && delta < best->delta)) {
                best = ScoredHit{parsed.synced, delta, lyr};
                if (parsed.synced && delta <= 1.0) {
                    break;
                }
            }
        }

        if (!self || !best || best->text.isEmpty()) {
            return;
        }
        QMetaObject::invokeMethod(
            self,
            [self, gen, excludePath, text = std::move(best->text)] {
                if (!self || gen != self->m_sharedLyricsGeneration) {
                    return;
                }
                emit self->sharedLocalLyricsReady(excludePath, text);
            },
            Qt::QueuedConnection);
    });
}

} // namespace opus::ui
