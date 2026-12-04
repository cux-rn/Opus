// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <span>

namespace opus::audio {

/// Pure C++ 64-bit Class-A triode analog warmth & even-harmonic exciter.
/// Applies unity-gain-normalized asymmetric soft saturation followed by a 10 Hz DC blocker per
/// channel so 2nd-order even harmonics add musical warmth without loudness jumps or DC offset.
/// Zero allocations, zero locks; bypassed bit-perfect when `warmth <= 1e-4`.
class TubeWarmth {
public:
    TubeWarmth(int sampleRate, int channels);

    /// Sets warmth intensity in [0.0, 1.0] (0.0 = bit-perfect bypass).
    void setWarmth(double warmth) noexcept;
    [[nodiscard]] double warmth() const noexcept { return m_warmth; }
    [[nodiscard]] bool isActive() const noexcept { return m_warmth > 1e-4; }
    void reset() noexcept;

    /// Processes interleaved 64-bit PCM frames in place.
    void process(std::span<double> interleaved) noexcept;

private:
    static constexpr int kMaxChannels = 8;

    int m_sampleRate = 48000;
    int m_channels = 2;
    double m_warmth = 0.0;
    double m_drive = 1.0;
    double m_bias = 0.0;
    double m_dcBias = 0.0;
    double m_norm = 1.0;
    double m_dcR = 0.998;
    std::array<double, kMaxChannels> m_prevIn{};
    std::array<double, kMaxChannels> m_prevOut{};
};

} // namespace opus::audio
