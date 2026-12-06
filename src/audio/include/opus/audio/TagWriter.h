// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/core/Result.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>

namespace opus::audio {

/// Metadata fields to write back to an audio file container via lossless stream-copy remux.
/// Only fields with a value are updated; `std::nullopt` leaves the existing tag untouched.
struct TagWriteRequest {
    std::optional<std::string> title;
    std::optional<std::string> artist;
    std::optional<std::string> album;
    /// Positive BPM is formatted cleanly (e.g. "180" or "174.5"); <= 0 clears the BPM tag.
    std::optional<double> bpm;
};

struct TagWriteResult {
    /// Timestamped backup copy created BEFORE touching the original file.
    std::filesystem::path backupPath;
    int updatedFields = 0;
};

/// Returns true if `path`'s extension is supported for lossless stream-copy tag write-back.
[[nodiscard]] bool canWriteTagsToFile(const std::filesystem::path& path);

/// Writes tags to `path` via FFmpeg lossless stream-copy remux (no audio re-encoding).
/// Safety guarantees (Golden Rule #6):
///   1. Never called automatically — strictly explicit user action.
///   2. Always creates a verified timestamped `.opus.bak.<timestamp>` backup first.
///   3. Writes to a sibling temporary file and verifies it opens with a valid audio stream.
///   4. Replaces `path` only after verification passes; restores from backup on replace failure.
[[nodiscard]] Result<TagWriteResult> writeTagsWithBackup(const std::filesystem::path& path,
                                                         const TagWriteRequest& request);

/// Embeds metadata tags and optional cover art (JPEG/PNG) into a newly created audio file via
/// lossless FFmpeg stream-copy remux (no audio re-encoding, no `.opus.bak` leftover).
/// Replaces `path` only after verifying the remuxed temporary file has a readable audio stream.
[[nodiscard]] Result<void> embedMetadataAndCoverInPlace(const std::filesystem::path& path,
                                                        const TagWriteRequest& request,
                                                        std::span<const std::uint8_t> coverBytes = {});

} // namespace opus::audio
