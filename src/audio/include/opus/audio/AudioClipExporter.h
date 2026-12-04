// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/audio/Crossfeed.h"
#include "opus/audio/ParametricEq.h"
#include "opus/audio/TimeStretcher.h"
#include "opus/core/Result.h"

#include <atomic>
#include <cstdint>
#include <filesystem>

namespace opus::audio {

/// Offline 64-bit DSP clip/track render options (never modifies the source file).
struct ClipExportOptions {
    std::filesystem::path sourcePath;
    std::filesystem::path outputPath;
    /// Optional start time in seconds (<= 0 exports from track beginning).
    double startSeconds = 0.0;
    /// Optional end time in seconds (<= startSeconds exports through track end).
    double endSeconds = -1.0;
    double speed = 1.0;
    double pitchSemitones = 0.0;
    bool preservePitch = false;
    StretchAlgorithm stretchAlgorithm = StretchAlgorithm::RubberBandR3;
    EqSettings eq{};
    SpatialSettings spatial{};
};

/// Result summary of an offline 24-bit WAV clip render.
struct ClipExportResult {
    std::uint64_t framesWritten = 0;
    int sampleRate = 0;
    int channels = 0;
    double durationSeconds = 0.0;
};

/// Renders `options.sourcePath` (optionally clipped to `[startSeconds, endSeconds]`) offline
/// through Opus's 64-bit floating-point DSP chain (speed/pitch, PEQ, spatial/Mid-Side/Vocal Remover,
/// Night Dynamics, and 8x true-peak limiter) to a lossless 24-bit PCM WAV file.
/// Writes to a temporary sibling file and atomically renames on success so partial files never remain.
[[nodiscard]] Result<ClipExportResult> exportProcessedWav(const ClipExportOptions& options,
                                                          std::atomic_bool* cancel = nullptr);

} // namespace opus::audio
