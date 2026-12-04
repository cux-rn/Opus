// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <span>

namespace opus::audio {

/// Operating mode for the 64-bit Auto Silence Trimmer / Dead-Air Skipper (Opus Exclusive).
enum class SilenceSkipMode {
    Off = 0,    ///< Bit-perfect bypass (never drops or alters any sample).
    EdgesOnly,  ///< Trims leading dead-air intro and trailing dead-air outro near end of track.
    AllSilence, ///< Trims edges plus any mid-track dead-air silence exceeding 500 ms.
};

/// Result of trimming a decoded 64-bit PCM chunk in place.
struct SilenceTrimResult {
    std::size_t outFrames = 0;     ///< Audible frames remaining in the compacted buffer prefix.
    std::size_t droppedFrames = 0; ///< Silent frames skipped from this chunk.
    bool earlyEndOfTrack = false;  ///< True when trailing silence near end-of-track concluded the song.
};

/// Pure C++ 64-bit automatic silence trimmer running on the audio processing thread.
/// Uses a -55 dBFS peak threshold and applies a 5 ms cosine micro-fade-in whenever audio resumes
/// after skipped silence so transitions never click. Zero heap allocations.
class SilenceTrimmer {
public:
    static constexpr double kThresholdLinear = 0.0017782794100389228; // -55.0 dBFS

    void reset() noexcept {
        m_seenAudio = false;
        m_droppedLeading = false;
        m_silentFrames = 0;
        m_suppressing = false;
        m_fadeInRemaining = 0;
        m_fadeInTotal = 0;
    }

    /// Marks that audible music has already begun (used after seeking mid-track or crossfade handoff).
    void markAudioSeen() noexcept {
        m_seenAudio = true;
        m_droppedLeading = false;
        m_silentFrames = 0;
        m_suppressing = false;
    }

    /// Compacts `interleaved` in place, removing qualifying silent frames.
    [[nodiscard]] SilenceTrimResult process(std::span<double> interleaved, int channels, int sampleRate,
                                            SilenceSkipMode mode, bool nearTrackEnd) noexcept;

private:
    bool m_seenAudio = false;
    bool m_droppedLeading = false;
    std::size_t m_silentFrames = 0;
    bool m_suppressing = false;
    std::size_t m_fadeInRemaining = 0;
    std::size_t m_fadeInTotal = 0;
};

} // namespace opus::audio
