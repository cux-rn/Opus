// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/audio/Decoder.h"

#include <cstddef>
#include <memory>
#include <span>

namespace opus::audio {

/// Live or offline HDCD (High Definition Compatible Digital) detection state.
struct HdcdStatus {
    bool detected = false;   ///< Valid Pacific Microsonics HDCD packets detected (CDT active).
    bool peakExtend = false; ///< Peak Extend (+6 dB reversible soft-limiter inverse) active.
    bool lleActive = false;  ///< Low-Level Range Extend dynamic gain scaling active.
};

/// Authentic 20-bit HDCD detector & decoder backed by FFmpeg's LGPL `libavfilter` `hdcd` filter
/// (FEATURE_MATRIX §4 & §12).
///
/// - Only eligible for 16-bit lossless PCM at 44.1 / 48 kHz (1-2 channels).
/// - Standard non-HDCD 16-bit CDs pass through BIT-FOR-BIT UNTOUCHED (no -6 dB attenuation,
///   preserving bit-perfect playback).
/// - As soon as authentic HDCD Type A / Type B control packets are detected, decodes into full
///   20-bit expanded dynamic range in 64-bit floating point.
///
/// Pure C++, zero Qt. [thread: audio-proc / worker]
class HdcdProcessor {
public:
    /// True when `format` can legitimately carry HDCD LSB control packets (16-bit lossless PCM
    /// at 44.1 kHz or 48 kHz, 1 or 2 channels).
    [[nodiscard]] static bool isEligible(const SourceFormat& format) noexcept;

    HdcdProcessor(int sampleRate, int channels);
    ~HdcdProcessor();
    HdcdProcessor(const HdcdProcessor&) = delete;
    HdcdProcessor& operator=(const HdcdProcessor&) = delete;

    /// Processes interleaved 64-bit PCM samples in place.
    /// Leaves `interleaved` untouched while `!status().detected`, then writes 20-bit HDCD-decoded
    /// floating-point audio once HDCD packets lock in.
    void process(std::span<double> interleaved);

    /// Detection-only analysis pass (never modifies input samples). Used by AudioMetricsAnalyzer.
    void analyze(std::span<const double> interleaved);

    [[nodiscard]] HdcdStatus status() const noexcept { return m_status; }
    [[nodiscard]] bool valid() const noexcept;
    void reset();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
    HdcdStatus m_status;
};

} // namespace opus::audio
