// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/sources/Chart.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <vector>

namespace opus::sources {

struct ScanOptions {
    /// osu! allows one extra level of nesting; Malody keeps charts in <set>/0/. Three covers both.
    int maxDepth = 3;
    /// Checked between entries; when it becomes true the scan stops and returns what it has.
    const std::atomic_bool* cancel = nullptr;
    /// Optional incremental-scan predicate: called for each directory with its modification time
    /// (Unix seconds). Returning true skips descending into that directory (caller reuses cached
    /// tracks for it).
    std::function<bool(const std::filesystem::path&, std::int64_t)> shouldSkipDir;
    /// Optional output map populated with every chart/beatmap directory's mtime during the scan.
    std::map<std::filesystem::path, std::int64_t>* visitedDirMtimes = nullptr;
};

struct ScanStats {
    std::size_t chartSets = 0;
    std::size_t osuCharts = 0;
    std::size_t malodyCharts = 0;
    std::size_t stepmaniaCharts = 0;
    std::size_t quaverCharts = 0;
    std::size_t taikoCharts = 0;
    std::size_t failedCharts = 0;
    std::size_t osbFiles = 0;
};

/// Walks a rhythm-game songs folder (osu! "Songs", a Malody beatmap folder, or a mix) and returns
/// one ChartSet per folder that holds charts, sorted by folder. Read-only; unreadable entries are
/// counted in `stats` and skipped.
/// [thread: worker]
[[nodiscard]] std::vector<ChartSet> scanSongsFolder(const std::filesystem::path& root,
                                                    const ScanOptions& options = {},
                                                    ScanStats* stats = nullptr);

} // namespace opus::sources
