// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

namespace opus::audio {

enum class FilterType {
    Peaking,
    LowShelf,
    HighShelf,
    LowPass,
    HighPass,
    Notch,
};

struct EqBand {
    bool enabled = true;
    FilterType type = FilterType::Peaking;
    double frequencyHz = 1000.0;
    double gainDb = 0.0;
    double q = 1.41;

    bool operator==(const EqBand&) const = default;
};

struct EqSettings {
    bool enabled = false;
    double preampDb = 0.0;
    std::vector<EqBand> bands;
    /// When in `[0, bands.size())`, isolates that band's frequency & Q via a unity-gain bandpass
    /// audition filter (FabFilter Pro-Q style Band Solo). `-1` = normal EQ mode.
    int soloBandIndex = -1;

    /// True if enabling this EQ actually modifies the signal (otherwise bypass for bit-perfect).
    [[nodiscard]] bool isActive() const;

    bool operator==(const EqSettings&) const = default;
};

/// Standard 10-band ISO octave frequencies (31 Hz .. 16 kHz) at 0 dB, Q = 1.41.
[[nodiscard]] std::vector<EqBand> defaultTenBandEq();

/// Parses an Equalizer APO / AutoEq text configuration (`Preamp:` and `Filter N:` lines).
/// Always returns an EqSettings with `enabled = true` if at least one filter or preamp was found.
[[nodiscard]] EqSettings parseEqualizerApo(std::string_view text);

/// 64-bit floating-point multi-band parametric equalizer (ARCHITECTURE §4.1).
///
/// Uses Audio EQ Cookbook biquads in Direct Form II Transposed. Parameter updates recompute
/// coefficients in place without clearing filter memory, so dragging a band never clicks.
/// [thread: audio-proc]
class ParametricEq {
public:
    ParametricEq(int sampleRate, int channels);

    void setSettings(const EqSettings& settings);
    [[nodiscard]] const EqSettings& settings() const { return m_settings; }
    [[nodiscard]] bool isActive() const { return m_active; }

    /// Processes interleaved 64-bit samples in place.
    void process(std::span<double> interleaved);

    /// Resets biquad delay registers (used on seek or chain re-plumb).
    void reset();

    /// Analytical magnitude response in dB at `frequencyHz` (includes preamp).
    [[nodiscard]] double magnitudeDbAt(double frequencyHz) const;

    /// Computes analytical magnitude response in dB for `settings` at `sampleRate` without needing
    /// an active audio stream (for UI frequency response curves).
    [[nodiscard]] static double magnitudeDbAt(const EqSettings& settings, int sampleRate, double frequencyHz);

    /// Computes the exact negative preamp (in 0.1 dB steps, clamped to [-12, 0] dB) needed to keep
    /// the worst-case analytical peak across 20 Hz .. 20 kHz at or below 0.0 dBFS (prevents clipping).
    [[nodiscard]] static double recommendedPreampDb(const EqSettings& settings, int sampleRate = 48000);

private:
    struct Coeffs {
        double b0 = 1.0;
        double b1 = 0.0;
        double b2 = 0.0;
        double a1 = 0.0;
        double a2 = 0.0;
        bool bypass = true;
    };
    struct ChannelState {
        double z1 = 0.0;
        double z2 = 0.0;
    };
    struct Section {
        Coeffs coeffs;
        std::vector<ChannelState> state;
    };

    [[nodiscard]] static Coeffs design(const EqBand& band, int sampleRate);
    [[nodiscard]] static Coeffs designBandPass(double frequencyHz, double q, int sampleRate);

    int m_sampleRate = 48000;
    int m_channels = 2;
    EqSettings m_settings;
    bool m_active = false;
    bool m_soloActive = false;
    double m_preampGain = 1.0;
    std::vector<Section> m_sections;
    Section m_soloSection;
};

} // namespace opus::audio
