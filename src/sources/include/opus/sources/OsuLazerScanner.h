// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/core/Result.h"
#include "opus/sources/Chart.h"
#include "opus/sources/OsuCollectionParser.h"
#include "opus/sources/SongsFolderScanner.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace opus::sources {

/// Raw filename -> SHA-256 hash pairs extracted from one active `BeatmapSet` in osu! lazer's
/// `client.realm` database (strictly read-only).
struct OsuLazerBeatmapSetFiles {
    std::vector<std::pair<std::string, std::string>> files; ///< (relativeFilename, sha256Hex)
};

/// Returns true when `path` is an osu! lazer data root containing `client.realm` and `files/`.
/// [thread: any]
[[nodiscard]] bool isOsuLazerRoot(const std::filesystem::path& path);

/// Resolves an osu! lazer data root from either a direct lazer data directory (`client.realm` +
/// `files/`) or a directory containing `storage.ini` with `FullPath = <dir>`.
/// [thread: any]
[[nodiscard]] std::optional<std::filesystem::path> resolveOsuLazerRoot(const std::filesystem::path& path);

/// Parses active (non-DeletePending) beatmap sets from raw osu! lazer `client.realm` bytes.
/// Pure C++, bounds-checked, zero external dependencies.
/// [thread: any]
[[nodiscard]] Result<std::vector<OsuLazerBeatmapSetFiles>>
parseOsuLazerRealmBytes(std::span<const std::uint8_t> bytes);

/// Parses `BeatmapCollection` entries from raw osu! lazer `client.realm` bytes.
/// [thread: any]
[[nodiscard]] Result<OsuCollections> parseOsuLazerCollectionsBytes(std::span<const std::uint8_t> bytes);

/// Parses precomputed beatmap star ratings (`lowercase MD5 -> StarRating`) from `class_Beatmap`
/// inside raw osu! lazer `client.realm` bytes.
/// [thread: any]
[[nodiscard]] Result<std::unordered_map<std::string, double>>
parseOsuLazerStarRatingsBytes(std::span<const std::uint8_t> bytes);

/// Scans an osu! lazer data directory (or `storage.ini` directory) strictly read-only and returns
/// one `ChartSet` per active BeatmapSet, with `fileOverrides` mapping each relative filename to
/// its content-addressed path under `files/<h[0]>/<h[0..1]>/<h>`.
/// [thread: worker]
[[nodiscard]] std::vector<ChartSet> scanOsuLazerFolder(const std::filesystem::path& root,
                                                       const ScanOptions& options = {},
                                                       ScanStats* stats = nullptr);

/// Reads all osu! lazer collections from `client.realm` strictly read-only.
/// [thread: worker]
[[nodiscard]] Result<OsuCollections> readOsuLazerCollections(const std::filesystem::path& root);

/// Reads beatmap star ratings (`lowercase MD5 -> StarRating`) from osu! lazer `client.realm`.
/// [thread: worker]
[[nodiscard]] Result<std::unordered_map<std::string, double>>
readOsuLazerStarRatings(const std::filesystem::path& root);

} // namespace opus::sources
