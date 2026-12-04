// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/sources/SongsFolderScanner.h"

#include "opus/sources/MalodyChartParser.h"
#include "opus/sources/OsuFileParser.h"
#include "opus/sources/QuaverChartParser.h"
#include "opus/sources/StepManiaParser.h"
#include "opus/sources/TaikoChartParser.h"
#include "opus/sources/Text.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <system_error>
#include <thread>

namespace opus::sources {

namespace fs = std::filesystem;

namespace {

std::int64_t dirMtimeSeconds(const fs::directory_entry& entry) {
    std::error_code ec;
    const auto ft = entry.last_write_time(ec);
    if (ec) {
        return 0;
    }
    const auto sys = std::chrono::clock_cast<std::chrono::system_clock>(ft);
    return std::chrono::duration_cast<std::chrono::seconds>(sys.time_since_epoch()).count();
}

void processRegularFile(const fs::path& filePath, std::map<fs::path, ChartSet>& sets, ScanStats& local) {
    const std::string ext = text::toLowerAscii(text::toUtf8(filePath.extension()));
    if (ext == ".osu" || ext == ".mc" || ext == ".sm" || ext == ".ssc" || ext == ".qua" || ext == ".tja") {
        const bool osu = ext == ".osu";
        const bool malody = ext == ".mc";
        const bool quaver = ext == ".qua";
        const bool taiko = ext == ".tja";
        auto chart = osu      ? parseOsuFile(filePath)
                     : malody ? parseMalodyFile(filePath)
                     : quaver ? parseQuaverFile(filePath)
                     : taiko  ? parseTaikoFile(filePath)
                              : parseStepManiaFile(filePath);
        if (chart) {
            ChartSet& set = sets[filePath.parent_path()];
            set.folder = filePath.parent_path();
            set.charts.push_back(std::move(*chart));
            if (osu) {
                ++local.osuCharts;
            } else if (malody) {
                ++local.malodyCharts;
            } else if (quaver) {
                ++local.quaverCharts;
            } else if (taiko) {
                ++local.taikoCharts;
            } else {
                ++local.stepmaniaCharts;
            }
        } else {
            ++local.failedCharts;
        }
    } else if (ext == ".osb") {
        const OsbInspection osb = inspectOsbFile(filePath);
        if (osb.hasVisualSprites || !osb.video.empty()) {
            ChartSet& set = sets[filePath.parent_path()];
            set.folder = filePath.parent_path();
            if (osb.hasVisualSprites) {
                set.hasOsbFile = true;
            }
            if (set.osbVideo.empty() && !osb.video.empty()) {
                set.osbVideo = osb.video;
                set.osbVideoOffsetMs = osb.videoOffsetMs;
            }
        }
        ++local.osbFiles;
    }
}

void scanSubtree(const fs::path& dirRoot, const ScanOptions& options, std::mutex& cbMutex,
                 std::map<fs::path, ChartSet>& sets, ScanStats& local) {
    std::error_code ec;
    fs::recursive_directory_iterator it(dirRoot, fs::directory_options::skip_permission_denied, ec);
    const fs::recursive_directory_iterator end;
    while (!ec && it != end) {
        if (options.cancel != nullptr && options.cancel->load(std::memory_order_relaxed)) {
            break;
        }
        const fs::directory_entry& entry = *it;
        if (entry.is_directory(ec)) {
            const std::int64_t mtime = dirMtimeSeconds(entry);
            bool skip = false;
            if (mtime != 0 && (options.visitedDirMtimes != nullptr || options.shouldSkipDir)) {
                std::lock_guard<std::mutex> lock(cbMutex);
                if (options.visitedDirMtimes != nullptr) {
                    (*options.visitedDirMtimes)[entry.path()] = mtime;
                }
                if (options.shouldSkipDir) {
                    skip = options.shouldSkipDir(entry.path(), mtime);
                }
            }
            // Entries inside `dirRoot` are 1 level deeper than top-level entries under `root`.
            if (skip || (it.depth() + 1) >= options.maxDepth) {
                it.disable_recursion_pending();
            }
        } else if (entry.is_regular_file(ec)) {
            processRegularFile(entry.path(), sets, local);
        }
        it.increment(ec);
        if (ec) {
            ec.clear();
        }
    }
}

void mergeStats(ScanStats& dst, const ScanStats& src) {
    dst.osuCharts += src.osuCharts;
    dst.malodyCharts += src.malodyCharts;
    dst.stepmaniaCharts += src.stepmaniaCharts;
    dst.quaverCharts += src.quaverCharts;
    dst.taikoCharts += src.taikoCharts;
    dst.failedCharts += src.failedCharts;
    dst.osbFiles += src.osbFiles;
}

} // namespace

std::vector<ChartSet> scanSongsFolder(const fs::path& root, const ScanOptions& options, ScanStats* stats) {
    ScanStats local;
    std::map<fs::path, ChartSet> sets;
    std::vector<fs::path> topDirs;

    std::error_code ec;
    fs::directory_iterator topIt(root, fs::directory_options::skip_permission_denied, ec);
    const fs::directory_iterator topEnd;
    while (!ec && topIt != topEnd) {
        if (options.cancel != nullptr && options.cancel->load(std::memory_order_relaxed)) {
            break;
        }
        const fs::directory_entry& entry = *topIt;
        if (entry.is_directory(ec)) {
            const std::int64_t mtime = dirMtimeSeconds(entry);
            if (options.visitedDirMtimes != nullptr && mtime != 0) {
                (*options.visitedDirMtimes)[entry.path()] = mtime;
            }
            const bool skip =
                options.shouldSkipDir && mtime != 0 && options.shouldSkipDir(entry.path(), mtime);
            if (!skip && options.maxDepth > 0) {
                topDirs.push_back(entry.path());
            }
        } else if (entry.is_regular_file(ec)) {
            processRegularFile(entry.path(), sets, local);
        }
        topIt.increment(ec);
        if (ec) {
            ec.clear();
        }
    }

    const unsigned hw = std::thread::hardware_concurrency();
    const std::size_t maxWorkers = std::clamp<std::size_t>(hw == 0 ? 4u : hw, 1u, 8u);
    const std::size_t workerCount =
        topDirs.size() < 4 ? 1u : std::min<std::size_t>(maxWorkers, topDirs.size());

    std::mutex cbMutex;
    if (workerCount == 1) {
        for (const fs::path& dir : topDirs) {
            if (options.cancel != nullptr && options.cancel->load(std::memory_order_relaxed)) {
                break;
            }
            scanSubtree(dir, options, cbMutex, sets, local);
        }
    } else {
        std::vector<std::map<fs::path, ChartSet>> workerSets(workerCount);
        std::vector<ScanStats> workerStats(workerCount);
        std::atomic<std::size_t> nextIdx{0};

        std::vector<std::thread> workers;
        workers.reserve(workerCount);
        for (std::size_t w = 0; w < workerCount; ++w) {
            workers.emplace_back([&, w] {
                while (true) {
                    if (options.cancel != nullptr && options.cancel->load(std::memory_order_relaxed)) {
                        break;
                    }
                    const std::size_t idx = nextIdx.fetch_add(1, std::memory_order_relaxed);
                    if (idx >= topDirs.size()) {
                        break;
                    }
                    scanSubtree(topDirs[idx], options, cbMutex, workerSets[w], workerStats[w]);
                }
            });
        }
        for (std::thread& t : workers) {
            t.join();
        }
        for (std::size_t w = 0; w < workerCount; ++w) {
            mergeStats(local, workerStats[w]);
            for (auto& [folder, set] : workerSets[w]) {
                auto [it, inserted] = sets.try_emplace(folder, std::move(set));
                if (!inserted) {
                    it->second.hasOsbFile = it->second.hasOsbFile || set.hasOsbFile;
                    if (it->second.osbVideo.empty() && !set.osbVideo.empty()) {
                        it->second.osbVideo = std::move(set.osbVideo);
                        it->second.osbVideoOffsetMs = set.osbVideoOffsetMs;
                    }
                    for (auto& ch : set.charts) {
                        it->second.charts.push_back(std::move(ch));
                    }
                }
            }
        }
    }

    std::vector<ChartSet> result;
    result.reserve(sets.size());
    for (auto& [folder, set] : sets) {
        if (!set.charts.empty()) {
            result.push_back(std::move(set));
        }
    }
    local.chartSets = result.size();
    if (stats != nullptr) {
        *stats = local;
    }
    return result;
}

} // namespace opus::sources
