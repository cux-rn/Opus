// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/core/Result.h"

#include <atomic>
#include <cstddef>
#include <filesystem>
#include <string_view>
#include <vector>

namespace opus::audio {

/// Extracts `bucketCount` normalized [0.0, 1.0] peak amplitude bars for a local audio track or
/// fixed-duration HTTP/HTTPS VOD stream (respecting optional CUE `[startSeconds, endSeconds)`
/// subrange) for waveform progress scrubbing. Infinite live streams return `Unsupported`.
/// Pure C++, no Qt; intended for background worker threads only.
[[nodiscard]] Result<std::vector<float>> extractWaveformPeaks(const std::filesystem::path& path,
                                                              std::size_t bucketCount = 96,
                                                              double startSeconds = 0.0,
                                                              double endSeconds = -1.0,
                                                              const std::atomic_bool* cancel = nullptr,
                                                              std::string_view httpProxy = {});

} // namespace opus::audio
