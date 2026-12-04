// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/core/Result.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace opus::audio {

struct ReplayGainInfo {
    std::optional<double> trackGainDb;
    std::optional<double> trackPeak;
    std::optional<double> albumGainDb;
    std::optional<double> albumPeak;

    [[nodiscard]] bool empty() const { return !trackGainDb.has_value() && !albumGainDb.has_value(); }
};

struct TrackChapter {
    std::string title;
    double startSeconds = 0.0;
    double endSeconds = -1.0;
};

/// What the file says about itself. Text is UTF-8; empty when the tag is missing.
struct TrackTags {
    std::string title;
    std::string artist;
    std::string album;
    std::string albumArtist;
    int trackNumber = 0;
    int discNumber = 0;
    /// From the container header when that is cheap to know; 0 when unknown.
    double durationSeconds = 0.0;
    bool hasPicture = false;
    /// Embedded Vorbis/APEv2 CUESHEET tag text, if present on a single-file lossless image.
    std::string cuesheet;
    /// Container chapters (e.g. FLAC binary METADATA_BLOCK_CUESHEET, M4B/MKA chapters).
    std::vector<TrackChapter> chapters;
};

/// Full technical and metadata summary for the File Info panel (PRODUCT §3.5).
struct AudioFileInfo {
    std::string codec;
    int sampleRate = 0;
    int channels = 0;
    int bitsPerSample = 0;
    std::int64_t bitRate = 0;
    double durationSeconds = 0.0;
    std::uint64_t fileSizeBytes = 0;
    bool lossless = false;
    ReplayGainInfo replayGain;
    std::vector<std::pair<std::string, std::string>> tags;
};

/// Reads the container's tags (ID3, Vorbis comments, MP4 atoms, ...) without decoding any audio:
/// cheap enough to run over a whole music folder. A stand-in until TagLib arrives (ARCHITECTURE §9).
/// [thread: worker]
[[nodiscard]] Result<TrackTags> readTags(const std::filesystem::path& path);

/// Reads ReplayGain / R128 loudness tags from container/stream metadata without decoding audio.
/// [thread: worker]
[[nodiscard]] ReplayGainInfo readReplayGain(const std::filesystem::path& path);

/// Reads full codec, stream parameters, ReplayGain and metadata dictionary for File Info panel.
/// [thread: worker]
[[nodiscard]] Result<AudioFileInfo> readFileInfo(const std::filesystem::path& path);

/// The embedded cover image (JPEG or PNG bytes), if the file has one.
/// [thread: worker]
[[nodiscard]] Result<std::vector<std::uint8_t>> readEmbeddedPicture(const std::filesystem::path& path);

/// Embedded lyrics text (ID3 USLT, Vorbis LYRICS, MP4 ©lyr), if the file has any. UTF-8.
/// [thread: worker]
[[nodiscard]] Result<std::string> readEmbeddedLyrics(const std::filesystem::path& path);

} // namespace opus::audio
