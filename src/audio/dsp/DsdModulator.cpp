// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/DsdModulator.h"

#include <algorithm>
#include <cmath>

namespace opus::audio {

namespace {

// SACD Scarlet Book 0 dB SACD = -6 dBFS PCM (0.50 linear modulation index).
// Scaling PCM full-scale (±1.0) by 0.50 keeps the 5th-order SDM in its linear high-SNR
// sweet spot (~119 dB passband SNR at DSD64) while tolerating intersample peaks cleanly.
constexpr double kSacdModulationGain = 0.50;

// Symmetric Blackman-windowed half-band 2x FIR odd-phase tap pairs (exact unity DC gain:
// 2 * sum(taps) == 1.0). Even-phase samples pass through directly at the center tap (gain 1.0).
constexpr std::array<double, 6> kHb1Taps = {0.618781637045,  -0.164108381540, 0.061115066897,
                                            -0.020121561021, 0.004698854947,  -0.000365616328};
constexpr std::array<double, 4> kHb2Taps = {0.597082281640, -0.117649547070, 0.021896819546, -0.001329554116};
constexpr std::array<double, 3> kHb3Taps = {0.568742236325, -0.072179772263, 0.003437535938};

// 5th-order CIFF + dual-notch resonator NTF (H_inf = 1.50, notches at 11.65 kHz & 18.98 kHz).
constexpr double kDsd64G1 = 6.725895527803782e-04;
constexpr double kDsd64G2 = 1.785050110625352e-03;
constexpr std::array<double, 5> kDsd64A = {8.064747165815359e-01, 2.503732528770565e-01,
                                           6.278751067875100e-02, 8.509279623137125e-03,
                                           5.569947694407509e-04};

constexpr double kDsd128G1 = 1.681544571754401e-04;
constexpr double kDsd128G2 = 4.463123263294122e-04;
constexpr std::array<double, 5> kDsd128A = {8.074069989387320e-01, 2.517149094320121e-01,
                                            6.407180528163080e-02, 8.807962141626846e-03,
                                            6.378834508941079e-04};

template <std::size_t Pairs>
void halfBand2x(std::array<double, 16>& ring, std::size_t& pos, const std::array<double, Pairs>& taps,
                double in, double& outEven, double& outOdd) noexcept {
    ring[pos] = in;
    // Even phase at t = n - Pairs; odd phase centered at t = n - Pairs + 0.5 (strictly chronological).
    outEven = ring[(pos - Pairs) & 15u];
    double acc = 0.0;
    for (std::size_t k = 0; k < Pairs; ++k) {
        const double a = ring[(pos - (Pairs - 1 - k)) & 15u];
        const double b = ring[(pos - (Pairs + k)) & 15u];
        acc += taps[k] * (a + b);
    }
    outOdd = acc;
    pos = (pos + 1u) & 15u;
}

} // namespace

DsdModulator::DsdModulator(int inputSampleRate, int channels, DsdRate rate)
    : m_inputSampleRate(std::max(8000, inputSampleRate))
    , m_channels(std::max(1, channels))
    , m_rate(rate == DsdRate::Off ? DsdRate::Dsd64 : rate)
    , m_stage1Rate(dsdBitRateFor(m_rate) / 8)
    , m_states(static_cast<std::size_t>(m_channels)) {
    if (m_rate == DsdRate::Dsd128) {
        m_g1 = kDsd128G1;
        m_g2 = kDsd128G2;
        m_a = kDsd128A;
    } else {
        m_g1 = kDsd64G1;
        m_g2 = kDsd64G2;
        m_a = kDsd64A;
    }
    if (m_inputSampleRate != m_stage1Rate) {
        m_resampler = std::make_unique<FixedResampler>(m_inputSampleRate, m_stage1Rate, m_channels);
    }
}

void DsdModulator::reset() {
    if (m_resampler) {
        m_resampler->clear();
    }
    for (auto& st : m_states) {
        st = ChannelState{};
    }
    m_dopOddFrame = false;
}

void DsdModulator::upsampleInputToStage1(std::span<const double> pcmInterleaved,
                                         std::vector<double>& stage1Out) {
    if (!m_resampler) {
        stage1Out.assign(pcmInterleaved.begin(), pcmInterleaved.end());
        return;
    }
    stage1Out.clear();
    m_resampler->process(pcmInterleaved, stage1Out);
}

std::uint8_t DsdModulator::modulateSingleBit(ChannelState& ch, double x) noexcept {
    const double u = std::clamp(x * kSacdModulationGain, -0.75, 0.75);
    const double qIn = u + m_a[0] * ch.s1 + m_a[1] * ch.s2 + m_a[2] * ch.s3 + m_a[3] * ch.s4 + m_a[4] * ch.s5;
    const std::uint8_t bit = qIn >= 0.0 ? 1u : 0u;
    const double y = bit != 0u ? 1.0 : -1.0;
    const double e = u - y;

    // 5th-order CIFF state update. Normal 0 dB SACD signals keep |s5| <= ~650; if an abusive
    // overload transient pushes the loop outside its basin of attraction, reset the higher-order
    // integrators cleanly so the modulator snaps back immediately (standard SACD watchdog).
    const double s1Next = ch.s1 + e;
    const double s2Next = ch.s2 + ch.s1 - m_g1 * ch.s3;
    const double s3Next = ch.s3 + s2Next;
    const double s4Next = ch.s4 + ch.s3 - m_g2 * ch.s5;
    const double s5Next = ch.s5 + s4Next;

    if (std::abs(s5Next) > 1800.0 || std::abs(s4Next) > 400.0 || !std::isfinite(s5Next)) {
        ch.s1 = std::clamp(e, -1.0, 1.0);
        ch.s2 = 0.0;
        ch.s3 = 0.0;
        ch.s4 = 0.0;
        ch.s5 = 0.0;
    } else {
        ch.s1 = s1Next;
        ch.s2 = s2Next;
        ch.s3 = s3Next;
        ch.s4 = s4Next;
        ch.s5 = s5Next;
    }
    return bit;
}

void DsdModulator::pushStage1Sample(ChannelState& ch, double sample,
                                    std::array<std::uint8_t, 8>& bitsOut) noexcept {
    // 3 cascaded half-band 2x interpolators -> 8 DSD-rate samples per stage-1 sample.
    double s2a = 0.0;
    double s2b = 0.0;
    halfBand2x(ch.hb1, ch.hb1Pos, kHb1Taps, sample, s2a, s2b);

    std::array<double, 4> s4{};
    halfBand2x(ch.hb2, ch.hb2Pos, kHb2Taps, s2a, s4[0], s4[1]);
    halfBand2x(ch.hb2, ch.hb2Pos, kHb2Taps, s2b, s4[2], s4[3]);

    for (std::size_t i = 0; i < 4; ++i) {
        double d0 = 0.0;
        double d1 = 0.0;
        halfBand2x(ch.hb3, ch.hb3Pos, kHb3Taps, s4[i], d0, d1);
        bitsOut[i * 2] = modulateSingleBit(ch, d0);
        bitsOut[i * 2 + 1] = modulateSingleBit(ch, d1);
    }
}

void DsdModulator::processToDopFloat(std::span<const double> pcmInterleaved,
                                     std::vector<float>& outDopInterleaved) {
    if (pcmInterleaved.empty()) {
        return;
    }
    upsampleInputToStage1(pcmInterleaved, m_stage1Buf);
    const auto channels = static_cast<std::size_t>(m_channels);
    const std::size_t stage1Frames = m_stage1Buf.size() / channels;
    // Every 2 stage-1 frames (2 * 8 = 16 DSD bits) produce 1 DoP PCM frame per channel.
    outDopInterleaved.reserve(outDopInterleaved.size() + ((stage1Frames + 1) / 2) * channels);

    std::array<std::uint8_t, 8> bits{};
    for (std::size_t f = 0; f < stage1Frames; ++f) {
        bool ready = false;
        for (std::size_t c = 0; c < channels; ++c) {
            auto& ch = m_states[c];
            pushStage1Sample(ch, m_stage1Buf[f * channels + c], bits);
            for (const std::uint8_t b : bits) {
                ch.bitAcc = static_cast<std::uint16_t>((ch.bitAcc << 1) | (b & 1u));
            }
            ch.bitCount += 8;
            if (c == 0 && ch.bitCount >= 16) {
                ready = true;
            }
        }
        if (ready) {
            const std::uint8_t marker = m_dopOddFrame ? 0xFAu : 0x05u;
            m_dopOddFrame = !m_dopOddFrame;
            for (std::size_t c = 0; c < channels; ++c) {
                auto& ch = m_states[c];
                outDopInterleaved.push_back(packDopWordToFloat(marker, ch.bitAcc));
                ch.bitAcc = 0;
                ch.bitCount = 0;
            }
        }
    }
}

void DsdModulator::processToDsdBytes(std::span<const double> pcmInterleaved,
                                     std::vector<std::uint8_t>& outDsdBytes) {
    if (pcmInterleaved.empty()) {
        return;
    }
    upsampleInputToStage1(pcmInterleaved, m_stage1Buf);
    const auto channels = static_cast<std::size_t>(m_channels);
    const std::size_t stage1Frames = m_stage1Buf.size() / channels;
    outDsdBytes.reserve(outDsdBytes.size() + stage1Frames * channels);

    std::array<std::uint8_t, 8> bits{};
    for (std::size_t f = 0; f < stage1Frames; ++f) {
        for (std::size_t c = 0; c < channels; ++c) {
            pushStage1Sample(m_states[c], m_stage1Buf[f * channels + c], bits);
            std::uint8_t byte = 0;
            for (const std::uint8_t b : bits) {
                byte = static_cast<std::uint8_t>((byte << 1) | (b & 1u));
            }
            outDsdBytes.push_back(byte);
        }
    }
}

} // namespace opus::audio
