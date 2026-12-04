// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/sources/GeometryDashMetadata.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>

namespace opus::sources {
namespace {

namespace fs = std::filesystem;

struct TempDir {
    fs::path path;
    explicit TempDir(const char* name) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path =
            fs::temp_directory_path() / (std::string("opus_gd_test_") + name + "_" + std::to_string(stamp));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

TEST(GeometryDashMetadataTest, DetectsSaveDataFolderAndResourcesFolder) {
    TempDir saveDir("save");
    EXPECT_FALSE(isGeometryDashFolder(saveDir.path));
    {
        std::ofstream(saveDir.path / "CCGameManager.dat") << "stub";
    }
    EXPECT_TRUE(isGeometryDashFolder(saveDir.path));

    TempDir steamRoot("steam");
    const fs::path resources = steamRoot.path / "Geometry Dash" / "Resources";
    fs::create_directories(resources);
    EXPECT_TRUE(isGeometryDashFolder(resources));
}

TEST(GeometryDashMetadataTest, MapsOfficialOstAndNewgroundsIds) {
    const auto stereo = lookupGeometryDashTrack("StereoMadness");
    ASSERT_TRUE(stereo.has_value());
    EXPECT_EQ(stereo->title, "Stereo Madness");
    EXPECT_EQ(stereo->artist, "ForeverBound");
    EXPECT_EQ(stereo->album, "Geometry Dash OST");
    EXPECT_EQ(stereo->trackNumber, 1);

    const auto deadlocked = lookupGeometryDashTrack("deadlocked");
    ASSERT_TRUE(deadlocked.has_value());
    EXPECT_EQ(deadlocked->title, "Deadlocked");
    EXPECT_EQ(deadlocked->artist, "F-777");
    EXPECT_EQ(deadlocked->trackNumber, 20);

    const auto ng = lookupGeometryDashTrack("467339");
    ASSERT_TRUE(ng.has_value());
    EXPECT_EQ(ng->title, "Newgrounds #467339");
    EXPECT_EQ(ng->album, "Geometry Dash · Newgrounds");
    EXPECT_EQ(ng->trackNumber, 0);

    EXPECT_FALSE(lookupGeometryDashTrack("MyRandomSong").has_value());
}

TEST(GeometryDashMetadataTest, FiltersOutGameplaySfxWhileKeepingSongs) {
    EXPECT_TRUE(isGeometryDashSfxFile("explode_11", ".ogg"));
    EXPECT_TRUE(isGeometryDashSfxFile("playSound_01", ".ogg"));
    EXPECT_TRUE(isGeometryDashSfxFile("chestOpen01", ".mp3"));
    EXPECT_TRUE(isGeometryDashSfxFile("quitSound_01", ".ogg"));

    EXPECT_FALSE(isGeometryDashSfxFile("StereoMadness", ".mp3"));
    EXPECT_FALSE(isGeometryDashSfxFile("Deadlocked", ".mp3"));
    EXPECT_FALSE(isGeometryDashSfxFile("467339", ".mp3"));
    EXPECT_FALSE(isGeometryDashSfxFile("512345", ".ogg"));
}

} // namespace
} // namespace opus::sources
