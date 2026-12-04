// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/audio/LoudnessAnalyzer.h"
#include "opus/core/Result.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

namespace opus::audio {

/// Result of FLAC STREAMINFO MD5 integrity verification.
enum class FlacMd5Status {
    NotApplicable, ///< Not a FLAC file (or unsupported bit depth).
    Unset,         ///< FLAC STREAMINFO MD5 field is all zeros.
    Verified,      ///< Decoded PCM matches STREAMINFO MD5 byte-for-byte.
    Mismatch,      ///< Decoded PCM differs from STREAMINFO MD5 (corrupted audio).
};

/// Comprehensive single-pass audio measurement report (FEATURE_MATRIX §12):
/// EBU R128 integrated loudness, 4x oversampled True Peak (dBTP), TT-DR14 Dynamic Range,
/// digital clipping run count, high-frequency spectral cutoff bandwidth, and FLAC MD5 integrity.
struct AudioQualityReport {
    LoudnessResult loudness;
    double samplePeakDbfs = -120.0;   ///< Maximum sample amplitude in dBFS.
    double truePeakDbtp = -120.0;     ///< 4x oversampled inter-sample true peak in dBTP.
    double rmsDbfs = -120.0;          ///< Overall RMS level in dBFS.
    double dynamicRangeDb = 0.0;      ///< TT-DR14 dynamic range score (dB).
    int dynamicRangeScore = 0;        ///< Rounded integer DR rating (e.g. DR9).
    std::uint64_t clippedSamples = 0; ///< Full-scale digital clip count (>= 3 consecutive clipped samples).
    double spectralCutoffHz = 0.0;    ///< Estimated upper spectral bandwidth in Hz.
    bool brickwallCutoff = false; ///< True when >= 44.1 kHz audio shows a sharp lossy-style shelf < 18.8 kHz.
    FlacMd5Status flacMd5Status = FlacMd5Status::NotApplicable;
    bool hdcdDetected = false;   ///< True when 16-bit PCM embeds authentic HDCD control packets.
    bool hdcdPeakExtend = false; ///< True when HDCD Peak Extend (+6 dB) was triggered.
    bool hdcdLle = false;        ///< True when HDCD Low-Level Range Extend was active.
    /// Normalized 0..255 dB-scaled STFT spectrogram (row-major, y = 0 is Nyquist, y = height-1 is 0 Hz).
    int spectrogramWidth = 0;
    int spectrogramHeight = 0;
    std::vector<std::uint8_t> spectrogram;
    int sampleRate = 0;
    int channels = 0;
    bool valid = false;
};

/// Pure C++ single-pass audiophile audio metrics analyzer (no Qt dependencies).
class AudioMetricsAnalyzer {
public:
    AudioMetricsAnalyzer(int sampleRate, int channels);

    /// Feeds `frameCount` interleaved 64-bit float frames (size == frameCount * channels).
    void process(std::span<const double> interleaved, std::size_t frameCount);

    /// Finalizes all measurements into a report.
    [[nodiscard]] AudioQualityReport finish() const;

    /// Decodes `path` in one pass on a worker thread and returns its full quality report.
    [[nodiscard]] static Result<AudioQualityReport> analyzeFile(const std::filesystem::path& path,
                                                                const std::atomic_bool* cancel = nullptr);

private:
    struct ChannelState {
        double hist[4] = {0.0, 0.0, 0.0, 0.0};
        std::size_t histCount = 0;
        std::size_t clipRun = 0;
        double blockSumSq = 0.0;
        double blockPeak = 0.0;
        std::vector<double> blockRms;
        std::vector<double> blockPeaks;
    };

    void flushDrBlock(bool allowPartial);
    void processFftBlock();
    void processSpectrogramBlock();

    int m_sampleRate = 48000;
    int m_channels = 2;
    LoudnessAnalyzer m_loudness;

    double m_samplePeak = 0.0;
    double m_truePeak = 0.0;
    double m_totalSumSq = 0.0;
    std::uint64_t m_totalSamples = 0;
    std::uint64_t m_clippedSamples = 0;

    std::size_t m_drBlockFrames = 144000;
    std::size_t m_drBlockCount = 0;
    std::vector<ChannelState> m_ch;

    // 1024-point Hann-windowed FFT accumulator for spectral bandwidth / transcode inspection.
    static constexpr std::size_t kFftSize = 1024;
    static constexpr std::size_t kSpectrogramWidth = 240;
    static constexpr std::size_t kSpectrogramHeight = 96;
    static constexpr std::size_t kMaxRawSpecCols = 480;
    std::vector<double> m_fftWindow;
    std::vector<double> m_fftBuf;
    std::vector<double> m_avgSpectrum;
    std::size_t m_fftFill = 0;
    std::size_t m_fftHopSkip = 0;
    std::size_t m_fftBlocksAccumulated = 0;

    // Streaming power-of-2 decimated STFT spectrogram across the entire track.
    std::vector<double> m_specBuf;
    std::size_t m_specFill = 0;
    std::size_t m_specSkip = 0;
    std::size_t m_specHopFrames = kFftSize;
    std::vector<std::array<float, kSpectrogramHeight>> m_specCols;
};

} // namespace opus::audio
