// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/library/Catalog.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>

namespace opus::library {
namespace {

using sources::Chart;
using sources::ChartSet;

Chart chart(std::string audio, std::string version, double bpm) {
    Chart c;
    c.audioFile = std::move(audio);
    c.title = "Heaven's Fall";
    c.titleUnicode = "ヘヴンズ・フォール";
    c.artist = "Artist";
    c.creator = "Mapper";
    c.version = std::move(version);
    c.mainBpm = bpm;
    return c;
}

std::filesystem::path freshDir(const char* name) {
    const auto dir = std::filesystem::path(testing::TempDir()) / name;
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    return dir;
}

void touch(const std::filesystem::path& path) {
    std::ofstream(path, std::ios::binary) << "x";
}

TEST(Catalog, SpeedVariantsFoldIntoTheirOriginal) {
    const auto dir = freshDir("opus_catalog_set");
    touch(dir / "bg.jpg");
    ChartSet set;
    set.folder = dir;
    set.charts = {chart("audio.mp3", "Lost Age", 200), chart("audio110.mp3", "Lost Age [1.1x Rate]", 220),
                  chart("audio120.mp3", "Lost Age [1.2x Rate]", 240)};
    set.charts[0].background = "bg.jpg";
    set.charts[1].video = "bg.mp4";

    const std::vector<Song> songs = songsFromChartSets({set});
    ASSERT_EQ(songs.size(), 1u);
    const Song& song = songs[0];
    EXPECT_EQ(song.audio, dir / "audio.mp3");
    EXPECT_EQ(song.title, "ヘヴンズ・フォール"); // the original-language title wins
    EXPECT_EQ(song.altTitle, "Heaven's Fall");   // and the romanised one stays searchable
    EXPECT_TRUE(song.altArtist.empty());
    EXPECT_EQ(song.source, SongSource::Osu);
    EXPECT_EQ(song.mapper, "Mapper");
    EXPECT_EQ(song.speedVersions, 2);
    EXPECT_EQ(song.artwork, dir / "bg.jpg");
    EXPECT_FALSE(song.hasVideo); // the video belongs to a variant, not to this audio
}

TEST(Catalog, StraySpacesAroundTitlesAreRemoved) {
    ChartSet set;
    set.folder = freshDir("opus_catalog_spaces");
    set.charts = {chart("audio.mp3", "Normal", 180)};
    set.charts[0].titleUnicode.clear();
    set.charts[0].title = " Legend of Seeker ";
    set.charts[0].artist = "_Sp5";
    const std::vector<Song> songs = songsFromChartSets({set});
    ASSERT_EQ(songs.size(), 1u);
    EXPECT_EQ(songs[0].title, "Legend of Seeker");
    EXPECT_EQ(songs[0].artist, "_Sp5"); // underscores are part of names
    EXPECT_TRUE(songs[0].altTitle.empty());
}

TEST(Catalog, MissingBackgroundLeavesNoArtwork) {
    ChartSet set;
    set.folder = freshDir("opus_catalog_nobg");
    set.charts = {chart("audio.mp3", "Normal", 180)};
    set.charts[0].background = "gone.jpg";
    set.charts[0].video = "gone.mp4";
    const std::vector<Song> songs = songsFromChartSets({set});
    ASSERT_EQ(songs.size(), 1u);
    EXPECT_TRUE(songs[0].artwork.empty());
    EXPECT_FALSE(songs[0].hasVideo);
    EXPECT_TRUE(songs[0].video.empty());
}

TEST(Catalog, ExistingBeatmapVideoResolvesPathAndOffset) {
    const auto dir = freshDir("opus_catalog_video");
    touch(dir / "audio.mp3");
    touch(dir / "pv.avi");
    ChartSet set;
    set.folder = dir;
    set.charts = {chart("audio.mp3", "Hard", 175)};
    set.charts[0].video = "pv.avi";
    set.charts[0].videoOffsetMs = -1250;

    const std::vector<Song> songs = songsFromChartSets({set});
    ASSERT_EQ(songs.size(), 1u);
    EXPECT_TRUE(songs[0].hasVideo);
    EXPECT_EQ(songs[0].video, dir / "pv.avi");
    EXPECT_EQ(songs[0].videoOffsetMs, -1250);
}

TEST(Catalog, MusicFolderFallsBackToTheFileNameAndFindsTheCover) {
    const auto dir = freshDir("opus_catalog_music");
    std::filesystem::create_directories(dir / "Album");
    touch(dir / "Album" / "Some Artist - Some Title.mp3"); // not real audio: no tags readable
    touch(dir / "Album" / "cover.jpg");
    touch(dir / "Album" / "notes.txt");
    touch(dir / "Loose.flac");

    std::vector<Song> songs = scanMusicFolder(dir);
    std::sort(songs.begin(), songs.end(), [](const Song& a, const Song& b) { return a.title < b.title; });
    ASSERT_EQ(songs.size(), 2u);
    EXPECT_EQ(songs[0].title, "Loose");
    EXPECT_TRUE(songs[0].artwork.empty());
    EXPECT_EQ(songs[1].title, "Some Title");
    EXPECT_EQ(songs[1].artist, "Some Artist");
    EXPECT_EQ(songs[1].artwork, dir / "Album" / "cover.jpg");
    EXPECT_EQ(songs[1].source, SongSource::Folder);
}

TEST(Catalog, PackExtractsAlbumAndDropsDeletePlaceholders) {
    const auto dir = freshDir("opus_catalog_pack");
    touch(dir / "real.mp3");
    touch(dir / "real2.mp3");
    touch(dir / "delete.mp3");

    ChartSet set;
    set.folder = dir;
    auto makePackChart = [](std::string audio, std::string ver) {
        Chart c;
        c.audioFile = std::move(audio);
        c.title = "4K Contest Stamina Pack 1";
        c.artist = "Various Artists";
        c.creator = "Packer";
        c.version = std::move(ver);
        c.mainBpm = 200;
        return c;
    };
    set.charts = {
        makePackChart("real.mp3", "(GBC) Camellia (feat. Miku) - DENKOH SEKKA [Mapper] (Diff)"),
        makePackChart("real2.mp3", "(MCNC) DASU - 8 6 [YuEast] (110)"),
        makePackChart("delete.mp3", "(Marathon) - Delete upon download"),
        makePackChart(".mp3", "DELETE THIS DIFFICULTY"),
    };

    const std::vector<Song> songs = songsFromChartSets({set});
    ASSERT_EQ(songs.size(), 2u);
    EXPECT_EQ(songs[0].title, "DENKOH SEKKA");
    EXPECT_EQ(songs[0].artist, "Camellia (feat. Miku)");
    EXPECT_EQ(songs[0].album, "4K Contest Stamina Pack 1");
    EXPECT_EQ(songs[1].title, "8 6");
    EXPECT_EQ(songs[1].artist, "DASU");
    EXPECT_EQ(songs[1].album, "4K Contest Stamina Pack 1");
}

TEST(Catalog, MusicFolderExpandsCueSheetAndHidesRawBackingImage) {
    const auto dir = freshDir("opus_catalog_cue");
    touch(dir / "Album.flac");
    touch(dir / "cover.jpg");
    {
        std::ofstream cue(dir / "Album.cue", std::ios::binary);
        cue << "PERFORMER \"Camellia\"\n"
            << "TITLE \"Heart of Android\"\n"
            << "FILE \"Album.flac\" WAVE\n"
            << "  TRACK 01 AUDIO\n"
            << "    TITLE \"Opening\"\n"
            << "    INDEX 01 00:00:00\n"
            << "  TRACK 02 AUDIO\n"
            << "    TITLE \"Crystallized\"\n"
            << "    INDEX 01 02:30:00\n";
    }

    const std::vector<Song> songs = scanMusicFolder(dir);
    ASSERT_EQ(songs.size(), 2u);
    EXPECT_EQ(songs[0].title, "Opening");
    EXPECT_EQ(songs[0].artist, "Camellia");
    EXPECT_EQ(songs[0].album, "Heart of Android");
    EXPECT_EQ(songs[0].trackNumber, 1);
    EXPECT_DOUBLE_EQ(songs[0].cueStartSeconds, 0.0);
    EXPECT_DOUBLE_EQ(songs[0].cueEndSeconds, 150.0);
    EXPECT_DOUBLE_EQ(songs[0].durationSeconds, 150.0);
    EXPECT_EQ(songs[0].artwork, dir / "cover.jpg");

    EXPECT_EQ(songs[1].title, "Crystallized");
    EXPECT_EQ(songs[1].trackNumber, 2);
    EXPECT_DOUBLE_EQ(songs[1].cueStartSeconds, 150.0);
    EXPECT_DOUBLE_EQ(songs[1].cueEndSeconds, -1.0);
}

TEST(Catalog, AudioExtensionsAreCaseInsensitive) {
    EXPECT_TRUE(isAudioExtension(".FLAC"));
    EXPECT_TRUE(isAudioExtension(".mp3"));
    EXPECT_TRUE(isAudioExtension(".dsf"));
    EXPECT_TRUE(isAudioExtension(".DFF"));
    EXPECT_FALSE(isAudioExtension(".osu"));
    EXPECT_FALSE(isAudioExtension(".jpg"));
}

TEST(Catalog, InfersTagsFromStructuredFilenamesWithoutManglingRatesOrYears) {
    {
        const FilenameTags t = inferTagsFromFilename("01. Camellia - Crystallized");
        EXPECT_EQ(t.discNumber, 0);
        EXPECT_EQ(t.trackNumber, 1);
        EXPECT_EQ(t.artist, "Camellia");
        EXPECT_EQ(t.title, "Crystallized");
    }
    {
        const FilenameTags t = inferTagsFromFilename("1-03. Laur \xE2\x80\x93 Sound Chimera");
        EXPECT_EQ(t.discNumber, 1);
        EXPECT_EQ(t.trackNumber, 3);
        EXPECT_EQ(t.artist, "Laur");
        EXPECT_EQ(t.title, "Sound Chimera");
    }
    {
        const FilenameTags t = inferTagsFromFilename("05 - Yooh - MariannE");
        EXPECT_EQ(t.trackNumber, 5);
        EXPECT_EQ(t.artist, "Yooh");
        EXPECT_EQ(t.title, "MariannE");
    }
    {
        const FilenameTags t = inferTagsFromFilename("04 Opening Theme");
        EXPECT_EQ(t.trackNumber, 4);
        EXPECT_TRUE(t.artist.empty());
        EXPECT_EQ(t.title, "Opening Theme");
    }
    {
        const FilenameTags t = inferTagsFromFilename("12 Artist - Track Name");
        EXPECT_EQ(t.trackNumber, 12);
        EXPECT_EQ(t.artist, "Artist");
        EXPECT_EQ(t.title, "Track Name");
    }
    // Guardrails: never strip rate prefixes, years, or numeric titles without delimiters.
    {
        const FilenameTags t = inferTagsFromFilename("1.05x Endymion");
        EXPECT_EQ(t.trackNumber, 0);
        EXPECT_EQ(t.discNumber, 0);
        EXPECT_EQ(t.title, "1.05x Endymion");
    }
    {
        const FilenameTags t = inferTagsFromFilename("07th Expansion - Umineko");
        EXPECT_EQ(t.trackNumber, 0);
        EXPECT_EQ(t.artist, "07th Expansion");
        EXPECT_EQ(t.title, "Umineko");
    }
    {
        const FilenameTags t = inferTagsFromFilename("99 Red Balloons");
        EXPECT_EQ(t.trackNumber, 0);
        EXPECT_TRUE(t.artist.empty());
        EXPECT_EQ(t.title, "99 Red Balloons");
    }
    {
        const FilenameTags t = inferTagsFromFilename("2024 Remix");
        EXPECT_EQ(t.trackNumber, 0);
        EXPECT_EQ(t.title, "2024 Remix");
    }
}

} // namespace
} // namespace opus::library
