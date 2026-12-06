// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/core/Result.h"

#include <atomic>
#include <cstddef>
#include <filesystem>
#include <span>
#include <vector>

namespace opus::audio {

/// Result of ITU-R BS.1770-4 / EBU R128 integrated loudness analysis.
struct LoudnessResult {
    double integratedLufs = -70.0; ///< Integrated gated loudness in LUFS.
    double replayGainDb = 0.0;     ///< Gain to reach the ReplayGain 2.0 reference (-18.0 LUFS).
    double samplePeak = 0.0;       ///< Maximum absolute sample amplitude across all channels.
    bool valid = false;            ///< False if the audio was completely silent / below -70 LUFS.
};

/// Result of true ITU-R BS.1770-4 cross-track gated album loudness analysis.
struct AlbumLoudnessResult {
    LoudnessResult album;               ///< Integrated loudness & peak across ALL album gating blocks.
    std::vector<LoudnessResult> tracks; ///< Per-track loudness results in matching input order.
};

/// Single-pass per-track loudness result together with its 400 ms BS.1770 gating blocks,
/// enabling album integrated loudness without decoding the file a second time.
struct DetailedLoudnessResult {
    LoudnessResult track;              ///< Integrated loudness & peak for this single track.
    std::vector<double> gatingBlocks;  ///< Raw 400 ms gating block powers for album pooling.
};

/// Pure C++ ITU-R BS.1770-4 / EBU R128 integrated loudness meter (K-weighting + 400 ms / 75%
/// overlap gating blocks + -70 LUFS absolute & -10 LU relative gates).
/// Zero external dependencies; works at any sample rate.
class LoudnessAnalyzer {
public:
    static constexpr double kReplayGainTargetLufs = -18.0;

    LoudnessAnalyzer(int sampleRate, int channels);

    /// Feeds `frameCount` interleaved 64-bit float frames (size == frameCount * channels).
    void process(std::span<const double> interleaved, std::size_t frameCount);

    /// Computes final integrated loudness, ReplayGain 2.0 offset, and sample peak.
    [[nodiscard]] LoudnessResult finish() const;

    /// Raw 400 ms gating block powers computed so far (for cross-track BS.1770 album integration).
    [[nodiscard]] const std::vector<double>& gatingBlocks() const noexcept { return m_blockPowers; }
    [[nodiscard]] double samplePeak() const noexcept { return m_samplePeak; }

    /// Computes true ITU-R BS.1770-4 two-stage gated loudness from a pooled set of 400 ms blocks.
    [[nodiscard]] static LoudnessResult finishFromBlocks(std::span<const double> blockPowers,
                                                         double samplePeak);

    /// Convenience helper: decodes `path` on the calling worker thread and computes its loudness.
    /// Supports early cancellation via `cancel`.
    [[nodiscard]] static Result<LoudnessResult> analyzeFile(const std::filesystem::path& path,
                                                            const std::atomic_bool* cancel = nullptr);

    /// Single-pass decoder: computes both per-track loudness and its raw 400 ms gating blocks
    /// so album integrated loudness can be pooled across tracks without re-decoding any file.
    [[nodiscard]] static Result<DetailedLoudnessResult>
    analyzeFileDetailed(const std::filesystem::path& path, const std::atomic_bool* cancel = nullptr);

    /// Computes true BS.1770-4 Album Integrated Loudness by pooling all 400 ms gating blocks across
    /// every track in `paths` before applying absolute (-70 LUFS) and relative (-10 LU) gates.
    [[nodiscard]] static Result<AlbumLoudnessResult>
    analyzeAlbum(const std::vector<std::filesystem::path>& paths, const std::atomic_bool* cancel = nullptr);

private:
    struct Biquad {
        double b0 = 1.0;
        double b1 = 0.0;
        double b2 = 0.0;
        double a1 = 0.0;
        double a2 = 0.0;
        double z1 = 0.0;
        double z2 = 0.0;

        [[nodiscard]] double tick(double x) noexcept {
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
    };

    struct ChannelFilter {
        Biquad shelf;
        Biquad highpass;
        double weight = 1.0;
    };

    void flushSubBlock();

    int m_sampleRate = 48000;
    int m_channels = 2;
    std::size_t m_hopFrames = 4800; // 100 ms sub-block
    std::size_t m_subFrameCount = 0;
    std::size_t m_totalFrames = 0;
    double m_subEnergy = 0.0;
    double m_totalEnergy = 0.0;
    double m_samplePeak = 0.0;

    std::vector<ChannelFilter> m_filters;
    std::vector<double> m_subBlocks;   ///< Mean weighted power per 100 ms sub-block.
    std::vector<double> m_blockPowers; ///< Mean weighted power per 400 ms (4-hop) gating block.
};

} // namespace opus::audio
