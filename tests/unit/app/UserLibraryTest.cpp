// SPDX-License-Identifier: GPL-3.0-or-later
#include "UserLibrary.h"

#include "LibraryModel.h"
#include "LyricsModel.h"
#include "PlaybackController.h"

#include <gtest/gtest.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QTemporaryDir>

namespace opus::ui {
namespace {

QCoreApplication& app() {
    static int argc = 1;
    static char name[] = "opus_ui_tests";
    static char* argv[] = {name, nullptr};
    static QCoreApplication instance(argc, argv);
    return instance;
}

class UserLibraryFixture : public ::testing::Test {
protected:
    void SetUp() override {
        app();
        ASSERT_TRUE(m_dir.isValid());
        m_path = m_dir.filePath(QStringLiteral("user.json"));
        UserLibrary::setFilePathForTests(m_path);
    }

    void TearDown() override { UserLibrary::setFilePathForTests({}); }

    QTemporaryDir m_dir;
    QString m_path;
};

TEST_F(UserLibraryFixture, LovePersistsAndMatchesCaseInsensitively) {
    UserLibrary user;
    EXPECT_EQ(user.lovedCount(), 0);
    EXPECT_FALSE(user.isLoved(QStringLiteral("D:/Music/Track.flac")));

    user.toggleLove(QStringLiteral("D:\\Music\\Track.flac"));
    EXPECT_EQ(user.lovedCount(), 1);
    EXPECT_TRUE(user.isLoved(QStringLiteral("d:/music/track.flac")));

    // Reload from disk.
    UserLibrary::setFilePathForTests(m_path);
    UserLibrary reloaded;
    EXPECT_EQ(reloaded.lovedCount(), 1);
    EXPECT_TRUE(reloaded.isLoved(QStringLiteral("D:/Music/Track.flac")));

    // Toggle off removes it cleanly.
    reloaded.toggleLove(QStringLiteral("D:/Music/Track.flac"));
    EXPECT_EQ(reloaded.lovedCount(), 0);
    EXPECT_FALSE(reloaded.isLoved(QStringLiteral("D:/Music/Track.flac")));
}

TEST_F(UserLibraryFixture, PlayCountsAccumulateAndPersist) {
    UserLibrary user;
    const QString track = QStringLiteral("D:/osu!/Songs/Set/audio.mp3");
    EXPECT_EQ(user.playCount(track), 0);

    user.recordPlay(track);
    user.recordPlay(track);
    EXPECT_EQ(user.playCount(track), 2);

    UserLibrary::setFilePathForTests(m_path);
    UserLibrary reloaded;
    EXPECT_EQ(reloaded.playCount(track), 2);
}

TEST_F(UserLibraryFixture, PlaylistsCreateAddRemoveRenameDeleteAndPersist) {
    UserLibrary user;
    const QString id =
        user.createPlaylist(QStringLiteral("Night Drive"), {QStringLiteral("D:\\Music\\A.flac")});
    ASSERT_FALSE(id.isEmpty());
    EXPECT_EQ(user.playlists().size(), 1);

    user.addTrackToPlaylist(id, QStringLiteral("D:/Music/B.mp3"));
    user.addTrackToPlaylist(id, QStringLiteral("d:/music/a.flac")); // duplicate ignored
    EXPECT_EQ(UserLibrary::playlistTracks(id).size(), 2);

    user.renamePlaylist(id, QStringLiteral("Late Night"));
    UserLibrary::setFilePathForTests(m_path);
    UserLibrary reloaded;
    ASSERT_EQ(reloaded.playlists().size(), 1);
    EXPECT_EQ(reloaded.playlists().first().toMap().value(QStringLiteral("name")).toString(),
              QStringLiteral("Late Night"));
    EXPECT_EQ(UserLibrary::playlistTracks(id).size(), 2);

    reloaded.removeTrackFromPlaylist(id, QStringLiteral("D:/Music/A.flac"));
    EXPECT_EQ(UserLibrary::playlistTracks(id).size(), 1);

    reloaded.deletePlaylist(id);
    EXPECT_TRUE(reloaded.playlists().isEmpty());
}

TEST_F(UserLibraryFixture, LyricOffsetAndCustomPathPersistPerTrack) {
    UserLibrary user;
    const QString track = QStringLiteral("D:/Music/Song.flac");
    EXPECT_EQ(user.lyricOffsetMs(track), 0);
    EXPECT_TRUE(user.customLyricPath(track).isEmpty());

    user.setLyricOffsetMs(track, -350);
    user.setCustomLyricPath(track, QStringLiteral("D:/Lyrics/Song.lrc"));

    UserLibrary::setFilePathForTests(m_path);
    UserLibrary reloaded;
    EXPECT_EQ(reloaded.lyricOffsetMs(QStringLiteral("d:\\music\\song.flac")), -350);
    EXPECT_EQ(reloaded.customLyricPath(track), QStringLiteral("D:/Lyrics/Song.lrc"));

    reloaded.setLyricOffsetMs(track, -45200);
    EXPECT_EQ(reloaded.lyricOffsetMs(track), -45200);
    reloaded.setLyricOffsetMs(track, 500000);
    EXPECT_EQ(reloaded.lyricOffsetMs(track), 300000);

    reloaded.setLyricOffsetMs(track, 0);
    EXPECT_EQ(reloaded.lyricOffsetMs(track), 0);
}

TEST_F(UserLibraryFixture, LyricsModelAlignsLargeDjIntroOffsetAndSkipsCredits) {
    LyricsModel model;
    model.loadLrcText(QStringLiteral("[00:00.00]作词 : 李晓杰\n"
                                     "[00:01.00]作曲 : 李晓杰\n"
                                     "[00:12.00]昨日一去不复回\n"
                                     "[00:16.50]哦也开心比什么都贵\n"));

    ASSERT_TRUE(model.alignFirstVocalLineToPosition(48.5));
    EXPECT_EQ(model.offsetMs(), -36500);
    const int idx = model.lineIndexAt(48.5);
    ASSERT_GE(idx, 0);
    EXPECT_EQ(model.lineAt(idx).value(QStringLiteral("text")).toString(), QStringLiteral("昨日一去不复回"));

    ASSERT_TRUE(model.alignLineToPosition(idx + 1, 62.0));
    EXPECT_EQ(model.offsetMs(), -45500);
    EXPECT_EQ(model.lineIndexAt(62.0), idx + 1);
}

TEST_F(UserLibraryFixture, RecentHistoryContainsRecordedTracks) {
    UserLibrary user;
    user.recordPlay(QStringLiteral("D:/Music/First.flac"));
    user.recordPlay(QStringLiteral("D:/Music/Second.flac"));
    const QStringList history = UserLibrary::recentHistoryPaths();
    EXPECT_EQ(history.size(), 2);
    EXPECT_EQ(UserLibrary::trackPlayCount(QStringLiteral("d:\\music\\first.flac")), 1);
}

TEST_F(UserLibraryFixture, MoveTrackInPlaylistPersistsToSqliteUserDb) {
    UserLibrary user;
    const QString a = QStringLiteral("D:/Music/A.flac");
    const QString b = QStringLiteral("D:/Music/B.flac");
    const QString c = QStringLiteral("D:/Music/C.flac");
    const QString id = user.createPlaylist(QStringLiteral("Ordered"), {a, b, c});
    user.moveTrackInPlaylist(id, c, -1); // A, C, B
    user.moveTrackInPlaylist(id, c, -1); // C, A, B

    UserLibrary::setFilePathForTests(m_path);
    const QStringList tracks = UserLibrary::playlistTracks(id);
    ASSERT_EQ(tracks.size(), 3);
    EXPECT_EQ(tracks[0], QStringLiteral("d:/music/c.flac"));
    EXPECT_EQ(tracks[1], QStringLiteral("d:/music/a.flac"));
    EXPECT_EQ(tracks[2], QStringLiteral("d:/music/b.flac"));
}

TEST_F(UserLibraryFixture, ExportAndImportM3u8RoundTrip) {
    UserLibrary user;
    const QString a = QStringLiteral("D:/Music/Track One.flac");
    const QString b = QStringLiteral("D:/Music/Track Two.mp3");
    const QString id = user.createPlaylist(QStringLiteral("Favorites"), {a, b});
    ASSERT_FALSE(id.isEmpty());

    const QUrl outUrl = QUrl::fromLocalFile(m_dir.filePath(QStringLiteral("RoadTrip.m3u8")));
    const QVariantList meta = {
        QVariantMap{{QStringLiteral("path"), a},
                    {QStringLiteral("title"), QStringLiteral("Track One")},
                    {QStringLiteral("artist"), QStringLiteral("Camellia")},
                    {QStringLiteral("duration"), 210.0}},
        QVariantMap{{QStringLiteral("path"), b},
                    {QStringLiteral("title"), QStringLiteral("Track Two")},
                    {QStringLiteral("artist"), QStringLiteral("Tatsh")},
                    {QStringLiteral("duration"), 185.0}},
    };
    ASSERT_TRUE(user.exportPlaylistM3u8(id, outUrl, meta));

    const QVariantMap imported = user.importPlaylistM3u8(outUrl);
    EXPECT_EQ(imported.value(QStringLiteral("name")).toString(), QStringLiteral("RoadTrip"));
    EXPECT_EQ(imported.value(QStringLiteral("count")).toInt(), 2);
    const QString importedId = imported.value(QStringLiteral("id")).toString();
    ASSERT_FALSE(importedId.isEmpty());
    const QStringList importedTracks = UserLibrary::playlistTracks(importedId);
    ASSERT_EQ(importedTracks.size(), 2);
    EXPECT_EQ(importedTracks[0], QStringLiteral("d:/music/track one.flac"));
    EXPECT_EQ(importedTracks[1], QStringLiteral("d:/music/track two.mp3"));
}

TEST_F(UserLibraryFixture, SavedSmartViewsRoundTripThroughSqlite) {
    UserLibrary user;
    EXPECT_TRUE(user.savedViews().isEmpty());
    const QString id = user.saveSmartView(QStringLiteral("Fast Camellia"), QStringLiteral("camellia"),
                                          QStringLiteral("highBpm"), QStringLiteral("duration"), true);
    ASSERT_FALSE(id.isEmpty());

    UserLibrary::setFilePathForTests(m_path);
    UserLibrary reloaded;
    const QVariantList views = reloaded.savedViews();
    ASSERT_EQ(views.size(), 1);
    const QVariantMap v = views[0].toMap();
    EXPECT_EQ(v.value(QStringLiteral("id")).toString(), id);
    EXPECT_EQ(v.value(QStringLiteral("name")).toString(), QStringLiteral("Fast Camellia"));
    EXPECT_EQ(v.value(QStringLiteral("filter")).toString(), QStringLiteral("camellia"));
    EXPECT_EQ(v.value(QStringLiteral("quickFilter")).toString(), QStringLiteral("highBpm"));
    EXPECT_EQ(v.value(QStringLiteral("sortBy")).toString(), QStringLiteral("duration"));
    EXPECT_TRUE(v.value(QStringLiteral("sortDescending")).toBool());

    reloaded.deleteSmartView(id);
    EXPECT_TRUE(reloaded.savedViews().isEmpty());
}

TEST_F(UserLibraryFixture, TrackSpeedAndPitchPersistPerTrack) {
    UserLibrary user;
    const QString track = QStringLiteral("D:/osu!/Songs/FreedomDive/audio.mp3");
    EXPECT_DOUBLE_EQ(UserLibrary::trackSpeed(track), 1.0);
    EXPECT_DOUBLE_EQ(UserLibrary::trackPitchSemitones(track), 0.0);

    UserLibrary::setTrackSpeedPitch(track, 1.25, -2.5);

    UserLibrary::setFilePathForTests(m_path);
    EXPECT_DOUBLE_EQ(UserLibrary::trackSpeed(QStringLiteral("d:\\osu!\\songs\\freedomdive\\audio.mp3")),
                     1.25);
    EXPECT_DOUBLE_EQ(UserLibrary::trackPitchSemitones(track), -2.5);

    UserLibrary::setTrackSpeedPitch(track, 1.0, 0.0);
    UserLibrary::setFilePathForTests(m_path);
    EXPECT_DOUBLE_EQ(UserLibrary::trackSpeed(track), 1.0);
    EXPECT_DOUBLE_EQ(UserLibrary::trackPitchSemitones(track), 0.0);
}

TEST_F(UserLibraryFixture, BackupAndRestoreJsonRoundTrip) {
    UserLibrary user;
    const QString track = QStringLiteral("D:/Music/BackupSong.flac");
    user.toggleLove(track);
    user.recordPlay(track);
    user.setLyricOffsetMs(track, 250);
    const QString plId = user.createPlaylist(QStringLiteral("BackupMix"), {track});
    const QString svId = user.saveSmartView(QStringLiteral("Lossless"), QString(), QStringLiteral("lossless"),
                                            QStringLiteral("title"), false);
    UserLibrary::setTrackSpeedPitch(track, 1.15, -1.0);
    UserLibrary::setTrackCustomVideo(track, QStringLiteral("D:/Videos/BackupSong.mp4"), -450);
    user.setTrackRating(track, 5);
    user.toggleGroupLove(QStringLiteral("album"), QStringLiteral("advantage"));

    const QUrl backupUrl = QUrl::fromLocalFile(m_dir.filePath(QStringLiteral("opus-backup.json")));
    ASSERT_TRUE(user.exportBackupJson(backupUrl));

    // Switch to a brand new empty user.db and import the backup.
    const QString freshPath = m_dir.filePath(QStringLiteral("fresh-user.db"));
    UserLibrary::setFilePathForTests(freshPath);
    UserLibrary restored;
    EXPECT_FALSE(restored.isLoved(track));
    EXPECT_EQ(restored.trackRating(track), 0);
    EXPECT_FALSE(restored.isGroupLoved(QStringLiteral("album"), QStringLiteral("advantage")));
    ASSERT_TRUE(restored.importBackupJson(backupUrl));

    EXPECT_TRUE(restored.isLoved(track));
    EXPECT_EQ(restored.playCount(track), 1);
    EXPECT_EQ(restored.lyricOffsetMs(track), 250);
    EXPECT_EQ(UserLibrary::playlistTracks(plId).size(), 1);
    ASSERT_EQ(restored.savedViews().size(), 1);
    EXPECT_EQ(restored.savedViews()[0].toMap().value(QStringLiteral("id")).toString(), svId);
    EXPECT_DOUBLE_EQ(UserLibrary::trackSpeed(track), 1.15);
    EXPECT_DOUBLE_EQ(UserLibrary::trackPitchSemitones(track), -1.0);
    EXPECT_EQ(UserLibrary::trackCustomVideoPath(track), QStringLiteral("D:/Videos/BackupSong.mp4"));
    EXPECT_EQ(UserLibrary::trackCustomVideoOffsetMs(track), -450);
    EXPECT_EQ(restored.trackRating(track), 5);
    EXPECT_TRUE(restored.isGroupLoved(QStringLiteral("album"), QStringLiteral("advantage")));
}

TEST_F(UserLibraryFixture, TrackMetadataOverridesPersistAndRoundTripBackup) {
    const QString track = QStringLiteral("D:/Music/OverrideTarget.flac");
    {
        UserLibrary user;
        EXPECT_FALSE(user.trackMetaOverride(track).value(QStringLiteral("hasOverride")).toBool());
        user.setTrackMetaOverride(track, QStringLiteral("Custom Title"), QStringLiteral("Custom Artist"),
                                  QStringLiteral("Custom Album"), 192.5);
        const QVariantMap ov = user.trackMetaOverride(track);
        EXPECT_TRUE(ov.value(QStringLiteral("hasOverride")).toBool());
        EXPECT_EQ(ov.value(QStringLiteral("title")).toString(), QStringLiteral("Custom Title"));
        EXPECT_EQ(ov.value(QStringLiteral("artist")).toString(), QStringLiteral("Custom Artist"));
        EXPECT_EQ(ov.value(QStringLiteral("album")).toString(), QStringLiteral("Custom Album"));
        EXPECT_DOUBLE_EQ(ov.value(QStringLiteral("bpm")).toDouble(), 192.5);

        const QUrl backupUrl = QUrl::fromLocalFile(m_dir.filePath(QStringLiteral("meta-backup.json")));
        ASSERT_TRUE(user.exportBackupJson(backupUrl));

        // Reload from SQLite user.db directly.
        UserLibrary::setFilePathForTests(m_path);
        UserLibrary reloaded;
        const auto d = UserLibrary::trackMetaOverrideData(track);
        EXPECT_EQ(d.title, QStringLiteral("Custom Title"));
        EXPECT_EQ(d.artist, QStringLiteral("Custom Artist"));
        EXPECT_EQ(d.album, QStringLiteral("Custom Album"));
        EXPECT_DOUBLE_EQ(d.bpm, 192.5);

        // Restore into a fresh user.db from JSON backup.
        const QString freshPath = m_dir.filePath(QStringLiteral("meta-fresh.db"));
        UserLibrary::setFilePathForTests(freshPath);
        UserLibrary restored;
        ASSERT_TRUE(restored.importBackupJson(backupUrl));
        EXPECT_EQ(restored.trackMetaOverride(track).value(QStringLiteral("title")).toString(),
                  QStringLiteral("Custom Title"));

        // Clear restores empty state and persists.
        restored.clearTrackMetaOverride(track);
        EXPECT_FALSE(restored.trackMetaOverride(track).value(QStringLiteral("hasOverride")).toBool());
    }
}

TEST_F(UserLibraryFixture, RelinksMovedTracksAcrossAllUserData) {
    // Two osu! beatmaps sharing "audio.mp3" + one unique FLAC file that moved drives.
    const QString oldOsu = QStringLiteral("Z:/OldDrive/osu!/Songs/12345 Freedom Dive/audio.mp3");
    const QString newOsu = QStringLiteral("E:/Games/osu!/Songs/12345 Freedom Dive/audio.mp3");
    const QString otherOsu = QStringLiteral("E:/Games/osu!/Songs/99999 Other Map/audio.mp3");
    const QString oldFlac = QStringLiteral("Z:/OldMusic/AlbumA/UniqueMasterpiece.flac");
    const QString newFlac = QStringLiteral("E:/Lossless/RenamedAlbum/UniqueMasterpiece.flac");
    const QString goneTrack = QStringLiteral("Z:/Deleted/CompletelyGone.mp3");

    UserLibrary user;
    user.toggleLove(oldOsu);
    user.recordPlay(oldOsu);
    user.setTrackRating(oldOsu, 5);
    user.setTrackMetaOverride(oldOsu, QStringLiteral("FD Override"), QStringLiteral("xi"), QString(), 222.22);
    UserLibrary::setTrackSpeedPitch(oldOsu, 1.10, 0.5);
    const QString plId = user.createPlaylist(QStringLiteral("Moved"), {oldOsu, oldFlac, goneTrack});
    user.toggleLove(oldFlac);
    user.toggleLove(goneTrack);

    const QVariantMap res = user.relinkMissingTracks({newOsu, otherOsu, newFlac});
    EXPECT_EQ(res.value(QStringLiteral("relinkedCount")).toInt(), 2);
    EXPECT_EQ(res.value(QStringLiteral("missingCount")).toInt(), 1);

    EXPECT_FALSE(user.isLoved(oldOsu));
    EXPECT_TRUE(user.isLoved(newOsu));
    EXPECT_EQ(user.playCount(newOsu), 1);
    EXPECT_EQ(user.trackRating(newOsu), 5);
    EXPECT_DOUBLE_EQ(UserLibrary::trackSpeed(newOsu), 1.10);
    EXPECT_DOUBLE_EQ(UserLibrary::trackPitchSemitones(newOsu), 0.5);
    EXPECT_EQ(user.trackMetaOverride(newOsu).value(QStringLiteral("title")).toString(),
              QStringLiteral("FD Override"));
    EXPECT_TRUE(user.isLoved(newFlac));
    EXPECT_TRUE(user.isLoved(goneTrack)); // unmatched track stays intact
    const QStringList plTracks = UserLibrary::playlistTracks(plId);
    ASSERT_EQ(plTracks.size(), 3);
    EXPECT_TRUE(plTracks[0].endsWith(QStringLiteral("12345 freedom dive/audio.mp3")));
    EXPECT_TRUE(plTracks[1].endsWith(QStringLiteral("uniquemasterpiece.flac")));
}

TEST_F(UserLibraryFixture, WeeklyAndMonthlyListeningStatsFilterByTimeWindow) {
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    constexpr qint64 kDay = 86400000LL;
    const QString a = QStringLiteral("D:/Music/TrackA.flac");
    const QString b = QStringLiteral("D:/Music/TrackB.flac");
    const QString c = QStringLiteral("D:/Music/TrackC.flac");

    {
        UserLibrary user;
        user.recordPlayAtForTests(a, now - 1 * kDay);  // inside 7d & 30d
        user.recordPlayAtForTests(a, now - 3 * kDay);  // inside 7d & 30d
        user.recordPlayAtForTests(b, now - 12 * kDay); // inside 30d only
        user.recordPlayAtForTests(c, now - 45 * kDay); // all-time only
    }

    // Reload from SQLite user.db (schema v7 play_events) to prove persistence.
    UserLibrary::setFilePathForTests(m_path);
    UserLibrary reloaded;

    const QVariantMap week = reloaded.listeningStatsForDays(7);
    EXPECT_EQ(week.value(QStringLiteral("totalPlays")).toInt(), 2);
    EXPECT_EQ(week.value(QStringLiteral("uniquePlayed")).toInt(), 1);
    EXPECT_EQ(week.value(QStringLiteral("activeDays")).toInt(), 2);
    EXPECT_EQ(week.value(QStringLiteral("hourlyPlays")).toList().size(), 24);
    EXPECT_GE(week.value(QStringLiteral("peakHour")).toInt(), 0);
    EXPECT_GE(week.value(QStringLiteral("streakDays")).toInt(), 1);

    const QVariantMap month = reloaded.listeningStatsForDays(30);
    EXPECT_EQ(month.value(QStringLiteral("totalPlays")).toInt(), 3);
    EXPECT_EQ(month.value(QStringLiteral("uniquePlayed")).toInt(), 2);
    EXPECT_EQ(month.value(QStringLiteral("activeDays")).toInt(), 3);

    const QVariantMap all = reloaded.listeningStatsForDays(0);
    EXPECT_EQ(all.value(QStringLiteral("totalPlays")).toInt(), 4);
    EXPECT_EQ(all.value(QStringLiteral("uniquePlayed")).toInt(), 3);
    EXPECT_EQ(all.value(QStringLiteral("activeDays")).toInt(), 4);
}

TEST_F(UserLibraryFixture, RadioStationsPersistAndRoundTripBackup) {
    UserLibrary lib;
    EXPECT_TRUE(lib.addRadioStation(QStringLiteral("Invalid"), QStringLiteral("ftp://bad/url")).isEmpty());

    const QString id1 =
        lib.addRadioStation(QStringLiteral("Opus Hi-Res FM"),
                            QStringLiteral("https://radio.example.com/flac"), QStringLiteral("Lossless"));
    const QString id2 =
        lib.addRadioStation(QStringLiteral("J-Pop Night"),
                            QStringLiteral("http://stream.example.com/jpop.mp3"), QStringLiteral("Anime"));
    ASSERT_FALSE(id1.isEmpty());
    ASSERT_FALSE(id2.isEmpty());
    EXPECT_EQ(lib.radioStations().size(), 2);

    const QUrl backupUrl = QUrl::fromLocalFile(m_dir.filePath(QStringLiteral("radio_backup.json")));
    ASSERT_TRUE(lib.exportBackupJson(backupUrl));

    lib.removeRadioStation(id2);
    EXPECT_EQ(lib.radioStations().size(), 1);

    // Reload from SQLite user.db (schema v8 radio_stations).
    UserLibrary::setFilePathForTests(m_path);
    UserLibrary reloaded;
    ASSERT_EQ(reloaded.radioStations().size(), 1);
    EXPECT_EQ(reloaded.radioStations().first().toMap().value(QStringLiteral("name")).toString(),
              QStringLiteral("Opus Hi-Res FM"));

    // Restore from JSON backup brings back the removed station without duplicating existing ones.
    ASSERT_TRUE(reloaded.importBackupJson(backupUrl));
    EXPECT_EQ(reloaded.radioStations().size(), 2);
}

TEST_F(UserLibraryFixture, PodcastFeedsPersistAndRoundTripBackup) {
    UserLibrary lib;
    EXPECT_TRUE(lib.addPodcastFeed(QStringLiteral("Bad"), QStringLiteral("file:///tmp/rss.xml")).isEmpty());

    const QString id1 = lib.addPodcastFeed(QStringLiteral("Opus Audio Lab"),
                                           QStringLiteral("https://podcast.example.com/rss.xml"),
                                           QStringLiteral("Opus Team"));
    const QString id2 =
        lib.addPodcastFeed(QStringLiteral("Synth Talk"), QStringLiteral("http://synth.example.com/feed.xml"));
    ASSERT_FALSE(id1.isEmpty());
    ASSERT_FALSE(id2.isEmpty());
    EXPECT_EQ(lib.podcastFeeds().size(), 2);

    // Re-subscribing to the same URL updates metadata in-place without duplicating.
    EXPECT_EQ(lib.addPodcastFeed(QStringLiteral("Opus Audio Lab HD"),
                                 QStringLiteral("https://podcast.example.com/rss.xml"),
                                 QStringLiteral("Opus Team")),
              id1);
    EXPECT_EQ(lib.podcastFeeds().size(), 2);

    const QUrl backupUrl = QUrl::fromLocalFile(m_dir.filePath(QStringLiteral("podcast_backup.json")));
    ASSERT_TRUE(lib.exportBackupJson(backupUrl));

    lib.removePodcastFeed(id2);
    EXPECT_EQ(lib.podcastFeeds().size(), 1);

    // Reload from SQLite user.db (schema v9 podcast_feeds).
    UserLibrary::setFilePathForTests(m_path);
    UserLibrary reloaded;
    ASSERT_EQ(reloaded.podcastFeeds().size(), 1);
    EXPECT_EQ(reloaded.podcastFeeds().first().toMap().value(QStringLiteral("title")).toString(),
              QStringLiteral("Opus Audio Lab HD"));

    // Restore from JSON backup brings back the removed podcast without duplicating existing ones.
    ASSERT_TRUE(reloaded.importBackupJson(backupUrl));
    EXPECT_EQ(reloaded.podcastFeeds().size(), 2);
}

TEST(ArtistSplitting, SplitsCollaborationsAndFiltersPlaceholders) {
    LibraryModel::Entry e1;
    e1.artist = QStringLiteral("Camellia (feat. Hatsune Miku)");
    EXPECT_EQ(LibraryModel::artistNames(e1),
              (QStringList{QStringLiteral("Camellia"), QStringLiteral("Hatsune Miku")}));

    LibraryModel::Entry e2;
    e2.artist = QStringLiteral("Yooh vs siromaru");
    EXPECT_EQ(LibraryModel::artistNames(e2),
              (QStringList{QStringLiteral("Yooh"), QStringLiteral("siromaru")}));

    LibraryModel::Entry e3;
    e3.artist = QStringLiteral("Various Artists");
    EXPECT_TRUE(LibraryModel::artistNames(e3).isEmpty());
}

TEST(LibraryProfiles, MapsDefaultAndCustomProfileDbFileNamesSafely) {
    EXPECT_EQ(LibraryModel::profileDbFileName(QString()), QStringLiteral("library.db"));
    EXPECT_EQ(LibraryModel::profileDbFileName(QStringLiteral("default")), QStringLiteral("library.db"));
    EXPECT_EQ(LibraryModel::profileDbFileName(QStringLiteral("HiRes_01")),
              QStringLiteral("library_hires_01.db"));
    // Path traversal / punctuation characters are stripped so cache filenames stay flat inside cache/.
    EXPECT_EQ(LibraryModel::profileDbFileName(QStringLiteral("../evil/name!")),
              QStringLiteral("library_evilname.db"));
}

TEST(DuplicateDeduplication, PrefersLosslessAndLargerCopiesAcrossDuplicateGroups) {
    LibraryModel::Entry mp3;
    mp3.title = QStringLiteral("Freedom Dive");
    mp3.artist = QStringLiteral("xi");
    mp3.path = QStringLiteral("D:/Songs/fd.mp3");
    mp3.fileSize = 6'000'000;

    LibraryModel::Entry smallFlac;
    smallFlac.title = QStringLiteral("Freedom Dive");
    smallFlac.artist = QStringLiteral("xi");
    smallFlac.path = QStringLiteral("D:/Music/fd_16bit.flac");
    smallFlac.fileSize = 28'000'000;

    LibraryModel::Entry hiresFlac;
    hiresFlac.title = QStringLiteral("Freedom Dive");
    hiresFlac.artist = QStringLiteral("xi");
    hiresFlac.path = QStringLiteral("D:/Music/fd_24bit.flac");
    hiresFlac.fileSize = 64'000'000;

    LibraryModel::Entry uniqueSong;
    uniqueSong.title = QStringLiteral("Unique Track");
    uniqueSong.artist = QStringLiteral("Camellia");
    uniqueSong.path = QStringLiteral("D:/Music/unique.ogg");
    uniqueSong.fileSize = 4'000'000;

    std::vector<LibraryModel::Entry> entries = {mp3, smallFlac, hiresFlac, uniqueSong};
    LibraryModel::markDuplicatePreferences(entries);

    EXPECT_TRUE(entries[0].isDuplicate);
    EXPECT_FALSE(entries[0].isPreferredCopy);
    EXPECT_TRUE(entries[1].isDuplicate);
    EXPECT_FALSE(entries[1].isPreferredCopy);
    EXPECT_TRUE(entries[2].isDuplicate);
    EXPECT_TRUE(entries[2].isPreferredCopy);
    EXPECT_FALSE(entries[3].isDuplicate);
    EXPECT_TRUE(entries[3].isPreferredCopy);
}

TEST_F(UserLibraryFixture, ThirdPartyImportMergesRatingsLovedPlaysAndPlaylists) {
    const QString xmlPath = m_dir.filePath(QStringLiteral("iTunes Library.xml"));
    {
        QFile f(xmlPath);
        ASSERT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(R"(<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0">
<dict>
  <key>Tracks</key>
  <dict>
    <key>1</key>
    <dict>
      <key>Track ID</key><integer>1</integer>
      <key>Rating</key><integer>80</integer>
      <key>Loved</key><true/>
      <key>Play Count</key><integer>12</integer>
      <key>Location</key><string>file://localhost/D:/Music/Alpha%20Song.flac</string>
    </dict>
  </dict>
  <key>Playlists</key>
  <array>
    <dict>
      <key>Name</key><string>Migrated Mix</string>
      <key>Playlist Items</key>
      <array>
        <dict><key>Track ID</key><integer>1</integer></dict>
      </array>
    </dict>
  </array>
</dict>
</plist>)");
    }

    UserLibrary lib;
    const QVariantMap res = lib.importThirdPartyLibrary(QUrl::fromLocalFile(xmlPath));
    EXPECT_TRUE(res.value(QStringLiteral("ok")).toBool());
    EXPECT_EQ(res.value(QStringLiteral("format")).toString(), QStringLiteral("itunes-xml"));
    EXPECT_EQ(res.value(QStringLiteral("playlistsImported")).toInt(), 1);
    EXPECT_EQ(res.value(QStringLiteral("tracksRated")).toInt(), 1);
    EXPECT_EQ(res.value(QStringLiteral("tracksLoved")).toInt(), 1);
    EXPECT_EQ(res.value(QStringLiteral("playCountsMerged")).toInt(), 1);

    EXPECT_TRUE(lib.isLoved(QStringLiteral("D:/Music/Alpha Song.flac")));
    EXPECT_EQ(lib.trackRating(QStringLiteral("D:/Music/Alpha Song.flac")), 4);
    EXPECT_EQ(lib.playCount(QStringLiteral("D:/Music/Alpha Song.flac")), 12);

    // Reload from SQLite user.db to prove full persistence.
    UserLibrary::setFilePathForTests(m_path);
    UserLibrary reloaded;
    EXPECT_TRUE(reloaded.isLoved(QStringLiteral("D:/Music/Alpha Song.flac")));
    EXPECT_EQ(reloaded.trackRating(QStringLiteral("D:/Music/Alpha Song.flac")), 4);
    EXPECT_EQ(reloaded.playCount(QStringLiteral("D:/Music/Alpha Song.flac")), 12);
    ASSERT_EQ(reloaded.playlists().size(), 1);
    EXPECT_EQ(reloaded.playlists().at(0).toMap().value(QStringLiteral("name")).toString(),
              QStringLiteral("Migrated Mix"));
}

TEST_F(UserLibraryFixture, NetworkSourcesPersistAndRoundTripBackup) {
    UserLibrary lib;
    const QString id1 = lib.addNetworkSource(QStringLiteral("Home Navidrome"), QStringLiteral("subsonic"),
                                             QStringLiteral("https://music.example.com/"),
                                             QStringLiteral("alice"), QStringLiteral("secret123"));
    const QString id2 = lib.addNetworkSource(QStringLiteral("NAS AList"), QStringLiteral("webdav"),
                                             QStringLiteral("http://192.168.1.2:5244/dav"),
                                             QStringLiteral("admin"), QStringLiteral("pw"));
    EXPECT_FALSE(id1.isEmpty());
    EXPECT_FALSE(id2.isEmpty());
    EXPECT_TRUE(
        lib.addNetworkSource(QStringLiteral("Bad"), QStringLiteral("subsonic"), QStringLiteral("ftp://nope"))
            .isEmpty());

    const QString backupFile = m_dir.filePath(QStringLiteral("backup_net.json"));
    EXPECT_TRUE(lib.exportBackupJson(QUrl::fromLocalFile(backupFile)));

    // Reload from SQLite user.db (schema v10)
    UserLibrary::setFilePathForTests(m_path);
    UserLibrary reloaded;
    ASSERT_EQ(reloaded.networkSources().size(), 2);
    EXPECT_EQ(reloaded.networkSources().at(0).toMap().value(QStringLiteral("name")).toString(),
              QStringLiteral("Home Navidrome"));
    EXPECT_EQ(reloaded.networkSources().at(0).toMap().value(QStringLiteral("kind")).toString(),
              QStringLiteral("subsonic"));
    EXPECT_EQ(reloaded.networkSources().at(0).toMap().value(QStringLiteral("url")).toString(),
              QStringLiteral("https://music.example.com"));

    // Restore into a fresh DB from JSON backup
    const QString freshDb = m_dir.filePath(QStringLiteral("fresh_net.json"));
    UserLibrary::setFilePathForTests(freshDb);
    UserLibrary restored;
    EXPECT_TRUE(restored.importBackupJson(QUrl::fromLocalFile(backupFile)));
    ASSERT_EQ(restored.networkSources().size(), 2);
    restored.removeNetworkSource(
        restored.networkSources().at(0).toMap().value(QStringLiteral("id")).toString());
    EXPECT_EQ(restored.networkSources().size(), 1);
}

TEST_F(UserLibraryFixture, PersonalTagsPersistAndRoundTripBackup) {
    UserLibrary lib;
    const QString track = QStringLiteral("D:/Music/Night.flac");
    lib.addTrackTag(track, QStringLiteral("#Chill"));
    lib.addTrackTag(track, QStringLiteral("Late Night"));
    EXPECT_EQ(lib.trackTags(track), (QStringList{QStringLiteral("chill"), QStringLiteral("late-night")}));
    EXPECT_EQ(UserLibrary::trackTagsJoinedLower(track), "chill late-night");
    EXPECT_EQ(lib.allTags(), (QStringList{QStringLiteral("chill"), QStringLiteral("late-night")}));

    const QString backupFile = m_dir.filePath(QStringLiteral("backup_tags.json"));
    ASSERT_TRUE(lib.exportBackupJson(QUrl::fromLocalFile(backupFile)));

    // Reload from SQLite user.db (schema v11)
    UserLibrary::setFilePathForTests(m_path);
    UserLibrary reloaded;
    EXPECT_EQ(reloaded.trackTags(track),
              (QStringList{QStringLiteral("chill"), QStringLiteral("late-night")}));
    reloaded.removeTrackTag(track, QStringLiteral("chill"));
    EXPECT_EQ(reloaded.trackTags(track), (QStringList{QStringLiteral("late-night")}));

    // Restore from JSON backup brings back both tags cleanly
    ASSERT_TRUE(reloaded.importBackupJson(QUrl::fromLocalFile(backupFile)));
    EXPECT_EQ(reloaded.trackTags(track),
              (QStringList{QStringLiteral("chill"), QStringLiteral("late-night")}));
}

TEST_F(UserLibraryFixture, TrackBookmarksPersistAndRoundTripBackup) {
    UserLibrary lib;
    const QString track = QStringLiteral("D:/Music/Drop.flac");
    lib.addTrackBookmark(track, 92.34, QStringLiteral("Stream Solo"));
    lib.addTrackBookmark(track, 45.0, QStringLiteral("First Drop"));

    const QVariantList bms = lib.trackBookmarks(track);
    ASSERT_EQ(bms.size(), 2);
    // Sorted ascending by position
    EXPECT_DOUBLE_EQ(bms.at(0).toMap().value(QStringLiteral("position")).toDouble(), 45.0);
    EXPECT_EQ(bms.at(0).toMap().value(QStringLiteral("label")).toString(), QStringLiteral("First Drop"));
    EXPECT_DOUBLE_EQ(bms.at(1).toMap().value(QStringLiteral("position")).toDouble(), 92.3);
    EXPECT_EQ(bms.at(1).toMap().value(QStringLiteral("label")).toString(), QStringLiteral("Stream Solo"));

    const QString backupFile = m_dir.filePath(QStringLiteral("backup_bookmarks.json"));
    ASSERT_TRUE(lib.exportBackupJson(QUrl::fromLocalFile(backupFile)));

    // Reload from SQLite user.db (schema v12)
    UserLibrary::setFilePathForTests(m_path);
    UserLibrary reloaded;
    ASSERT_EQ(reloaded.trackBookmarks(track).size(), 2);
    reloaded.removeTrackBookmark(track, 45.0);
    ASSERT_EQ(reloaded.trackBookmarks(track).size(), 1);

    // Restore from JSON backup brings back both bookmarks cleanly
    ASSERT_TRUE(reloaded.importBackupJson(QUrl::fromLocalFile(backupFile)));
    ASSERT_EQ(reloaded.trackBookmarks(track).size(), 2);
}

TEST_F(UserLibraryFixture, CustomEqPresetsPersistAndRoundTripBackup) {
    UserLibrary lib;
    const QString apo1 = QStringLiteral("Preamp: -3.0 dB\nFilter 1: ON PK Fc 100 Hz Gain 3.0 dB Q 1.40");
    const QString apo2 = QStringLiteral("Preamp: -1.5 dB\nFilter 1: ON HSC Fc 8000 Hz Gain 1.5 dB Q 0.71");
    ASSERT_TRUE(lib.saveEqPreset(QStringLiteral("HD 800S Warm"), apo1));
    ASSERT_TRUE(lib.saveEqPreset(QStringLiteral("Desk Speakers"), apo2));
    // Overwriting existing name (case-insensitive) updates in place without duplicating.
    ASSERT_TRUE(lib.saveEqPreset(QStringLiteral("hd 800s warm"), apo2));

    const QVariantList presets = lib.eqPresets();
    ASSERT_EQ(presets.size(), 2);
    EXPECT_EQ(presets.at(0).toMap().value(QStringLiteral("name")).toString(), QStringLiteral("hd 800s warm"));
    EXPECT_EQ(presets.at(0).toMap().value(QStringLiteral("apoText")).toString(), apo2);
    EXPECT_EQ(presets.at(1).toMap().value(QStringLiteral("name")).toString(),
              QStringLiteral("Desk Speakers"));

    const QString backupFile = m_dir.filePath(QStringLiteral("backup_eq.json"));
    ASSERT_TRUE(lib.exportBackupJson(QUrl::fromLocalFile(backupFile)));

    // Reload from SQLite user.db (schema v13)
    UserLibrary::setFilePathForTests(m_path);
    UserLibrary reloaded;
    ASSERT_EQ(reloaded.eqPresets().size(), 2);
    reloaded.deleteEqPreset(QStringLiteral("Desk Speakers"));
    ASSERT_EQ(reloaded.eqPresets().size(), 1);

    // Restore from JSON backup brings back both presets cleanly
    ASSERT_TRUE(reloaded.importBackupJson(QUrl::fromLocalFile(backupFile)));
    ASSERT_EQ(reloaded.eqPresets().size(), 2);
}

TEST_F(UserLibraryFixture, DeduplicatesPlaylistAndExportsListeningHistoryCsv) {
    UserLibrary lib;
    const QString mp3Copy = QStringLiteral("C:/Music/Impulsion.mp3");
    const QString flacCopy = QStringLiteral("C:/Music/Impulsion.flac");
    const QString sameHashCopy = QStringLiteral("D:/osu/Songs/123/audio.ogg");
    const QString distinctSong = QStringLiteral("C:/Music/FreedomDive.flac");

    const QString plId =
        lib.createPlaylist(QStringLiteral("Mix"), {mp3Copy, distinctSong, flacCopy, sameHashCopy});
    ASSERT_FALSE(plId.isEmpty());

    const QVariantList metadata = {
        QVariantMap{{QStringLiteral("path"), mp3Copy},
                    {QStringLiteral("title"), QStringLiteral("Impulsion")},
                    {QStringLiteral("artist"), QStringLiteral("Junk")},
                    {QStringLiteral("duration"), 135.0},
                    {QStringLiteral("audioHash"), QStringLiteral("abc123")},
                    {QStringLiteral("fileSize"), 5000000}},
        QVariantMap{{QStringLiteral("path"), flacCopy},
                    {QStringLiteral("title"), QStringLiteral("Impulsion")},
                    {QStringLiteral("artist"), QStringLiteral("Junk")},
                    {QStringLiteral("duration"), 135.4},
                    {QStringLiteral("audioHash"), QStringLiteral("def456")},
                    {QStringLiteral("fileSize"), 28000000}},
        QVariantMap{{QStringLiteral("path"), sameHashCopy},
                    {QStringLiteral("title"), QStringLiteral("Other Title")},
                    {QStringLiteral("artist"), QStringLiteral("Other Artist")},
                    {QStringLiteral("duration"), 135.0},
                    {QStringLiteral("audioHash"), QStringLiteral("abc123")},
                    {QStringLiteral("fileSize"), 3000000}},
        QVariantMap{{QStringLiteral("path"), distinctSong},
                    {QStringLiteral("title"), QStringLiteral("FREEDOM DiVE, \"Four Dimensions\"")},
                    {QStringLiteral("artist"), QStringLiteral("xi")},
                    {QStringLiteral("duration"), 268.0},
                    {QStringLiteral("audioHash"), QStringLiteral("xyz999")},
                    {QStringLiteral("fileSize"), 45000000}},
    };

    // mp3Copy + flacCopy share title+artist (~duration), and sameHashCopy shares audioHash with mp3Copy:
    // deduplicatePlaylist removes 2 duplicates and promotes the lossless FLAC copy into slot 0.
    EXPECT_EQ(lib.deduplicatePlaylist(plId, metadata), 2);
    EXPECT_EQ(lib.deduplicatePlaylist(plId, metadata), 0);

    const QStringList kept = UserLibrary::playlistTracks(plId);
    ASSERT_EQ(kept.size(), 2);
    EXPECT_TRUE(kept.at(0).endsWith(QStringLiteral("impulsion.flac")));
    EXPECT_TRUE(kept.at(1).endsWith(QStringLiteral("freedomdive.flac")));

    // Record timestamped play events and export RFC 4180 CSV archive.
    lib.recordPlayAtForTests(flacCopy, 1735689600000LL);     // 2025-01-01T00:00:00Z
    lib.recordPlayAtForTests(distinctSong, 1735776000000LL); // 2025-01-02T00:00:00Z

    const QString csvPath = m_dir.filePath(QStringLiteral("history.csv"));
    ASSERT_TRUE(lib.exportListeningHistoryCsv(QUrl::fromLocalFile(csvPath), metadata));

    QFile f(csvPath);
    ASSERT_TRUE(f.open(QIODevice::ReadOnly));
    const QString csv = QString::fromUtf8(f.readAll());
    const QStringList lines = csv.split(u'\n', Qt::SkipEmptyParts);
    ASSERT_EQ(lines.size(), 3);
    EXPECT_EQ(lines.at(0), QStringLiteral("PlayedAtUTC,Title,Artist,PlayCount,Path"));
    // Newest play first, with comma and quotes properly RFC 4180 escaped.
    EXPECT_EQ(lines.at(1),
              QStringLiteral("2025-01-02T00:00:00Z,\"FREEDOM DiVE, \"\"Four Dimensions\"\"\",xi,1,") +
                  distinctSong);
    EXPECT_EQ(lines.at(2), QStringLiteral("2025-01-01T00:00:00Z,Impulsion,Junk,1,") + flacCopy);
}

TEST_F(UserLibraryFixture, ReordersPlaylistPreservingUnlistedTracks) {
    UserLibrary lib;
    const QString a = QStringLiteral("C:/Music/Slow120.flac");
    const QString b = QStringLiteral("C:/Music/Fast200.flac");
    const QString c = QStringLiteral("C:/Music/Mid160.flac");
    const QString unlisted = QStringLiteral("C:/Music/HiddenBonus.flac");

    const QString plId = lib.createPlaylist(QStringLiteral("BPM Set"), {b, a, unlisted, c});
    ASSERT_FALSE(plId.isEmpty());

    // Reorder visible subset [a, c, b] and verify unlisted track is safely preserved at the tail.
    ASSERT_TRUE(lib.reorderPlaylist(plId, {a, c, b, QStringLiteral("C:/Music/NotInPlaylist.mp3")}));
    // Reordering to the identical order is a clean no-op.
    EXPECT_FALSE(lib.reorderPlaylist(plId, {a, c, b}));

    // Verify persistence across SQLite user.db reload.
    UserLibrary::setFilePathForTests(m_path);
    UserLibrary reloaded;
    const QStringList order = UserLibrary::playlistTracks(plId);
    ASSERT_EQ(order.size(), 4);
    EXPECT_TRUE(order.at(0).endsWith(QStringLiteral("slow120.flac")));
    EXPECT_TRUE(order.at(1).endsWith(QStringLiteral("mid160.flac")));
    EXPECT_TRUE(order.at(2).endsWith(QStringLiteral("fast200.flac")));
    EXPECT_TRUE(order.at(3).endsWith(QStringLiteral("hiddenbonus.flac")));
}

TEST_F(UserLibraryFixture, BatchAddsUniqueTracksAndReversesPlaylist) {
    UserLibrary lib;
    const QString a = QStringLiteral("C:/Music/Alpha.flac");
    const QString b = QStringLiteral("C:/Music/Beta.flac");
    const QString c = QStringLiteral("C:/Music/Gamma.flac");

    const QString plId = lib.createPlaylist(QStringLiteral("Batch Mix"), {a});
    ASSERT_FALSE(plId.isEmpty());

    EXPECT_EQ(lib.addTracksToPlaylist(plId, {a, b, b, c}), 2);
    EXPECT_EQ(lib.addTracksToPlaylist(plId, {a, c}), 0);
    EXPECT_TRUE(lib.reversePlaylist(plId));

    UserLibrary::setFilePathForTests(m_path);
    UserLibrary reloaded;
    const QStringList order = UserLibrary::playlistTracks(plId);
    ASSERT_EQ(order.size(), 3);
    EXPECT_TRUE(order.at(0).endsWith(QStringLiteral("gamma.flac")));
    EXPECT_TRUE(order.at(1).endsWith(QStringLiteral("beta.flac")));
    EXPECT_TRUE(order.at(2).endsWith(QStringLiteral("alpha.flac")));
}

TEST_F(UserLibraryFixture, BatchAddsPersonalTagAcrossMultipleTracks) {
    UserLibrary lib;
    const QString a = QStringLiteral("C:/Music/Stream1.flac");
    const QString b = QStringLiteral("C:/Music/Stream2.flac");
    lib.addTrackTag(a, QStringLiteral("#Stamina"));

    EXPECT_EQ(lib.addTagToTracks({a, b, b}, QStringLiteral("  #STAMINA  ")), 1);
    EXPECT_EQ(lib.addTagToTracks({a, b}, QStringLiteral("stamina")), 0);

    UserLibrary::setFilePathForTests(m_path);
    UserLibrary reloaded;
    EXPECT_TRUE(reloaded.trackTags(a).contains(QStringLiteral("stamina")));
    EXPECT_TRUE(reloaded.trackTags(b).contains(QStringLiteral("stamina")));
}

TEST_F(UserLibraryFixture, ShufflesAndDuplicatesPlaylistCleanly) {
    UserLibrary lib;
    const QStringList tracks = {QStringLiteral("C:/Music/T1.flac"), QStringLiteral("C:/Music/T2.flac"),
                                QStringLiteral("C:/Music/T3.flac"), QStringLiteral("C:/Music/T4.flac"),
                                QStringLiteral("C:/Music/T5.flac")};
    const QString id = lib.createPlaylist(QStringLiteral("Main Mix"), tracks);
    ASSERT_FALSE(id.isEmpty());

    const QString copyId = lib.duplicatePlaylist(id, QStringLiteral("Backup"));
    ASSERT_FALSE(copyId.isEmpty());
    EXPECT_NE(copyId, id);
    EXPECT_EQ(lib.playlistTracks(copyId), lib.playlistTracks(id));

    ASSERT_TRUE(lib.shufflePlaylist(id, 1337u));
    const QStringList shuffled = lib.playlistTracks(id);
    EXPECT_EQ(shuffled.size(), tracks.size());
    EXPECT_NE(shuffled, lib.playlistTracks(copyId));

    // Reload from SQLite user.db to prove both shuffled order and cloned playlist persist.
    UserLibrary::setFilePathForTests(m_path);
    UserLibrary reloaded;
    EXPECT_EQ(reloaded.playlistTracks(id), shuffled);
    EXPECT_EQ(reloaded.playlistTracks(copyId).size(), tracks.size());
}

TEST(PracticeLoop, StepsUpCleanlyWithoutOvershootingTarget) {
    EXPECT_DOUBLE_EQ(PlaybackController::nextPracticeSpeed(0.75, 0.05, 1.00), 0.80);
    EXPECT_DOUBLE_EQ(PlaybackController::nextPracticeSpeed(0.97, 0.05, 1.00), 1.00);
    EXPECT_DOUBLE_EQ(PlaybackController::nextPracticeSpeed(1.00, 0.05, 1.00), 1.00);
    EXPECT_DOUBLE_EQ(PlaybackController::nextPracticeSpeed(1.20, 0.05, 1.00), 1.20);
    EXPECT_DOUBLE_EQ(PlaybackController::nextPracticeSpeed(1.10, 0.10, 1.50), 1.20);
}

TEST(ChorusPreview, PicksNextKiaiIntervalOrLoudestWaveformDrop) {
    const std::vector<std::pair<double, double>> kiai = {{42.0, 68.0}, {112.0, 145.0}};
    EXPECT_DOUBLE_EQ(PlaybackController::pickChorusPreviewSeconds(180.0, 10.0, kiai, {}), 42.0);
    EXPECT_DOUBLE_EQ(PlaybackController::pickChorusPreviewSeconds(180.0, 45.0, kiai, {}), 112.0);
    // Past the last Kiai wraps cleanly back to the first Kiai section.
    EXPECT_DOUBLE_EQ(PlaybackController::pickChorusPreviewSeconds(180.0, 120.0, kiai, {}), 42.0);

    // Without Kiai, locates the highest-energy 5-bar drop window in [20%..75%] of the waveform.
    std::vector<double> wf(100, 0.15);
    for (std::size_t i = 55; i < 60; ++i) {
        wf[i] = 0.95;
    }
    EXPECT_NEAR(PlaybackController::pickChorusPreviewSeconds(200.0, 0.0, {}, wf), 110.0, 0.1);

    // Without Kiai or waveform, falls back cleanly to 40%.
    EXPECT_DOUBLE_EQ(PlaybackController::pickChorusPreviewSeconds(200.0, 0.0, {}, {}), 80.0);
}

TEST_F(UserLibraryFixture, OnlineTrackPlayHistoryPersistsAndReloads) {
    UserLibrary lib;
    const QVariantMap onlineTrack{
        {QStringLiteral("pluginId"), QStringLiteral("netease-music")},
        {QStringLiteral("id"), QStringLiteral("186119")},
        {QStringLiteral("title"), QStringLiteral("简单爱")},
        {QStringLiteral("artist"), QStringLiteral("周杰伦")},
        {QStringLiteral("album"), QStringLiteral("范特西")},
        {QStringLiteral("coverUrl"), QStringLiteral("https://p2.music.126.net/test.jpg")},
        {QStringLiteral("source"), QStringLiteral("网易云音乐")},
        {QStringLiteral("duration"), 270.0},
    };
    const QString key = lib.recordOnlinePlay(onlineTrack);
    ASSERT_EQ(key, QStringLiteral("online://netease-music/186119"));
    EXPECT_EQ(lib.playCount(key), 1);
    EXPECT_TRUE(UserLibrary::recentHistoryPaths().contains(key));

    // Reload from SQLite user.db and verify metadata + history survive restart.
    UserLibrary::setFilePathForTests(m_path);
    UserLibrary reloaded;
    EXPECT_EQ(reloaded.playCount(key), 1);
    EXPECT_TRUE(UserLibrary::hasOnlineTrackData(key));
    const QVariantMap meta = reloaded.onlineTrackMeta(key);
    EXPECT_EQ(meta.value(QStringLiteral("title")).toString(), QStringLiteral("简单爱"));
    EXPECT_EQ(meta.value(QStringLiteral("artist")).toString(), QStringLiteral("周杰伦"));
    EXPECT_EQ(meta.value(QStringLiteral("pluginId")).toString(), QStringLiteral("netease-music"));
    EXPECT_EQ(meta.value(QStringLiteral("id")).toString(), QStringLiteral("186119"));
    EXPECT_DOUBLE_EQ(meta.value(QStringLiteral("duration")).toDouble(), 270.0);
}

TEST_F(UserLibraryFixture, RelinksMovedTracksAcrossDrivesAndReportsAccurateVisiblePlaylistCounts) {
    UserLibrary lib;
    const QString oldMoved = QStringLiteral("Z:/OldMusic/VipSongsDownload/Kafu - Fukakai.ncm");
    const QString oldOsu = QStringLiteral("Z:/OldOsu/Songs/2616511 Djxaneiro - Risoku/audio.mp3");
    const QString deletedTrack = QStringLiteral("Z:/DeletedFolder/GoneForever.flac");
    const QString newMoved = QStringLiteral("Y:/Music/VipSongsDownload/Kafu - Fukakai.ncm");
    const QString newOsu = QStringLiteral("Y:/Osu/Songs/2616511 Djxaneiro - Risoku/audio.mp3");
    const QString otherOsu = QStringLiteral("Y:/Osu/Songs/9999999 OtherMap/audio.mp3");

    const QString plId = lib.createPlaylist(QStringLiteral("test"), {oldMoved, oldOsu, deletedTrack});
    ASSERT_FALSE(plId.isEmpty());
    lib.toggleLove(oldMoved);
    lib.recordPlay(oldMoved);
    lib.recordPlay(oldMoved);
    lib.setTrackRating(oldMoved, 5);
    lib.addTrackTag(oldMoved, QStringLiteral("favorite"));

    // Before library sync, playlist reports raw count 3.
    ASSERT_EQ(lib.playlists().size(), 1);
    EXPECT_EQ(lib.playlists().at(0).toMap().value(QStringLiteral("count")).toInt(), 3);

    // Simulate moving D:/Music -> E:/Music while `deletedTrack` is genuinely gone and another beatmap
    // also contains `audio.mp3` (must match strictly by parent folder, never mis-linking to otherOsu).
    const int relinked = UserLibrary::syncWithLibraryPaths({newMoved, newOsu, otherOsu});
    EXPECT_EQ(relinked, 2);

    // Sidebar playlist count must reflect the 2 real playable tracks (not the stale deletedTrack!).
    const QVariantMap plInfo = lib.playlists().at(0).toMap();
    EXPECT_EQ(plInfo.value(QStringLiteral("count")).toInt(), 2);
    EXPECT_EQ(plInfo.value(QStringLiteral("totalCount")).toInt(), 3);
    EXPECT_EQ(plInfo.value(QStringLiteral("missingCount")).toInt(), 1);

    // Moved tracks must be relinked in playlist, loved, play counts, ratings, and tags.
    const QStringList tracks = UserLibrary::playlistTracks(plId);
    ASSERT_EQ(tracks.size(), 3);
    EXPECT_EQ(tracks.at(0), QStringLiteral("y:/music/vipsongsdownload/kafu - fukakai.ncm"));
    EXPECT_EQ(tracks.at(1), QStringLiteral("y:/osu/songs/2616511 djxaneiro - risoku/audio.mp3"));
    EXPECT_TRUE(lib.isLoved(newMoved));
    EXPECT_FALSE(lib.isLoved(oldMoved));
    EXPECT_EQ(lib.playCount(newMoved), 2);
    EXPECT_EQ(lib.trackRating(newMoved), 5);
    EXPECT_TRUE(lib.trackTags(newMoved).contains(QStringLiteral("favorite")));

    // Pruning removes only the genuinely missing entry.
    EXPECT_EQ(lib.pruneMissingPlaylistTracks(plId), 1);
    EXPECT_EQ(lib.playlists().at(0).toMap().value(QStringLiteral("count")).toInt(), 2);
    EXPECT_EQ(lib.playlists().at(0).toMap().value(QStringLiteral("totalCount")).toInt(), 2);

    // Persistence across reload.
    UserLibrary::setFilePathForTests(m_path);
    UserLibrary reloaded;
    EXPECT_TRUE(reloaded.isLoved(newMoved));
    EXPECT_EQ(reloaded.playCount(newMoved), 2);
    EXPECT_EQ(UserLibrary::playlistTracks(plId).size(), 2);
}

TEST(AutoKiai, DetectsChorusClimaxesAndRejectsFlatAmbient) {
    // 200-second song with two clear high-energy choruses (~50..76s and ~125..156s)
    std::vector<double> wf(96, 0.34);
    for (std::size_t i = 24; i <= 36; ++i) {
        wf[i] = 0.90;
    }
    for (std::size_t i = 60; i <= 75; ++i) {
        wf[i] = 0.94;
    }
    const auto ivs = PlaybackController::detectAutoKiaiIntervals(200.0, wf);
    ASSERT_EQ(ivs.size(), 2u);
    EXPECT_NEAR(ivs[0].first, 50.0, 5.0);
    EXPECT_NEAR(ivs[0].second, 77.0, 5.0);
    EXPECT_NEAR(ivs[1].first, 125.0, 5.0);
    EXPECT_NEAR(ivs[1].second, 158.0, 5.0);

    // Flat quiet ambient track has no contrast -> must produce zero auto-Kiai intervals
    std::vector<double> flat(96, 0.25);
    EXPECT_TRUE(PlaybackController::detectAutoKiaiIntervals(200.0, flat).empty());

    // Short jingle (< 35s) -> zero auto-Kiai intervals
    EXPECT_TRUE(PlaybackController::detectAutoKiaiIntervals(20.0, wf).empty());
}

TEST_F(UserLibraryFixture, CustomKiaiIntervalsMergePersistAndRemove) {
    UserLibrary lib;
    const QString key = QStringLiteral("online://netease-music/5201314");

    lib.addTrackKiai(key, 48.2, 74.6);
    lib.addTrackKiai(key, 74.5, 86.0); // overlaps slightly -> merges into [48.2, 86.0]
    lib.addTrackKiai(key, 120.0, 152.3);
    lib.addTrackKiai(key, 10.0, 10.4); // < 1.0 s -> ignored

    auto ivs = UserLibrary::trackKiaiIntervals(key);
    ASSERT_EQ(ivs.size(), 2u);
    EXPECT_NEAR(ivs[0].first, 48.2, 0.05);
    EXPECT_NEAR(ivs[0].second, 86.0, 0.05);
    EXPECT_NEAR(ivs[1].first, 120.0, 0.05);
    EXPECT_NEAR(ivs[1].second, 152.3, 0.05);

    // Survives full SQLite reload
    UserLibrary::setFilePathForTests(m_path);
    UserLibrary reloaded;
    EXPECT_EQ(reloaded.trackKiai(key).size(), 2);

    reloaded.removeTrackKiai(key, 48.2);
    EXPECT_EQ(reloaded.trackKiai(key).size(), 1);
    reloaded.clearTrackKiai(key);
    EXPECT_TRUE(reloaded.trackKiai(key).isEmpty());
}

} // namespace
} // namespace opus::ui
