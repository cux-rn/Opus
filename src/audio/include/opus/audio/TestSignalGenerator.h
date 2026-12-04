// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/core/Result.h"

#include <filesystem>
#include <string_view>

namespace opus::audio {

/// Precision audiophile hardware calibration & sanity-check test signals (Opus exclusive).
enum class TestSignalKind {
    Sine1k,         ///< 1 kHz -12 dBFS reference sine (level & distortion check).
    LeftRightCheck, ///< Alternating Left -> Right -> Both tones (channel wiring check).
    PolarityCheck,  ///< In-phase (+1.0) followed by inverted-phase (-1.0) 120 Hz tone.
    PinkNoise,      ///< Paul Kellet 7-pole -14 dBFS pink noise (frequency balance & room check).
    LogSweep,       ///< 20 Hz -> 20 kHz logarithmic sine sweep (full-band response & resonance check).
};

/// Parses a string identifier ("sine1k", "lr", "polarity", "pink", "sweep") into TestSignalKind.
[[nodiscard]] bool parseTestSignalKind(std::string_view name, TestSignalKind& out) noexcept;

/// Generates a 24-bit / 48 kHz lossless stereo PCM WAV calibration file at `destPath` with
/// click-free cosine fades. Pure C++, zero Qt, zero external dependencies.
[[nodiscard]] Result<void> writeTestSignalWav(TestSignalKind kind, const std::filesystem::path& destPath,
                                              int sampleRate = 48000);

} // namespace opus::audio
