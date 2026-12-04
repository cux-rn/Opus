// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/core/Result.h"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace opus::sources {

/// One collection from osu! stable's collection.db (read-only mirror, PRODUCT §3.7).
struct OsuCollection {
    std::string name;                  ///< UTF-8 collection name.
    std::vector<std::string> beatmaps; ///< Lowercase 32-char MD5 hashes of .osu files.
};

struct OsuCollections {
    std::int32_t version = 0;
    std::vector<OsuCollection> collections;
};

/// Result of an explicit user-triggered export to osu! stable's `collection.db`.
struct OsuCollectionExportReport {
    std::filesystem::path backupPath; ///< Non-empty whenever an existing `collection.db` was backed up first.
    int exportedBeatmaps = 0;         ///< Deduplicated beatmap MD5 count written for the exported collection.
    int totalCollections = 0;         ///< Total collections in the resulting `collection.db`.
    bool replacedExisting = false;    ///< True when an existing collection with the same name was updated.
};

/// Lowercase 32-char RFC 1321 MD5 digest of `data` (used to match .osu files against collection.db).
/// [thread: any]
[[nodiscard]] std::string md5Hex(std::string_view data);

/// Parses osu! stable's binary `collection.db` format (osu! wiki: "osu! file formats / collection.db").
/// [thread: any]
[[nodiscard]] Result<OsuCollections> parseOsuCollectionBytes(std::span<const std::uint8_t> bytes);

/// Serializes collections to osu! stable's binary `collection.db` format.
/// [thread: any]
[[nodiscard]] std::vector<std::uint8_t> serializeOsuCollections(const OsuCollections& collections);

/// Reads and parses `collection.db` strictly read-only.
/// [thread: worker]
[[nodiscard]] Result<OsuCollections> readOsuCollections(const std::filesystem::path& path);

/// Exports `exportedCollection` into `dbPath` ONLY upon explicit user action.
/// If `dbPath` already exists, validates it first (refusing to overwrite corrupt files), creates a
/// mandatory timestamped `.bak.<YYYYMMDD-HHMMSS>` copy in the same directory, merges/preserves all
/// other collections untouched, and writes atomically via a temporary sibling file.
/// [thread: worker]
[[nodiscard]] Result<OsuCollectionExportReport>
exportOsuCollectionDb(const std::filesystem::path& dbPath, const OsuCollection& exportedCollection);

} // namespace opus::sources
