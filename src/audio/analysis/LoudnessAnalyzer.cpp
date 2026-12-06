// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/LoudnessAnalyzer.h"

#include "opus/audio/Decoder.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace opus::audio {

namespace {

constexpr double kAbsoluteGateLufs = -70.0;
constexpr double kRelativeGateOffsetLu = -10.0;
constexpr double kLufsOffset = -0.691;

/// ITU-R BS.1770-4 Stage 1 high-shelf pre-filter bilinear transform for any sample rate.
void makeStage1Shelf(int sampleRate, double& b0, double& b1, double& b2, double& a1, double& a2) {
    constexpr double kF0 = 1681.974450955533;
    constexpr double kGainDb = 3.999843853973347;
    constexpr double kQ = 0.7071752369554196;

    const double fs = static_cast<double>(std::max(8000, sampleRate));
    const double k = std::tan(std::numbers::pi * kF0 / fs);
    const double vh = std::pow(10.0, kGainDb / 20.0);
    const double vb = std::pow(vh, 0.4996667741545416);
    const double a0 = 1.0 + k / kQ + k * k;

    b0 = (vh + vb * k / kQ + k * k) / a0;
    b1 = 2.0 * (k * k - vh) / a0;
    b2 = (vh - vb * k / kQ + k * k) / a0;
    a1 = 2.0 * (k * k - 1.0) / a0;
    a2 = (1.0 - k / kQ + k * k) / a0;
}

/// ITU-R BS.1770-4 Stage 2 RLB high-pass filter bilinear transform for any sample rate.
void makeStage2Highpass(int sampleRate, double& b0, double& b1, double& b2, double& a1, double& a2) {
    constexpr double kF0 = 38.13547087602444;
    constexpr double kQ = 0.5003270373238773;

    const double fs = static_cast<double>(std::max(8000, sampleRate));
    const double k = std::tan(std::numbers::pi * kF0 / fs);
    const double a0 = 1.0 + k / kQ + k * k;

    b0 = 1.0 / a0;
    b1 = -2.0 / a0;
    b2 = 1.0 / a0;
    a1 = 2.0 * (k * k - 1.0) / a0;
    a2 = (1.0 - k / kQ + k * k) / a0;
}

double channelWeight(int channelIndex, int totalChannels) noexcept {
    if (totalChannels <= 3) {
        return 1.0;
    }
    if (totalChannels >= 6 && channelIndex == 3) {
        return 0.0; // LFE excluded from ITU-R BS.1770 loudness sum
    }
    if (channelIndex == 4 || channelIndex == 5) {
        return 1.4125375446227544; // +1.5 dB surround channel weight
    }
    return 1.0;
}

} // namespace

LoudnessAnalyzer::LoudnessAnalyzer(int sampleRate, int channels)
    : m_sampleRate(std::max(8000, sampleRate))
    , m_channels(std::clamp(channels, 1, 8))
    , m_hopFrames(static_cast<std::size_t>(std::max<long long>(1, std::llround(m_sampleRate * 0.1)))) {
    double sb0 = 1.0;
    double sb1 = 0.0;
    double sb2 = 0.0;
    double sa1 = 0.0;
    double sa2 = 0.0;
    makeStage1Shelf(m_sampleRate, sb0, sb1, sb2, sa1, sa2);

    double hb0 = 1.0;
    double hb1 = 0.0;
    double hb2 = 0.0;
    double ha1 = 0.0;
    double ha2 = 0.0;
    makeStage2Highpass(m_sampleRate, hb0, hb1, hb2, ha1, ha2);

    m_filters.resize(static_cast<std::size_t>(m_channels));
    for (int ch = 0; ch < m_channels; ++ch) {
        ChannelFilter& cf = m_filters[static_cast<std::size_t>(ch)];
        cf.shelf = {sb0, sb1, sb2, sa1, sa2, 0.0, 0.0};
        cf.highpass = {hb0, hb1, hb2, ha1, ha2, 0.0, 0.0};
        cf.weight = channelWeight(ch, m_channels);
    }
}

void LoudnessAnalyzer::flushSubBlock() {
    if (m_subFrameCount == 0) {
        return;
    }
    const double meanPower = m_subEnergy / static_cast<double>(m_subFrameCount);
    m_subBlocks.push_back(meanPower);
    if (m_subBlocks.size() >= 4u) {
        const std::size_t n = m_subBlocks.size();
        const double blockPower =
            0.25 * (m_subBlocks[n - 4] + m_subBlocks[n - 3] + m_subBlocks[n - 2] + m_subBlocks[n - 1]);
        m_blockPowers.push_back(blockPower);
    }
    m_subEnergy = 0.0;
    m_subFrameCount = 0;
}

void LoudnessAnalyzer::process(std::span<const double> interleaved, std::size_t frameCount) {
    const auto stride = static_cast<std::size_t>(m_channels);
    if (frameCount == 0 || interleaved.size() < frameCount * stride) {
        return;
    }

    const double* const data = interleaved.data();

    if (m_channels == 2) {
        ChannelFilter& cfL = m_filters[0];
        ChannelFilter& cfR = m_filters[1];
        const double sb0 = cfL.shelf.b0, sb1 = cfL.shelf.b1, sb2 = cfL.shelf.b2;
        const double sa1 = cfL.shelf.a1, sa2 = cfL.shelf.a2;
        const double hb0 = cfL.highpass.b0, hb1 = cfL.highpass.b1, hb2 = cfL.highpass.b2;
        const double ha1 = cfL.highpass.a1, ha2 = cfL.highpass.a2;

        double ls1 = cfL.shelf.z1, ls2 = cfL.shelf.z2;
        double lh1 = cfL.highpass.z1, lh2 = cfL.highpass.z2;
        double rs1 = cfR.shelf.z1, rs2 = cfR.shelf.z2;
        double rh1 = cfR.highpass.z1, rh2 = cfR.highpass.z2;
        double peak = m_samplePeak;
        double subEnergy = m_subEnergy;
        double totalEnergy = m_totalEnergy;

        std::size_t f = 0;
        while (f < frameCount) {
            const std::size_t step = std::min(frameCount - f, m_hopFrames - m_subFrameCount);
            const double* p = data + f * 2;
            const double* const end = p + step * 2;
            while (p < end) {
                const double sL = p[0];
                const double sR = p[1];
                p += 2;

                const double aL = std::abs(sL);
                if (aL > peak) {
                    peak = aL;
                }
                const double aR = std::abs(sR);
                if (aR > peak) {
                    peak = aR;
                }

                const double shL = sb0 * sL + ls1;
                ls1 = sb1 * sL - sa1 * shL + ls2;
                ls2 = sb2 * sL - sa2 * shL;
                const double hpL = hb0 * shL + lh1;
                lh1 = hb1 * shL - ha1 * hpL + lh2;
                lh2 = hb2 * shL - ha2 * hpL;

                const double shR = sb0 * sR + rs1;
                rs1 = sb1 * sR - sa1 * shR + rs2;
                rs2 = sb2 * sR - sa2 * shR;
                const double hpR = hb0 * shR + rh1;
                rh1 = hb1 * shR - ha1 * hpR + rh2;
                rh2 = hb2 * shR - ha2 * hpR;

                const double weightedSq = hpL * hpL + hpR * hpR;
                subEnergy += weightedSq;
                totalEnergy += weightedSq;
            }
            f += step;
            m_subFrameCount += step;
            m_totalFrames += step;
            if (m_subFrameCount >= m_hopFrames) {
                m_subEnergy = subEnergy;
                flushSubBlock();
                subEnergy = 0.0;
            }
        }

        cfL.shelf.z1 = ls1;
        cfL.shelf.z2 = ls2;
        cfL.highpass.z1 = lh1;
        cfL.highpass.z2 = lh2;
        cfR.shelf.z1 = rs1;
        cfR.shelf.z2 = rs2;
        cfR.highpass.z1 = rh1;
        cfR.highpass.z2 = rh2;
        m_samplePeak = peak;
        m_subEnergy = subEnergy;
        m_totalEnergy = totalEnergy;
        return;
    }

    if (m_channels == 1) {
        ChannelFilter& cf = m_filters[0];
        const double sb0 = cf.shelf.b0, sb1 = cf.shelf.b1, sb2 = cf.shelf.b2;
        const double sa1 = cf.shelf.a1, sa2 = cf.shelf.a2;
        const double hb0 = cf.highpass.b0, hb1 = cf.highpass.b1, hb2 = cf.highpass.b2;
        const double ha1 = cf.highpass.a1, ha2 = cf.highpass.a2;

        double s1 = cf.shelf.z1, s2 = cf.shelf.z2;
        double h1 = cf.highpass.z1, h2 = cf.highpass.z2;
        double peak = m_samplePeak;
        double subEnergy = m_subEnergy;
        double totalEnergy = m_totalEnergy;

        std::size_t f = 0;
        while (f < frameCount) {
            const std::size_t step = std::min(frameCount - f, m_hopFrames - m_subFrameCount);
            const double* p = data + f;
            const double* const end = p + step;
            while (p < end) {
                const double s = *p++;
                const double a = std::abs(s);
                if (a > peak) {
                    peak = a;
                }
                const double sh = sb0 * s + s1;
                s1 = sb1 * s - sa1 * sh + s2;
                s2 = sb2 * s - sa2 * sh;
                const double hp = hb0 * sh + h1;
                h1 = hb1 * sh - ha1 * hp + h2;
                h2 = hb2 * sh - ha2 * hp;

                const double weightedSq = hp * hp;
                subEnergy += weightedSq;
                totalEnergy += weightedSq;
            }
            f += step;
            m_subFrameCount += step;
            m_totalFrames += step;
            if (m_subFrameCount >= m_hopFrames) {
                m_subEnergy = subEnergy;
                flushSubBlock();
                subEnergy = 0.0;
            }
        }

        cf.shelf.z1 = s1;
        cf.shelf.z2 = s2;
        cf.highpass.z1 = h1;
        cf.highpass.z2 = h2;
        m_samplePeak = peak;
        m_subEnergy = subEnergy;
        m_totalEnergy = totalEnergy;
        return;
    }

    for (std::size_t f = 0; f < frameCount; ++f) {
        const double* frame = data + f * stride;
        double weightedSq = 0.0;
        for (int ch = 0; ch < m_channels; ++ch) {
            const double sample = frame[ch];
            const double absSample = std::abs(sample);
            if (absSample > m_samplePeak) {
                m_samplePeak = absSample;
            }
            ChannelFilter& cf = m_filters[static_cast<std::size_t>(ch)];
            if (cf.weight <= 0.0) {
                continue;
            }
            const double kWeighted = cf.highpass.tick(cf.shelf.tick(sample));
            weightedSq += cf.weight * kWeighted * kWeighted;
        }
        m_subEnergy += weightedSq;
        m_totalEnergy += weightedSq;
        ++m_subFrameCount;
        ++m_totalFrames;
        if (m_subFrameCount >= m_hopFrames) {
            flushSubBlock();
        }
    }
}

LoudnessResult LoudnessAnalyzer::finishFromBlocks(std::span<const double> blockPowers, double samplePeak) {
    LoudnessResult out;
    out.samplePeak = samplePeak;
    if (blockPowers.empty()) {
        return out;
    }

    const double absPowerThreshold = std::pow(10.0, (kAbsoluteGateLufs - kLufsOffset) / 10.0);

    // Step 1: Absolute gate (-70 LUFS).
    double absSum = 0.0;
    std::size_t absCount = 0;
    for (const double p : blockPowers) {
        if (p > absPowerThreshold) {
            absSum += p;
            ++absCount;
        }
    }
    if (absCount == 0) {
        return out;
    }

    const double ungatedMean = absSum / static_cast<double>(absCount);
    const double relGateLufs = kLufsOffset + 10.0 * std::log10(ungatedMean) + kRelativeGateOffsetLu;
    const double relPowerThreshold = std::pow(10.0, (relGateLufs - kLufsOffset) / 10.0);

    // Step 2: Relative gate (-10 LU below ungated mean).
    double relSum = 0.0;
    std::size_t relCount = 0;
    for (const double p : blockPowers) {
        if (p > absPowerThreshold && p > relPowerThreshold) {
            relSum += p;
            ++relCount;
        }
    }
    if (relCount == 0) {
        return out;
    }

    const double gatedMean = relSum / static_cast<double>(relCount);
    out.integratedLufs = kLufsOffset + 10.0 * std::log10(gatedMean);
    out.replayGainDb = std::clamp(kReplayGainTargetLufs - out.integratedLufs, -24.0, 24.0);
    out.valid = true;
    return out;
}

LoudnessResult LoudnessAnalyzer::finish() const {
    LoudnessResult out;
    out.samplePeak = m_samplePeak;
    if (m_totalFrames == 0) {
        return out;
    }

    // Fallback for very short audio clips (< 400 ms) that never formed a full gating block.
    if (m_blockPowers.empty()) {
        const double absPowerThreshold = std::pow(10.0, (kAbsoluteGateLufs - kLufsOffset) / 10.0);
        const double meanPower = m_totalEnergy / static_cast<double>(m_totalFrames);
        if (meanPower <= absPowerThreshold) {
            return out;
        }
        out.integratedLufs = kLufsOffset + 10.0 * std::log10(meanPower);
        out.replayGainDb = std::clamp(kReplayGainTargetLufs - out.integratedLufs, -24.0, 24.0);
        out.valid = true;
        return out;
    }

    return finishFromBlocks(m_blockPowers, m_samplePeak);
}

Result<DetailedLoudnessResult> LoudnessAnalyzer::analyzeFileDetailed(const std::filesystem::path& path,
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

    LoudnessAnalyzer analyzer(fmt.sampleRate, fmt.channels);
    constexpr std::size_t kChunkFrames = 16384;
    std::vector<double> buf(kChunkFrames * static_cast<std::size_t>(fmt.channels));
    while (true) {
        if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) {
            return makeError(ErrorCode::Cancelled, "loudness analysis cancelled");
        }
        auto frames = decoder.read(buf);
        if (!frames) {
            return tl::unexpected(frames.error());
        }
        if (*frames == 0) {
            break;
        }
        analyzer.process(buf, *frames);
    }
    DetailedLoudnessResult detailed;
    detailed.track = analyzer.finish();
    detailed.gatingBlocks = analyzer.gatingBlocks();
    return detailed;
}

Result<LoudnessResult> LoudnessAnalyzer::analyzeFile(const std::filesystem::path& path,
                                                     const std::atomic_bool* cancel) {
    auto detailed = analyzeFileDetailed(path, cancel);
    if (!detailed) {
        return tl::unexpected(detailed.error());
    }
    return detailed->track;
}

Result<AlbumLoudnessResult> LoudnessAnalyzer::analyzeAlbum(const std::vector<std::filesystem::path>& paths,
                                                           const std::atomic_bool* cancel) {
    if (paths.empty()) {
        return makeError(ErrorCode::InvalidArgument, "album path list is empty");
    }
    AlbumLoudnessResult out;
    out.tracks.reserve(paths.size());
    std::vector<double> allBlocks;
    double maxPeak = 0.0;

    for (const std::filesystem::path& path : paths) {
        if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) {
            return makeError(ErrorCode::Cancelled, "album loudness analysis cancelled");
        }
        auto detailed = analyzeFileDetailed(path, cancel);
        if (!detailed) {
            return tl::unexpected(detailed.error());
        }
        out.tracks.push_back(detailed->track);
        maxPeak = std::max(maxPeak, detailed->track.samplePeak);
        allBlocks.insert(allBlocks.end(), detailed->gatingBlocks.begin(), detailed->gatingBlocks.end());
    }

    if (!allBlocks.empty()) {
        out.album = finishFromBlocks(allBlocks, maxPeak);
    } else if (!out.tracks.empty() && out.tracks.front().valid) {
        out.album = out.tracks.front();
        out.album.samplePeak = maxPeak;
    }
    return out;
}

} // namespace opus::audio
