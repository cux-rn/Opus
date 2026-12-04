// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/library/LibraryDatabase.h"

#include "opus/library/SearchText.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>

namespace opus::library {
namespace {

class LibraryDatabaseFixture : public ::testing::Test {
protected:
    void SetUp() override {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        m_dir = std::filesystem::temp_directory_path() / ("opus_libdb_test_" + std::to_string(stamp));
        std::filesystem::create_directories(m_dir);
        m_dbPath = m_dir / "library.db";
    }

    void TearDown() override {
        std::error_code ec;
        std::filesystem::remove_all(m_dir, ec);
    }

    std::filesystem::path m_dir;
    std::filesystem::path m_dbPath;
};

TEST_F(LibraryDatabaseFixture, RoundTripsTracksFolderMtimesAndFts5PhoneticSearch) {
    TrackRecord t1;
    t1.path = "D:/Music/Jay/QingHuaCi.flac";
    t1.normPath = "d:/music/jay/qinghuaci.flac";
    t1.parentDir = "d:/music/jay";
    t1.title = "青花瓷";
    t1.artist = "周杰伦";
    t1.album = "我很忙";
    t1.source = "folder";
    t1.phonetic = toPhoneticTokens(t1.title) + " " + toPhoneticTokens(t1.artist);
    t1.searchKey = buildSearchKey(t1.title, t1.artist, t1.album, "");
    t1.duration = 239.5;
    t1.trackNumber = 3;
    t1.discNumber = 1;
    t1.addedAt = 1700000100;
    t1.fileMtime = 1700000100;
    t1.fileSize = 28412000;

    TrackRecord t2;
    t2.path = "D:/osu!/Songs/1000/audio.mp3";
    t2.normPath = "d:/osu!/songs/1000/audio.mp3";
    t2.parentDir = "d:/osu!/songs/1000";
    t2.title = "しゃくねつ Beach Side Bunny";
    t2.artist = "DJ Mass MAD Izm*";
    t2.mapper = "krystal";
    t2.source = "osu";
    t2.phonetic = toPhoneticTokens(t2.title);
    t2.searchKey = buildSearchKey(t2.title, t2.artist, "", t2.mapper);
    t2.bpm = 153.0;
    t2.speedVersions = 2;
    t2.hasVideo = true;
    t2.videoPath = "D:/osu!/Songs/1000/bg.mp4";
    t2.videoOffsetMs = -420;
    t2.storyboardPath = "D:/osu!/Songs/1000/map.osu";
    t2.beatmapHashes = {"abc123", "def456"};
    t2.addedAt = 1700000200;

    const std::unordered_map<std::string, std::int64_t> folderMtimes{
        {"d:/osu!/songs/1000", 1700000999},
    };

    {
        auto db = LibraryDatabase::open(m_dbPath);
        ASSERT_TRUE(db.has_value()) << db.error().message;
        const auto saved = db->replaceAll({t1, t2}, folderMtimes);
        ASSERT_TRUE(saved.has_value()) << saved.error().message;
        EXPECT_EQ(db->trackCount(), 2);
    }

    // Re-open from disk and verify everything survived + FTS5 queries work.
    auto reopened = LibraryDatabase::open(m_dbPath);
    ASSERT_TRUE(reopened.has_value()) << reopened.error().message;

    const auto loaded = reopened->loadAll();
    ASSERT_TRUE(loaded.has_value()) << loaded.error().message;
    ASSERT_EQ(loaded->size(), 2u);
    EXPECT_EQ((*loaded)[0].title, "青花瓷");
    EXPECT_EQ((*loaded)[0].fileSize, 28412000);
    EXPECT_EQ((*loaded)[1].beatmapHashes.size(), 2u);
    EXPECT_TRUE((*loaded)[1].hasVideo);
    EXPECT_EQ((*loaded)[1].videoPath, "D:/osu!/Songs/1000/bg.mp4");
    EXPECT_EQ((*loaded)[1].videoOffsetMs, -420);
    EXPECT_EQ((*loaded)[1].storyboardPath, "D:/osu!/Songs/1000/map.osu");

    const auto mtimes = reopened->loadFolderMtimes();
    ASSERT_TRUE(mtimes.has_value());
    EXPECT_EQ(mtimes->at("d:/osu!/songs/1000"), 1700000999);

    // FTS5 Pinyin prefix search ("qing" + "zjl")
    const auto pyHits = reopened->searchNormPaths("qing zjl");
    ASSERT_TRUE(pyHits.has_value()) << pyHits.error().message;
    EXPECT_EQ(pyHits->size(), 1u);
    EXPECT_TRUE(pyHits->contains(t1.normPath));

    // FTS5 Kana-Romaji prefix search ("shakunetsu") + special quotes safety
    const auto romajiHits = reopened->searchNormPaths("shakunetsu");
    ASSERT_TRUE(romajiHits.has_value()) << romajiHits.error().message;
    EXPECT_EQ(romajiHits->size(), 1u);
    EXPECT_TRUE(romajiHits->contains(t2.normPath));

    const auto quotedHits = reopened->searchNormPaths(R"("beach" mad*)");
    ASSERT_TRUE(quotedHits.has_value()) << quotedHits.error().message;
    EXPECT_TRUE(quotedHits->contains(t2.normPath));

    // Loudness cache persists and survives a full catalog replaceAll().
    const LoudnessEntry le{1700000100, 28412000, -7.4, 0.96};
    ASSERT_TRUE(reopened->saveLoudness(t1.normPath, le).has_value());
    ASSERT_TRUE(reopened->saveAlbumLoudness("我很忙", AlbumLoudnessEntry{10, -8.2, 0.99}).has_value());
    ASSERT_TRUE(reopened->replaceAll({t1}, folderMtimes).has_value());
    const auto loadedLoudness = reopened->loadLoudness(t1.normPath);
    ASSERT_TRUE(loadedLoudness.has_value());
    EXPECT_DOUBLE_EQ(loadedLoudness->gainDb, -7.4);
    EXPECT_DOUBLE_EQ(loadedLoudness->peak, 0.96);
    EXPECT_EQ(reopened->albumLoudnessCount(), 1);
    const auto loadedAlbum = reopened->loadAlbumLoudness("我很忙");
    ASSERT_TRUE(loadedAlbum.has_value());
    EXPECT_EQ(loadedAlbum->trackCount, 10);
    EXPECT_DOUBLE_EQ(loadedAlbum->gainDb, -8.2);
    EXPECT_DOUBLE_EQ(loadedAlbum->peak, 0.99);

    // AudioHash cache persists across clearIndex() and batch writes round-trip cleanly.
    ASSERT_TRUE(reopened
                    ->saveAudioHash(t1.normPath,
                                    AudioHashEntry{1700000100, 28412000, "0123456789abcdef0123456789abcdef"})
                    .has_value());
    ASSERT_TRUE(reopened
                    ->saveAudioHashBatch({{t2.normPath, AudioHashEntry{1700000200, 5120000,
                                                                       "0123456789abcdef0123456789abcdef"}}})
                    .has_value());
    EXPECT_EQ(reopened->audioHashCount(), 2);
    ASSERT_TRUE(reopened->clearIndex().has_value());
    EXPECT_EQ(reopened->trackCount(), 0);
    EXPECT_EQ(reopened->audioHashCount(), 2);
    const auto loadedHash = reopened->loadAudioHash(t1.normPath);
    ASSERT_TRUE(loadedHash.has_value());
    EXPECT_EQ(loadedHash->audioHash, "0123456789abcdef0123456789abcdef");
    const auto allHashes = reopened->loadAllAudioHashes();
    ASSERT_TRUE(allHashes.has_value());
    EXPECT_EQ(allHashes->size(), 2u);
}

TEST_F(LibraryDatabaseFixture, PersistsBeatGridCacheAndBackfillsTrackBpmOnlyWhenUnset) {
    TrackRecord untagged;
    untagged.path = "D:/Music/water.flac";
    untagged.normPath = "d:/music/water.flac";
    untagged.parentDir = "d:/music";
    untagged.title = "WATER";
    untagged.source = "folder";
    untagged.bpm = 0.0;
    untagged.fileMtime = 1700001000;
    untagged.fileSize = 42000000;

    TrackRecord cueTrack;
    cueTrack.path = "D:/Music/album.flac";
    cueTrack.normPath = "d:/music/album.flac#cue=2@185000";
    cueTrack.parentDir = "d:/music";
    cueTrack.title = "Track 2";
    cueTrack.source = "folder";
    cueTrack.cueStart = 185.0;
    cueTrack.cueEnd = 390.0;
    cueTrack.bpm = 0.0;
    cueTrack.fileMtime = 1700001500;
    cueTrack.fileSize = 240000000;

    TrackRecord tagged;
    tagged.path = "D:/osu/Songs/123/audio.mp3";
    tagged.normPath = "d:/osu/songs/123/audio.mp3";
    tagged.parentDir = "d:/osu/songs/123";
    tagged.title = "Tagged Chart";
    tagged.source = "osu";
    tagged.bpm = 180.0;
    tagged.fileMtime = 1700002000;
    tagged.fileSize = 4500000;

    {
        auto db = LibraryDatabase::open(m_dbPath);
        ASSERT_TRUE(db.has_value()) << db.error().message;
        ASSERT_TRUE(db->replaceAll({untagged, cueTrack, tagged}, {}).has_value());

        const BeatGridCacheEntry entry{
            .fileMtime = untagged.fileMtime,
            .fileSize = untagged.fileSize,
            .algoVersion = 42,
            .primaryBpm = 170.0,
            .confidence = 0.84,
            .segmentsBlob = "331.990,352.9412,4",
        };
        ASSERT_TRUE(db->saveBeatGrid(untagged.normPath, entry).has_value());
        EXPECT_EQ(db->beatGridCount(), 1);

        // Backfill updates untagged regular & CUE tracks (bpm == 0) but preserves authored bpm == 180.
        ASSERT_TRUE(db->backfillTrackBpm(untagged.normPath, 0.0, 170.0).has_value());
        ASSERT_TRUE(db->backfillTrackBpm("d:/music/album.flac", 185.0, 132.0).has_value());
        ASSERT_TRUE(db->backfillTrackBpm(tagged.normPath, 0.0, 125.0).has_value());

        auto rows = db->loadAll();
        ASSERT_TRUE(rows.has_value());
        ASSERT_EQ(rows->size(), 3u);
        EXPECT_NEAR((*rows)[0].bpm, 170.0, 1e-6);
        EXPECT_NEAR((*rows)[1].bpm, 132.0, 1e-6);
        EXPECT_NEAR((*rows)[2].bpm, 180.0, 1e-6);
    }

    // Survives close/reopen and clearIndex().
    auto reopened = LibraryDatabase::open(m_dbPath);
    ASSERT_TRUE(reopened.has_value());
    ASSERT_TRUE(reopened->clearIndex().has_value());
    EXPECT_EQ(reopened->trackCount(), 0);
    EXPECT_EQ(reopened->beatGridCount(), 1);

    const auto loaded = reopened->loadBeatGrid(untagged.normPath);
    ASSERT_TRUE(loaded.has_value());
    EXPECT_EQ(loaded->fileMtime, untagged.fileMtime);
    EXPECT_EQ(loaded->fileSize, untagged.fileSize);
    EXPECT_EQ(loaded->algoVersion, 42);
    EXPECT_NEAR(loaded->primaryBpm, 170.0, 1e-6);
    EXPECT_NEAR(loaded->confidence, 0.84, 1e-6);
    EXPECT_EQ(loaded->segmentsBlob, "331.990,352.9412,4");

    const auto all = reopened->loadAllBeatGrids();
    ASSERT_TRUE(all.has_value());
    EXPECT_EQ(all->size(), 1u);
}

} // namespace
} // namespace opus::library
