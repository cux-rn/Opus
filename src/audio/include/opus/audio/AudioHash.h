// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/core/Result.h"

#include <atomic>
#include <filesystem>
#include <string>

namespace opus::audio {

/// Computes a 128-bit content fingerprint (32 lowercase hex chars) of the demuxed audio packet
/// payloads in `path`, excluding container headers, ID3/APEv2/Vorbis metadata tags, and embedded
/// artwork streams (ADR-0003). Pure C++, read-only, no decoding required.
///
/// When `startSeconds > 0.0` or `endSeconds >= 0.0`, only audio packets overlapping that CUE
/// time range are included so sub-tracks inside a single album image hash independently.
[[nodiscard]] Result<std::string> computeAudioHash(const std::filesystem::path& path,
                                                   double startSeconds = 0.0, double endSeconds = -1.0,
                                                   const std::atomic_bool* cancel = nullptr);

} // namespace opus::audio
