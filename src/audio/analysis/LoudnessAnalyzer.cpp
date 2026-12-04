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
    for (std::size_t f = 0; f < frameCount; ++f) {
        const double* frame = interleaved.data() + f * stride;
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

Result<LoudnessResult> LoudnessAnalyzer::analyzeFile(const std::filesystem::path& path,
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
    constexpr std::size_t kChunkFrames = 4096;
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
    return analyzer.finish();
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
        constexpr std::size_t kChunkFrames = 4096;
        std::vector<double> buf(kChunkFrames * static_cast<std::size_t>(fmt.channels));
        while (true) {
            if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) {
                return makeError(ErrorCode::Cancelled, "album loudness analysis cancelled");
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
        const LoudnessResult tr = analyzer.finish();
        out.tracks.push_back(tr);
        maxPeak = std::max(maxPeak, analyzer.samplePeak());
        const auto& blocks = analyzer.gatingBlocks();
        allBlocks.insert(allBlocks.end(), blocks.begin(), blocks.end());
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
