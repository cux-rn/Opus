// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/audio/DynamicCompressor.h"
#include "opus/audio/TubeWarmth.h"

#include <cstddef>
#include <span>
#include <vector>

namespace opus::audio {

/// Headphone crossfeed presets following Boris Mikhaylov's Bauer stereophonic-to-binaural (bs2b)
/// specification (ARCHITECTURE §9).
enum class CrossfeedPreset {
    Off = 0,
    Default,  ///< 700 Hz cutoff, 4.5 dB feed (closest to standard loudspeakers).
    ChuMoy,   ///< 700 Hz cutoff, 6.0 dB feed (popular headphone amplifier voicing).
    JanMeier, ///< 650 Hz cutoff, 9.5 dB feed (gentle, minimal stereo narrowing).
};

/// Mastering-console output monitoring modes for phase/mix verification (Opus Exclusive).
enum class MonitorMode {
    Stereo = 0, ///< Normal stereo pass-through (bit-perfect bypass).
    Invert,     ///< 180-degree absolute polarity inversion (-L, -R).
    MidSolo,    ///< Solo centered Mid channel 0.5*(L+R) to both ears.
    SideSolo,   ///< Solo stereo Side difference 0.5*(L-R) to both ears.
    LeftSolo,   ///< Solo Left channel to both ears.
    RightSolo,  ///< Solo Right channel to both ears.
};

struct SpatialSettings {
    CrossfeedPreset crossfeed = CrossfeedPreset::Off;
    /// Stereo channel balance in [-1.0, +1.0]: -1 = full left, 0 = centered, +1 = full right.
    double balance = 0.0;
    /// Sums left and right channels equally to mono (0.5 * (L + R)).
    bool mono = false;
    /// Swaps left and right channels.
    bool swapChannels = false;
    /// Mid/Side stereo width multiplier in [0.0, 2.0] (1.0 = natural bypass, 0.0 = mono, >1.0 = wider).
    double stereoWidth = 1.0;
    /// Bass-protected Karaoke vocal remover (attenuates >140 Hz center Mid while preserving <140 Hz bass).
    bool vocalRemover = false;
    /// 64-bit stereo-linked soft-knee Night Mode dynamic range compression.
    NightDynamicsMode nightDynamics = NightDynamicsMode::Off;
    /// 64-bit Class-A triode analog warmth / even-harmonic exciter in [0.0, 1.0] (0.0 = bypass).
    double tubeWarmth = 0.0;
    /// Mastering-console monitor matrix mode (Stereo = bit-perfect bypass).
    MonitorMode monitorMode = MonitorMode::Stereo;
    /// Sub-Bass Mono Maker cutoff in Hz (0 = off/bypass; e.g. 80, 120, 160 Hz). High-passes the
    /// stereo Side channel below this frequency so sub-bass stays phase-tight and centered.
    int monoBassHz = 0;
    /// Sub-millisecond stereo time alignment in [-2.0, +2.0] ms (0.0 = bit-perfect bypass).
    /// Positive values delay the Right channel; negative values delay the Left channel (Haas /
    /// asymmetric speaker distance compensation via 64-bit cubic Hermite fractional delay).
    double channelDelayMs = 0.0;
    /// ISO 226 Fletcher-Munson volume-linked equal-loudness compensation (Opus Exclusive).
    /// Automatically dials in proportional low/high shelf warmth as volume drops, and bypasses
    /// bit-perfect at full volume (volumeAttenuationDb <= 0.1).
    bool loudnessCompensation = false;
    /// Current volume attenuation below 0 dBFS in [0.0, 50.0] dB (0.0 = full 100% volume).
    double volumeAttenuationDb = 0.0;
    /// 64-bit 2nd-order 20 Hz Butterworth high-pass subsonic rumble & DC offset blocker (false = bypass).
    bool subsonicFilter = false;
    /// 64-bit Quad-style single-knob Tilt EQ in [-6.0, +6.0] dB pivoted at ~1 kHz (0.0 = bit-perfect bypass;
    /// negative = warmer bass / gentler treble, positive = tighter bass / brighter air).
    double tiltDb = 0.0;
    /// Precision L/R channel trim in [-3.0, +3.0] dB (0.0 = bit-perfect bypass). Pure attenuation
    /// (zero headroom loss / zero clipping): negative values attenuate Right by |dB| so Left is relatively
    /// louder; positive values attenuate Left by dB so Right is relatively louder.
    double channelTrimDb = 0.0;
    /// 64-bit IEC 60908 Red Book CD 50/15 us De-Emphasis shelving filter (false = bit-perfect bypass).
    /// Restores natural tonal balance on vintage pre-emphasized 1980s CD pressings (-10.46 dB HF shelf).
    bool cdDeEmphasis = false;
    /// Continuous Apple Music Sing-style vocal reduction intensity in [0.0, 1.0] (0.0 = original vocals
    /// bit-perfect bypass, 1.0 = maximum center vocal cancellation above 140 Hz). When 0.0 and
    /// `vocalRemover` is true, behaves as 1.0 for backward compatibility.
    double vocalReduction = 0.0;

    [[nodiscard]] double effectiveVocalReduction() const noexcept {
        if (vocalReduction > 1e-4) {
            return vocalReduction > 1.0 ? 1.0 : vocalReduction;
        }
        return vocalRemover ? 1.0 : 0.0;
    }

    [[nodiscard]] bool isActive() const noexcept;
};

/// 64-bit headphone crossfeed (bs2b algorithm, MIT / public design by Boris Mikhaylov) and stereo
/// channel balance processor. Runs on the audio processing thread; bypassed bit-perfect when idle.
class Crossfeed {
public:
    Crossfeed(int sampleRate, int channels);

    void setSettings(const SpatialSettings& settings);
    void reset();

    /// Processes interleaved 64-bit PCM in place.
    void process(std::span<double> interleaved);

private:
    void updateCoefficients();

    int m_sampleRate = 48000;
    int m_channels = 2;
    SpatialSettings m_settings{};

    // bs2b first-order high-shelf (direct) and low-pass (crossfeed) filter coefficients & states.
    double m_a0Lo = 0.0;
    double m_b1Lo = 0.0;
    double m_a0Hi = 1.0;
    double m_a1Hi = 0.0;
    double m_b1Hi = 0.0;
    double m_gain = 1.0;

    double m_loL = 0.0;
    double m_loR = 0.0;
    double m_hiL = 0.0;
    double m_hiR = 0.0;
    double m_prevInL = 0.0;
    double m_prevInR = 0.0;

    // 2nd-order 140 Hz Butterworth low-pass on Mid channel for bass-protected Vocal Remover.
    double m_lpB0 = 0.0;
    double m_lpB1 = 0.0;
    double m_lpB2 = 0.0;
    double m_lpA1 = 0.0;
    double m_lpA2 = 0.0;
    double m_lpZ1 = 0.0;
    double m_lpZ2 = 0.0;

    // 2nd-order Butterworth high-pass on Side channel for Sub-Bass Mono Maker.
    double m_hpB0 = 1.0;
    double m_hpB1 = 0.0;
    double m_hpB2 = 0.0;
    double m_hpA1 = 0.0;
    double m_hpA2 = 0.0;
    double m_hpZ1 = 0.0;
    double m_hpZ2 = 0.0;

    // Preallocated power-of-2 ring buffers for 64-bit fractional L/R time alignment (zero RT alloc).
    std::vector<double> m_delayBufL;
    std::vector<double> m_delayBufR;
    std::size_t m_delayMask = 0;
    std::size_t m_delayWrite = 0;

    // 64-bit ISO 226 volume-linked equal-loudness low/high shelves + headroom trim (DF-II Transposed).
    double m_lcLowB0 = 1.0, m_lcLowB1 = 0.0, m_lcLowB2 = 0.0, m_lcLowA1 = 0.0, m_lcLowA2 = 0.0;
    double m_lcHighB0 = 1.0, m_lcHighB1 = 0.0, m_lcHighB2 = 0.0, m_lcHighA1 = 0.0, m_lcHighA2 = 0.0;
    double m_lcTrimGain = 1.0;
    double m_lcLowZ1L = 0.0, m_lcLowZ2L = 0.0, m_lcLowZ1R = 0.0, m_lcLowZ2R = 0.0;
    double m_lcHighZ1L = 0.0, m_lcHighZ2L = 0.0, m_lcHighZ1R = 0.0, m_lcHighZ2R = 0.0;

    // 2nd-order 20 Hz Butterworth HPF on L/R channels for subsonic rumble & DC offset elimination.
    double m_subB0 = 1.0, m_subB1 = 0.0, m_subB2 = 0.0, m_subA1 = 0.0, m_subA2 = 0.0;
    double m_subZ1L = 0.0, m_subZ2L = 0.0, m_subZ1R = 0.0, m_subZ2R = 0.0;

    // 64-bit Quad-style complementary Low-Shelf (650 Hz) + High-Shelf (1600 Hz) Tilt EQ (1 kHz pivot).
    double m_tiltLowB0 = 1.0, m_tiltLowB1 = 0.0, m_tiltLowB2 = 0.0, m_tiltLowA1 = 0.0, m_tiltLowA2 = 0.0;
    double m_tiltHighB0 = 1.0, m_tiltHighB1 = 0.0, m_tiltHighB2 = 0.0, m_tiltHighA1 = 0.0, m_tiltHighA2 = 0.0;
    double m_tiltLowZ1L = 0.0, m_tiltLowZ2L = 0.0, m_tiltLowZ1R = 0.0, m_tiltLowZ2R = 0.0;
    double m_tiltHighZ1L = 0.0, m_tiltHighZ2L = 0.0, m_tiltHighZ1R = 0.0, m_tiltHighZ2R = 0.0;

    // 64-bit matched-Z 1st-order IEC 60908 Red Book CD 50/15 us De-Emphasis filter (exact DC = 1.0).
    double m_deEmphB0 = 1.0, m_deEmphB1 = 0.0, m_deEmphA1 = 0.0;
    double m_deEmphX1L = 0.0, m_deEmphY1L = 0.0, m_deEmphX1R = 0.0, m_deEmphY1R = 0.0;

    DynamicCompressor m_compressor;
    TubeWarmth m_tubeWarmth;
};

} // namespace opus::audio
