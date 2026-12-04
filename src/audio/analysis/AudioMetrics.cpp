// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/AudioMetrics.h"

#include "opus/audio/Decoder.h"
#include "opus/audio/HdcdProcessor.h"

extern "C" {
#include <libavutil/md5.h>
#include <libavutil/mem.h>
}

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstring>
#include <fstream>
#include <memory>
#include <numbers>

namespace opus::audio {

namespace {

constexpr double kMinDbAmplitude = 1e-6; // -120 dB floor
constexpr double kClipThreshold = 0.9999;
constexpr std::size_t kClipMinRun = 3;
constexpr std::size_t kMaxFftBlocks = 256;

double linearToDb(double linear) noexcept {
    if (linear <= kMinDbAmplitude) {
        return -120.0;
    }
    return 20.0 * std::log10(linear);
}

/// Evaluates 4-point Catmull-Rom cubic interpolation at t in (0, 1) between s1 and s2.
double cubicInterp(double s0, double s1, double s2, double s3, double t) noexcept {
    const double a = -0.5 * s0 + 1.5 * s1 - 1.5 * s2 + 0.5 * s3;
    const double b = s0 - 2.5 * s1 + 2.0 * s2 - 0.5 * s3;
    const double c = -0.5 * s0 + 0.5 * s2;
    const double d = s1;
    return ((a * t + b) * t + c) * t + d;
}

/// In-place Radix-2 Cooley-Tukey FFT (`n` must be a power of 2).
void fftRadix2(std::vector<std::complex<double>>& x) {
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
        const double ang = -2.0 * std::numbers::pi / static_cast<double>(len);
        const std::complex<double> wLen(std::cos(ang), std::sin(ang));
        for (std::size_t i = 0; i < n; i += len) {
            std::complex<double> w(1.0, 0.0);
            const std::size_t half = len >> 1;
            for (std::size_t j = 0; j < half; ++j) {
                const auto u = x[i + j];
                const auto v = x[i + j + half] * w;
                x[i + j] = u + v;
                x[i + j + half] = u - v;
                w *= wLen;
            }
        }
    }
}

} // namespace

AudioMetricsAnalyzer::AudioMetricsAnalyzer(int sampleRate, int channels)
    : m_sampleRate(std::max(1, sampleRate))
    , m_channels(std::max(1, channels))
    , m_loudness(m_sampleRate, m_channels)
    , m_drBlockFrames(static_cast<std::size_t>(m_sampleRate) * 3)
    , m_ch(static_cast<std::size_t>(m_channels))
    , m_fftWindow(kFftSize)
    , m_fftBuf(kFftSize)
    , m_avgSpectrum(kFftSize / 2 + 1, 0.0)
    , m_specBuf(kFftSize) {
    m_specCols.reserve(kMaxRawSpecCols);
    for (std::size_t i = 0; i < kFftSize; ++i) {
        m_fftWindow[i] = 0.5 * (1.0 - std::cos(2.0 * std::numbers::pi * static_cast<double>(i) /
                                               static_cast<double>(kFftSize - 1)));
    }
}

void AudioMetricsAnalyzer::process(std::span<const double> interleaved, std::size_t frameCount) {
    if (frameCount == 0 || m_channels <= 0) {
        return;
    }
    m_loudness.process(interleaved, frameCount);

    const auto chCount = static_cast<std::size_t>(m_channels);
    const double invCh = 1.0 / static_cast<double>(m_channels);

    for (std::size_t f = 0; f < frameCount; ++f) {
        double mono = 0.0;
        const std::size_t base = f * chCount;
        for (std::size_t c = 0; c < chCount; ++c) {
            const double x = interleaved[base + c];
            const double ax = std::abs(x);
            mono += x;

            m_totalSumSq += x * x;
            ++m_totalSamples;
            if (ax > m_samplePeak) {
                m_samplePeak = ax;
            }
            if (ax > m_truePeak) {
                m_truePeak = ax;
            }

            ChannelState& st = m_ch[c];
            st.blockSumSq += x * x;
            if (ax > st.blockPeak) {
                st.blockPeak = ax;
            }

            // 4x oversampled cubic inter-sample true peak.
            if (st.histCount < 4) {
                st.hist[st.histCount++] = x;
            } else {
                st.hist[0] = st.hist[1];
                st.hist[1] = st.hist[2];
                st.hist[2] = st.hist[3];
                st.hist[3] = x;
            }
            if (st.histCount == 4) {
                // Exact bound: Catmull-Rom max L1 kernel weight is 20/16 = 1.25 (at t = 0.5),
                // so an inter-sample peak can only beat m_truePeak if some point in the 4-tap window
                // exceeds 0.8 * m_truePeak. Skipping quiet regions cuts 192 kHz CPU cost by >3x.
                const double thresh = m_truePeak * 0.79;
                if (ax > thresh || std::abs(st.hist[0]) > thresh || std::abs(st.hist[1]) > thresh ||
                    std::abs(st.hist[2]) > thresh) {
                    const double p1 =
                        std::abs(cubicInterp(st.hist[0], st.hist[1], st.hist[2], st.hist[3], 0.25));
                    const double p2 =
                        std::abs(cubicInterp(st.hist[0], st.hist[1], st.hist[2], st.hist[3], 0.50));
                    const double p3 =
                        std::abs(cubicInterp(st.hist[0], st.hist[1], st.hist[2], st.hist[3], 0.75));
                    m_truePeak = std::max({m_truePeak, p1, p2, p3});
                }
            }

            // Consecutive digital clipping detector (>= 3 consecutive full-scale samples).
            if (ax >= kClipThreshold) {
                ++st.clipRun;
                if (st.clipRun == kClipMinRun) {
                    m_clippedSamples += kClipMinRun;
                } else if (st.clipRun > kClipMinRun) {
                    ++m_clippedSamples;
                }
            } else {
                st.clipRun = 0;
            }
        }

        // Accumulate 3-second TT-DR14 blocks.
        ++m_drBlockCount;
        if (m_drBlockCount >= m_drBlockFrames) {
            flushDrBlock(false);
        }

        // Sample evenly spaced 1024-sample Hann-windowed blocks for spectral cutoff estimation.
        if (m_fftBlocksAccumulated < kMaxFftBlocks) {
            if (m_fftHopSkip > 0) {
                --m_fftHopSkip;
            } else {
                m_fftBuf[m_fftFill++] = mono * invCh;
                if (m_fftFill == kFftSize) {
                    processFftBlock();
                    m_fftFill = 0;
                    // Step ~0.35 s between spectral snapshots so we sample across the whole track.
                    m_fftHopSkip = static_cast<std::size_t>(m_sampleRate / 3);
                }
            }
        }

        // Streaming decimated full-track STFT spectrogram.
        if (m_specSkip > 0) {
            --m_specSkip;
        } else {
            m_specBuf[m_specFill++] = mono * invCh;
            if (m_specFill == kFftSize) {
                processSpectrogramBlock();
                m_specFill = 0;
                m_specSkip = m_specHopFrames > kFftSize ? (m_specHopFrames - kFftSize) : 0;
            }
        }
    }
}

void AudioMetricsAnalyzer::flushDrBlock(bool allowPartial) {
    if (m_drBlockCount == 0) {
        return;
    }
    if (!allowPartial && m_drBlockCount < m_drBlockFrames) {
        return;
    }
    const double invN = 1.0 / static_cast<double>(m_drBlockCount);
    for (ChannelState& st : m_ch) {
        // TT-DR14 sine-normalized block RMS: sqrt(2 * mean(x^2)).
        const double rms = std::sqrt(2.0 * st.blockSumSq * invN);
        st.blockRms.push_back(rms);
        st.blockPeaks.push_back(st.blockPeak);
        st.blockSumSq = 0.0;
        st.blockPeak = 0.0;
    }
    m_drBlockCount = 0;
}

void AudioMetricsAnalyzer::processFftBlock() {
    // Skip near-silent blocks (< -50 dBFS RMS) so intro/outro silence doesn't dilute the spectrum.
    double energy = 0.0;
    for (double s : m_fftBuf) {
        energy += s * s;
    }
    if (energy / static_cast<double>(kFftSize) < 1e-5) {
        return;
    }

    std::vector<std::complex<double>> bins(kFftSize);
    for (std::size_t i = 0; i < kFftSize; ++i) {
        bins[i] = {m_fftBuf[i] * m_fftWindow[i], 0.0};
    }
    fftRadix2(bins);

    const std::size_t half = kFftSize / 2;
    for (std::size_t k = 0; k <= half; ++k) {
        const double magSq = std::norm(bins[k]) / static_cast<double>(kFftSize * kFftSize);
        m_avgSpectrum[k] += magSq;
    }
    ++m_fftBlocksAccumulated;
}

void AudioMetricsAnalyzer::processSpectrogramBlock() {
    std::vector<std::complex<double>> bins(kFftSize);
    for (std::size_t i = 0; i < kFftSize; ++i) {
        bins[i] = {m_specBuf[i] * m_fftWindow[i], 0.0};
    }
    fftRadix2(bins);

    // Hann window coherent gain = 0.5 -> divide power by (0.5 * N)^2 so 0 dBFS sine sits near -6 dB.
    const double normScale = 4.0 / static_cast<double>(kFftSize * kFftSize);
    const std::size_t half = kFftSize / 2;
    std::array<float, kSpectrogramHeight> col{};
    for (std::size_t row = 0; row < kSpectrogramHeight; ++row) {
        // Row 0 = Nyquist, row (H - 1) = 0 Hz.
        const std::size_t invRow = kSpectrogramHeight - 1 - row;
        const std::size_t binLo = (invRow * half) / kSpectrogramHeight;
        const std::size_t binHi = std::max(binLo + 1, ((invRow + 1) * half) / kSpectrogramHeight);
        double peakPower = 1e-12;
        for (std::size_t k = binLo; k < binHi && k <= half; ++k) {
            const double p = std::norm(bins[k]) * normScale;
            if (p > peakPower) {
                peakPower = p;
            }
        }
        col[row] = static_cast<float>(10.0 * std::log10(peakPower));
    }
    m_specCols.push_back(col);

    // Power-of-2 peak-preserving decimation keeps memory O(1) and time resolution uniform for any track
    // length.
    if (m_specCols.size() >= kMaxRawSpecCols) {
        const std::size_t halved = m_specCols.size() / 2;
        for (std::size_t i = 0; i < halved; ++i) {
            for (std::size_t r = 0; r < kSpectrogramHeight; ++r) {
                m_specCols[i][r] = std::max(m_specCols[i * 2][r], m_specCols[i * 2 + 1][r]);
            }
        }
        m_specCols.resize(halved);
        m_specHopFrames *= 2;
    }
}

AudioQualityReport AudioMetricsAnalyzer::finish() const {
    AudioQualityReport report;
    report.sampleRate = m_sampleRate;
    report.channels = m_channels;
    report.loudness = m_loudness.finish();
    report.clippedSamples = m_clippedSamples;

    if (m_totalSamples == 0) {
        return report;
    }

    report.samplePeakDbfs = linearToDb(m_samplePeak);
    report.truePeakDbtp = linearToDb(m_truePeak);
    report.rmsDbfs = linearToDb(std::sqrt(m_totalSumSq / static_cast<double>(m_totalSamples)));

    // Compute TT-DR14 per channel and average.
    double drSum = 0.0;
    int drChannels = 0;
    for (const ChannelState& st : m_ch) {
        std::vector<double> rmsList = st.blockRms;
        std::vector<double> peakList = st.blockPeaks;
        // Include partial block if track was shorter than 3 seconds.
        if (rmsList.empty() && m_drBlockCount > 0) {
            const double invN = 1.0 / static_cast<double>(m_drBlockCount);
            rmsList.push_back(std::sqrt(2.0 * st.blockSumSq * invN));
            peakList.push_back(st.blockPeak);
        }
        if (rmsList.empty()) {
            continue;
        }
        std::sort(rmsList.begin(), rmsList.end(), std::greater<double>());
        std::sort(peakList.begin(), peakList.end(), std::greater<double>());

        const std::size_t topCount = std::max<std::size_t>(1, rmsList.size() / 5);
        double topSq = 0.0;
        for (std::size_t i = 0; i < topCount; ++i) {
            topSq += rmsList[i] * rmsList[i];
        }
        const double topRms = std::sqrt(topSq / static_cast<double>(topCount));
        const double refPeak = peakList.size() >= 2 ? peakList[1] : peakList[0];
        if (topRms > kMinDbAmplitude && refPeak > kMinDbAmplitude) {
            const double dr = std::max(0.0, 20.0 * std::log10(refPeak / topRms));
            drSum += dr;
            ++drChannels;
        }
    }
    if (drChannels > 0) {
        report.dynamicRangeDb = drSum / static_cast<double>(drChannels);
        report.dynamicRangeScore = static_cast<int>(std::lround(report.dynamicRangeDb));
    }

    // Estimate upper spectral cutoff frequency from averaged power spectrum.
    if (m_fftBlocksAccumulated > 0) {
        const std::size_t half = kFftSize / 2;
        const double invBlocks = 1.0 / static_cast<double>(m_fftBlocksAccumulated);
        const double binHz = static_cast<double>(m_sampleRate) / static_cast<double>(kFftSize);

        const std::size_t refLo = std::clamp<std::size_t>(static_cast<std::size_t>(500.0 / binHz), 1, half);
        const std::size_t refHi =
            std::clamp<std::size_t>(static_cast<std::size_t>(4000.0 / binHz), refLo, half);
        double refPower = 0.0;
        for (std::size_t k = refLo; k <= refHi; ++k) {
            refPower += m_avgSpectrum[k] * invBlocks;
        }
        refPower /= static_cast<double>(refHi - refLo + 1);

        if (refPower > 1e-12) {
            const double refDb = 10.0 * std::log10(refPower);
            // Threshold: within 56 dB of mid-band reference power (and above -92 dB floor).
            const double thresholdDb = std::max(-92.0, refDb - 56.0);
            std::size_t cutoffBin = refHi;
            for (std::size_t k = half - 2; k >= refLo; --k) {
                double localAvg = 0.0;
                for (std::size_t j = k - 2; j <= k + 2; ++j) {
                    localAvg += m_avgSpectrum[j] * invBlocks;
                }
                localAvg /= 5.0;
                const double localDb = localAvg > 1e-15 ? 10.0 * std::log10(localAvg) : -150.0;
                if (localDb >= thresholdDb) {
                    cutoffBin = k;
                    break;
                }
                if (k == refLo) {
                    break;
                }
            }
            report.spectralCutoffHz = static_cast<double>(cutoffBin) * binHz;
            // Flag sharp brickwall shelf below 18.8 kHz on >= 44.1 kHz material.
            report.brickwallCutoff = (m_sampleRate >= 44100 && report.spectralCutoffHz > 4000.0 &&
                                      report.spectralCutoffHz < 18800.0);
        }
    }

    // Finalize normalized 240 x 96 spectrogram matrix (dB range -96..-6 mapped to 0..255).
    if (!m_specCols.empty()) {
        report.spectrogramWidth = static_cast<int>(kSpectrogramWidth);
        report.spectrogramHeight = static_cast<int>(kSpectrogramHeight);
        report.spectrogram.assign(kSpectrogramWidth * kSpectrogramHeight, 0);
        const std::size_t srcCols = m_specCols.size();
        for (std::size_t x = 0; x < kSpectrogramWidth; ++x) {
            const std::size_t c0 = (x * srcCols) / kSpectrogramWidth;
            const std::size_t c1 =
                std::min(srcCols, std::max(c0 + 1, ((x + 1) * srcCols) / kSpectrogramWidth));
            for (std::size_t y = 0; y < kSpectrogramHeight; ++y) {
                float db = -120.0f;
                for (std::size_t c = c0; c < c1; ++c) {
                    if (m_specCols[c][y] > db) {
                        db = m_specCols[c][y];
                    }
                }
                const float norm = std::clamp((db + 96.0f) / 90.0f, 0.0f, 1.0f);
                report.spectrogram[y * kSpectrogramWidth + x] =
                    static_cast<std::uint8_t>(std::lround(norm * 255.0f));
            }
        }
    }

    report.valid = (m_samplePeak > kMinDbAmplitude);
    return report;
}

namespace {

struct FlacStreamInfoMd5 {
    bool isFlac = false;
    bool md5Present = false;
    int bitsPerSample = 0;
    std::array<std::uint8_t, 16> expectedMd5{};
};

/// Reads the 16-byte STREAMINFO MD5 signature and bit depth directly from a FLAC file header
/// (handling optional leading ID3v2 tags, RFC 9639).
FlacStreamInfoMd5 readFlacStreaminfoMd5(const std::filesystem::path& path) {
    FlacStreamInfoMd5 info;
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return info;
    }

    std::array<std::uint8_t, 10> hdr{};
    in.read(reinterpret_cast<char*>(hdr.data()), 4);
    if (in.gcount() < 4) {
        return info;
    }

    // Skip optional leading ID3v2 tag before "fLaC".
    if (hdr[0] == 'I' && hdr[1] == 'D' && hdr[2] == '3') {
        in.read(reinterpret_cast<char*>(hdr.data() + 4), 6);
        if (in.gcount() < 6) {
            return info;
        }
        const std::uint32_t tagSize = (static_cast<std::uint32_t>(hdr[6] & 0x7F) << 21) |
                                      (static_cast<std::uint32_t>(hdr[7] & 0x7F) << 14) |
                                      (static_cast<std::uint32_t>(hdr[8] & 0x7F) << 7) |
                                      static_cast<std::uint32_t>(hdr[9] & 0x7F);
        in.seekg(static_cast<std::streamoff>(tagSize), std::ios::cur);
        in.read(reinterpret_cast<char*>(hdr.data()), 4);
        if (in.gcount() < 4) {
            return info;
        }
    }

    if (hdr[0] != 'f' || hdr[1] != 'L' || hdr[2] != 'a' || hdr[3] != 'C') {
        return info;
    }

    // First metadata block must be STREAMINFO (type 0, length 34 bytes).
    std::array<std::uint8_t, 4> blockHdr{};
    in.read(reinterpret_cast<char*>(blockHdr.data()), 4);
    if (in.gcount() < 4) {
        return info;
    }
    const std::uint8_t blockType = blockHdr[0] & 0x7F;
    const std::uint32_t blockLen = (static_cast<std::uint32_t>(blockHdr[1]) << 16) |
                                   (static_cast<std::uint32_t>(blockHdr[2]) << 8) |
                                   static_cast<std::uint32_t>(blockHdr[3]);
    if (blockType != 0 || blockLen < 34) {
        return info;
    }

    std::array<std::uint8_t, 34> si{};
    in.read(reinterpret_cast<char*>(si.data()), 34);
    if (in.gcount() < 34) {
        return info;
    }

    info.isFlac = true;
    info.bitsPerSample = (((si[12] & 0x01) << 4) | (si[13] >> 4)) + 1;
    std::memcpy(info.expectedMd5.data(), si.data() + 18, 16);
    info.md5Present =
        std::any_of(info.expectedMd5.begin(), info.expectedMd5.end(), [](std::uint8_t b) { return b != 0; });
    return info;
}

struct AvMd5Deleter {
    void operator()(AVMD5* p) const { av_free(p); }
};

} // namespace

Result<AudioQualityReport> AudioMetricsAnalyzer::analyzeFile(const std::filesystem::path& path,
                                                             const std::atomic_bool* cancel) {
    auto opened = Decoder::open(path);
    if (!opened) {
        return tl::unexpected(opened.error());
    }
    Decoder& decoder = **opened;
    const SourceFormat& fmt = decoder.format();
    if (fmt.sampleRate <= 0 || fmt.channels <= 0) {
        return makeError(ErrorCode::Corrupt, "audio file has invalid stream format");
    }

    const FlacStreamInfoMd5 flacInfo = readFlacStreaminfoMd5(path);
    std::unique_ptr<AVMD5, AvMd5Deleter> md5Ctx;
    std::vector<std::uint8_t> md5Bytes;
    const int md5Bps = flacInfo.bitsPerSample;
    const bool checkMd5 =
        flacInfo.isFlac && flacInfo.md5Present && (md5Bps == 8 || md5Bps == 16 || md5Bps == 24);
    if (checkMd5) {
        md5Ctx.reset(av_md5_alloc());
        if (md5Ctx) {
            av_md5_init(md5Ctx.get());
        }
    }

    AudioMetricsAnalyzer analyzer(fmt.sampleRate, fmt.channels);
    std::unique_ptr<HdcdProcessor> hdcd;
    if (HdcdProcessor::isEligible(fmt)) {
        hdcd = std::make_unique<HdcdProcessor>(fmt.sampleRate, fmt.channels);
    }
    constexpr std::size_t kChunkFrames = 4096;
    std::vector<double> buffer(kChunkFrames * static_cast<std::size_t>(fmt.channels));
    while (true) {
        if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) {
            return makeError(ErrorCode::Cancelled, "audio metrics analysis cancelled");
        }
        auto frames = decoder.read(buffer);
        if (!frames) {
            return tl::unexpected(frames.error());
        }
        if (*frames == 0) {
            break;
        }
        const std::size_t sampleCount = *frames * static_cast<std::size_t>(fmt.channels);
        analyzer.process(buffer, *frames);
        if (hdcd) {
            hdcd->analyze(std::span<const double>(buffer.data(), sampleCount));
        }

        if (md5Ctx) {
            const std::size_t bytesPerSample = static_cast<std::size_t>(md5Bps / 8);
            md5Bytes.resize(sampleCount * bytesPerSample);
            auto fastRound = [](double v) -> std::int32_t {
                return static_cast<std::int32_t>(v >= 0.0 ? (v + 0.5) : (v - 0.5));
            };
            if (md5Bps == 8) {
                for (std::size_t i = 0; i < sampleCount; ++i) {
                    const auto v =
                        static_cast<std::int8_t>(std::clamp(fastRound(buffer[i] * 128.0), -128, 127));
                    md5Bytes[i] = static_cast<std::uint8_t>(v);
                }
            } else if (md5Bps == 16) {
                for (std::size_t i = 0; i < sampleCount; ++i) {
                    const auto v =
                        static_cast<std::int16_t>(std::clamp(fastRound(buffer[i] * 32768.0), -32768, 32767));
                    md5Bytes[i * 2] = static_cast<std::uint8_t>(v & 0xFF);
                    md5Bytes[i * 2 + 1] =
                        static_cast<std::uint8_t>((static_cast<std::uint16_t>(v) >> 8) & 0xFF);
                }
            } else if (md5Bps == 24) {
                for (std::size_t i = 0; i < sampleCount; ++i) {
                    const auto v = static_cast<std::int32_t>(
                        std::clamp(fastRound(buffer[i] * 8388608.0), -8388608, 8388607));
                    const auto u = static_cast<std::uint32_t>(v);
                    md5Bytes[i * 3] = static_cast<std::uint8_t>(u & 0xFF);
                    md5Bytes[i * 3 + 1] = static_cast<std::uint8_t>((u >> 8) & 0xFF);
                    md5Bytes[i * 3 + 2] = static_cast<std::uint8_t>((u >> 16) & 0xFF);
                }
            }
            av_md5_update(md5Ctx.get(), md5Bytes.data(), md5Bytes.size());
        }
    }

    AudioQualityReport report = analyzer.finish();
    if (hdcd) {
        const HdcdStatus hs = hdcd->status();
        report.hdcdDetected = hs.detected;
        report.hdcdPeakExtend = hs.peakExtend;
        report.hdcdLle = hs.lleActive;
    }
    if (flacInfo.isFlac) {
        if (!flacInfo.md5Present) {
            report.flacMd5Status = FlacMd5Status::Unset;
        } else if (md5Ctx) {
            std::array<std::uint8_t, 16> actual{};
            av_md5_final(md5Ctx.get(), actual.data());
            report.flacMd5Status =
                (actual == flacInfo.expectedMd5) ? FlacMd5Status::Verified : FlacMd5Status::Mismatch;
        }
    }
    return report;
}

} // namespace opus::audio
