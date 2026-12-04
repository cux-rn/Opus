// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/Convolver.h"

#include "opus/audio/Decoder.h"
#include "opus/audio/Resampler.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace opus::audio {

namespace {

/// In-place Radix-2 Cooley-Tukey FFT (`inverse == true` computes unscaled IFFT divided by `n`).
void fftRadix2(std::vector<std::complex<double>>& x, bool inverse) {
    const std::size_t n = x.size();
    for (std::size_t i = 1, j = 0; i < n; ++i) {
        std::size_t bit = n >> 1;
        for (; (j & bit) != 0; bit >>= 1) {
            j ^= bit;
        }
        j ^= bit;
        if (i < j) {
            std::swap(x[i], x[j]);
        }
    }

    for (std::size_t len = 2; len <= n; len <<= 1) {
        const double ang = (inverse ? 2.0 : -2.0) * std::numbers::pi / static_cast<double>(len);
        const std::complex<double> wLen(std::cos(ang), std::sin(ang));
        const std::size_t half = len >> 1;
        for (std::size_t i = 0; i < n; i += len) {
            std::complex<double> w(1.0, 0.0);
            for (std::size_t j = 0; j < half; ++j) {
                const auto u = x[i + j];
                const auto v = x[i + j + half] * w;
                x[i + j] = u + v;
                x[i + j + half] = u - v;
                w *= wLen;
            }
        }
    }

    if (inverse) {
        const double invN = 1.0 / static_cast<double>(n);
        for (auto& c : x) {
            c *= invN;
        }
    }
}

} // namespace

Convolver::Convolver(int sampleRate, int channels)
    : m_sampleRate(std::max(1, sampleRate))
    , m_channels(std::max(1, channels))
    , m_ch(static_cast<std::size_t>(m_channels))
    , m_fftWork(kFftSize)
    , m_accum(kFftSize) {
    for (ChannelData& ch : m_ch) {
        ch.inputOverlap.assign(kBlockSize, 0.0);
        ch.pendingIn.assign(kBlockSize, 0.0);
        ch.readyOut.assign(kBlockSize, 0.0);
        ch.dryDelay.assign(kBlockSize, 0.0);
    }
}

Result<void> Convolver::loadImpulseResponse(const std::filesystem::path& path) {
    auto opened = Decoder::open(path);
    if (!opened) {
        return tl::unexpected(opened.error());
    }
    Decoder& decoder = **opened;
    const SourceFormat& fmt = decoder.format();
    if (fmt.sampleRate <= 0 || fmt.channels <= 0) {
        return makeError(ErrorCode::Corrupt, "invalid impulse response format");
    }

    const std::size_t maxFrames = static_cast<std::size_t>(fmt.sampleRate) * kMaxIrSeconds;
    const auto irCh = static_cast<std::size_t>(fmt.channels);
    std::vector<double> raw;
    constexpr std::size_t kChunk = 4096;
    std::vector<double> buf(kChunk * irCh);
    std::size_t totalFrames = 0;
    while (totalFrames < maxFrames) {
        auto frames = decoder.read(buf);
        if (!frames) {
            return tl::unexpected(frames.error());
        }
        if (*frames == 0) {
            break;
        }
        const std::size_t take = std::min(*frames, maxFrames - totalFrames);
        raw.insert(raw.end(), buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(take * irCh));
        totalFrames += take;
    }
    if (totalFrames == 0) {
        return makeError(ErrorCode::Corrupt, "impulse response file is empty");
    }
    return loadImpulseSamples(raw, fmt.channels, fmt.sampleRate);
}

Result<void> Convolver::loadImpulseSamples(std::span<const double> irInterleaved, int irChannels,
                                           int irSampleRate) {
    if (irInterleaved.empty() || irChannels <= 0 || irSampleRate <= 0) {
        return makeError(ErrorCode::InvalidArgument, "empty impulse response");
    }

    std::vector<double> resampled;
    std::span<const double> src = irInterleaved;
    if (irSampleRate != m_sampleRate) {
        FixedResampler rs(irSampleRate, m_sampleRate, irChannels);
        rs.process(irInterleaved, resampled);
        rs.flush(resampled);
        // Scale amplitude by rate ratio so DC/band gain is preserved after sample-rate conversion.
        const double gainScale = static_cast<double>(irSampleRate) / static_cast<double>(m_sampleRate);
        for (double& s : resampled) {
            s *= gainScale;
        }
        src = resampled;
    }

    const auto irCh = static_cast<std::size_t>(irChannels);
    const std::size_t maxFrames = static_cast<std::size_t>(m_sampleRate) * kMaxIrSeconds;
    const std::size_t frames = std::min(src.size() / irCh, maxFrames);
    if (frames == 0) {
        return makeError(ErrorCode::InvalidArgument, "impulse response has zero frames");
    }

    m_irLengthFrames = static_cast<int>(frames);
    m_numPartitions = (frames + kBlockSize - 1) / kBlockSize;
    m_irPartitions.assign(m_numPartitions, 1);
    m_irPartitionsEmpty = false;

    for (std::size_t c = 0; c < static_cast<std::size_t>(m_channels); ++c) {
        const std::size_t srcCh = std::min(c, irCh - 1);
        ChannelData& ch = m_ch[c];
        ch.irFreq.assign(m_numPartitions, std::vector<std::complex<double>>(kFftSize, {0.0, 0.0}));
        ch.fdl.assign(m_numPartitions, std::vector<std::complex<double>>(kFftSize, {0.0, 0.0}));

        for (std::size_t p = 0; p < m_numPartitions; ++p) {
            std::fill(m_fftWork.begin(), m_fftWork.end(), std::complex<double>{0.0, 0.0});
            const std::size_t start = p * kBlockSize;
            const std::size_t count = std::min(kBlockSize, frames - start);
            for (std::size_t i = 0; i < count; ++i) {
                m_fftWork[i] = {src[(start + i) * irCh + srcCh], 0.0};
            }
            fftRadix2(m_fftWork, false);
            ch.irFreq[p] = m_fftWork;
        }
    }

    reset();
    return {};
}

void Convolver::clearImpulseResponse() {
    m_irLengthFrames = 0;
    m_numPartitions = 0;
    m_irPartitions.clear();
    m_irPartitionsEmpty = true;
    for (ChannelData& ch : m_ch) {
        ch.irFreq.clear();
        ch.fdl.clear();
    }
    reset();
}

void Convolver::reset() noexcept {
    m_fdlHead = 0;
    m_fillPos = 0;
    for (ChannelData& ch : m_ch) {
        std::fill(ch.inputOverlap.begin(), ch.inputOverlap.end(), 0.0);
        std::fill(ch.pendingIn.begin(), ch.pendingIn.end(), 0.0);
        std::fill(ch.readyOut.begin(), ch.readyOut.end(), 0.0);
        std::fill(ch.dryDelay.begin(), ch.dryDelay.end(), 0.0);
        for (auto& slot : ch.fdl) {
            std::fill(slot.begin(), slot.end(), std::complex<double>{0.0, 0.0});
        }
    }
}

void Convolver::convolveBlock() {
    for (std::size_t c = 0; c < static_cast<std::size_t>(m_channels); ++c) {
        ChannelData& ch = m_ch[c];
        // Overlap-save input block: [prev kBlockSize samples | current kBlockSize samples].
        for (std::size_t i = 0; i < kBlockSize; ++i) {
            m_fftWork[i] = {ch.inputOverlap[i], 0.0};
            m_fftWork[kBlockSize + i] = {ch.pendingIn[i], 0.0};
        }
        ch.inputOverlap = ch.pendingIn;

        fftRadix2(m_fftWork, false);
        ch.fdl[m_fdlHead] = m_fftWork;

        // Frequency-domain multiply-accumulate across all partitions.
        std::fill(m_accum.begin(), m_accum.end(), std::complex<double>{0.0, 0.0});
        for (std::size_t p = 0; p < m_numPartitions; ++p) {
            const std::size_t slot = (m_fdlHead + m_numPartitions - p) % m_numPartitions;
            const auto& xFreq = ch.fdl[slot];
            const auto& hFreq = ch.irFreq[p];
            for (std::size_t k = 0; k < kFftSize; ++k) {
                m_accum[k] += xFreq[k] * hFreq[k];
            }
        }

        fftRadix2(m_accum, true);
        // Overlap-save discards the first kBlockSize aliased samples and keeps the second half.
        for (std::size_t i = 0; i < kBlockSize; ++i) {
            ch.readyOut[i] = m_accum[kBlockSize + i].real();
        }
    }
    m_fdlHead = (m_fdlHead + 1) % m_numPartitions;
}

void Convolver::process(std::span<double> interleaved, double wetMix, double gainLinear) {
    if (!loaded() || interleaved.empty()) {
        return;
    }
    const double wet = std::clamp(wetMix, 0.0, 1.0);
    const double dry = 1.0 - wet;
    const auto chCount = static_cast<std::size_t>(m_channels);
    const std::size_t frames = interleaved.size() / chCount;

    for (std::size_t f = 0; f < frames; ++f) {
        const std::size_t base = f * chCount;
        for (std::size_t c = 0; c < chCount; ++c) {
            ChannelData& ch = m_ch[c];
            const double inSample = interleaved[base + c];
            const double delayedDry = ch.dryDelay[m_fillPos];
            const double wetSample = ch.readyOut[m_fillPos] * gainLinear;

            ch.pendingIn[m_fillPos] = inSample;
            ch.dryDelay[m_fillPos] = inSample;
            interleaved[base + c] = dry * delayedDry + wet * wetSample;
        }
        ++m_fillPos;
        if (m_fillPos == kBlockSize) {
            convolveBlock();
            m_fillPos = 0;
        }
    }
}

} // namespace opus::audio
