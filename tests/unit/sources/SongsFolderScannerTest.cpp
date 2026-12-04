// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/sources/SongsFolderScanner.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace opus::sources {
namespace {

namespace fs = std::filesystem;

void writeMinimalOsu(const fs::path& filePath, const std::string& title) {
    std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
    out << "osu file format v14\n\n"
        << "[General]\n"
        << "AudioFilename: audio.mp3\n\n"
        << "[Metadata]\n"
        << "Title:" << title << "\n"
        << "Artist:Test Artist\n"
        << "Creator:Mapper\n"
        << "Version:Normal\n\n"
        << "[TimingPoints]\n"
        << "0,500,4,1,0,100,1,0\n";
}

TEST(SongsFolderScanner, ParallelScanIsDeterministicAndThreadSafeWithIncrementalCallbacks) {
    const fs::path root = fs::temp_directory_path() / "opus_parallel_scan_test";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root, ec);

    constexpr int kFolderCount = 12;
    for (int i = 0; i < kFolderCount; ++i) {
        const std::string name = (i < 10 ? "set_0" : "set_") + std::to_string(i);
        const fs::path dir = root / name;
        fs::create_directories(dir, ec);
        writeMinimalOsu(dir / "map.osu", "Track " + std::to_string(i));
        if (i % 3 == 0) {
            std::ofstream osb(dir / "story.osb", std::ios::binary | std::ios::trunc);
            osb << "[Events]\n";
        }
    }

    // 1. Full parallel scan across 12 folders.
    ScanStats fullStats;
    const auto full = scanSongsFolder(root, {}, &fullStats);
    ASSERT_EQ(full.size(), static_cast<std::size_t>(kFolderCount));
    EXPECT_EQ(fullStats.chartSets, static_cast<std::size_t>(kFolderCount));
    EXPECT_EQ(fullStats.osuCharts, static_cast<std::size_t>(kFolderCount));
    EXPECT_EQ(fullStats.osbFiles, 4u);
    for (std::size_t i = 1; i < full.size(); ++i) {
        EXPECT_LT(full[i - 1].folder, full[i].folder);
    }

    // 2. Incremental scan with shouldSkipDir + visitedDirMtimes across worker threads.
    std::map<fs::path, std::int64_t> mtimes;
    std::vector<fs::path> skipped;
    ScanOptions incOpts;
    incOpts.visitedDirMtimes = &mtimes;
    incOpts.shouldSkipDir = [&skipped](const fs::path& dir, std::int64_t) {
        const std::string leaf = dir.filename().string();
        if (leaf.size() == 6 && ((leaf.back() - '0') % 2 == 0)) {
            skipped.push_back(dir);
            return true;
        }
        return false;
    };

    ScanStats incStats;
    const auto partial = scanSongsFolder(root, incOpts, &incStats);
    EXPECT_EQ(mtimes.size(), static_cast<std::size_t>(kFolderCount));
    EXPECT_EQ(skipped.size(), 6u);
    EXPECT_EQ(partial.size(), 6u);
    EXPECT_EQ(incStats.osuCharts, 6u);

    fs::remove_all(root, ec);
}

} // namespace
} // namespace opus::sources
