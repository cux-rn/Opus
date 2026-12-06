// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/WaveformExtractor.h"

#include "opus/audio/Decoder.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace opus::audio {

Result<std::vector<float>> extractWaveformPeaks(const std::filesystem::path& path, std::size_t bucketCount,
                                                double startSeconds, double endSeconds,
                                                const std::atomic_bool* cancel, std::string_view httpProxy) {
    if (bucketCount < 4 || bucketCount > 1024) {
        return makeError(ErrorCode::InvalidArgument, "bucketCount out of range");
    }
    const std::u8string u8 = path.u8string();
    const std::string_view utf8(reinterpret_cast<const char*>(u8.data()), u8.size());
    const bool isHttp = Decoder::isStreamUrl(utf8);

    auto opened = isHttp ? Decoder::openUrl(utf8, httpProxy) : Decoder::open(path);
    if (!opened) {
        return tl::unexpected(opened.error());
    }
    Decoder& decoder = **opened;
    if (isHttp && (decoder.isLiveStream() || decoder.durationFrames() <= 0)) {
        return makeError(ErrorCode::Unsupported, "live streams do not have a fixed waveform");
    }
    const SourceFormat& fmt = decoder.format();
    if (fmt.sampleRate <= 0 || fmt.sampleRate > 768000 || fmt.channels <= 0 || fmt.channels > 32) {
        return makeError(ErrorCode::Corrupt, "invalid audio stream format");
    }
    if (isHttp && decoder.durationFrames() > static_cast<std::int64_t>(fmt.sampleRate) * 20 * 60) {
        return makeError(ErrorCode::Unsupported, "remote stream too long for background waveform decode");
    }

    const std::int64_t startFrame =
        startSeconds > 0.0 ? static_cast<std::int64_t>(std::llround(startSeconds * fmt.sampleRate)) : 0;
    std::int64_t totalFrames = decoder.durationFrames();
    if (endSeconds > startSeconds) {
        const auto endFrame = static_cast<std::int64_t>(std::llround(endSeconds * fmt.sampleRate));
        totalFrames = std::max<std::int64_t>(1, endFrame - startFrame);
    } else if (totalFrames > startFrame) {
        totalFrames -= startFrame;
    } else {
        totalFrames = 0;
    }

    if (startFrame > 0) {
        if (auto seeked = decoder.seek(startFrame); !seeked) {
            return tl::unexpected(seeked.error());
        }
    }

    // Collect fine-grained block peaks first so files with inaccurate container durations still
    // map accurately across all `bucketCount` output bars.
    constexpr std::size_t kChunkFrames = 4096;
    const auto channels = static_cast<std::size_t>(fmt.channels);
    std::vector<double> buf(kChunkFrames * channels);

    // Target ~1024 fine blocks when duration is known; otherwise grow dynamically per chunk.
    const std::int64_t framesPerFine = totalFrames > 0 ? std::max<std::int64_t>(256, totalFrames / 1024)
                                                       : static_cast<std::int64_t>(kChunkFrames);
    std::vector<float> finePeaks;
    finePeaks.reserve(1040);

    std::int64_t framesProcessed = 0;
    std::int64_t fineCount = 0;
    float fineMax = 0.0f;
    const bool hasEndLimit = endSeconds > startSeconds;

    const std::int64_t maxSafeFrames = static_cast<std::int64_t>(fmt.sampleRate) * 4 * 3600;
    while (framesProcessed < maxSafeFrames) {
        if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) {
            return makeError(ErrorCode::Cancelled, "waveform extraction cancelled");
        }
        auto n = decoder.read(buf);
        if (!n) {
            return tl::unexpected(n.error());
        }
        if (*n == 0) {
            break;
        }
        std::size_t takeFrames = *n;
        if (hasEndLimit && framesProcessed + static_cast<std::int64_t>(takeFrames) > totalFrames) {
            takeFrames = static_cast<std::size_t>(std::max<std::int64_t>(0, totalFrames - framesProcessed));
        }

        for (std::size_t f = 0; f < takeFrames; ++f) {
            float samplePeak = 0.0f;
            for (std::size_t c = 0; c < channels; ++c) {
                const double raw = buf[f * channels + c];
                const float v = std::isfinite(raw) ? static_cast<float>(std::min(4.0, std::abs(raw))) : 0.0f;
                if (v > samplePeak) {
                    samplePeak = v;
                }
            }
            if (samplePeak > fineMax) {
                fineMax = samplePeak;
            }
            ++fineCount;
            if (fineCount >= framesPerFine) {
                finePeaks.push_back(fineMax);
                fineMax = 0.0f;
                fineCount = 0;
            }
        }
        framesProcessed += static_cast<std::int64_t>(takeFrames);
        if (hasEndLimit && framesProcessed >= totalFrames) {
            break;
        }
    }
    if (fineCount > 0) {
        finePeaks.push_back(fineMax);
    }
    if (finePeaks.empty()) {
        return std::vector<float>(bucketCount, 0.0f);
    }

    // Resample fine peaks into `bucketCount` bars by taking the max peak per bucket.
    std::vector<float> out(bucketCount, 0.0f);
    float globalMax = 0.0f;
    const std::size_t fineN = finePeaks.size();
    for (std::size_t b = 0; b < bucketCount; ++b) {
        const std::size_t i0 = (b * fineN) / bucketCount;
        const std::size_t i1 = std::max(i0 + 1, ((b + 1) * fineN) / bucketCount);
        float p = 0.0f;
        for (std::size_t i = i0; i < std::min(i1, fineN); ++i) {
            if (finePeaks[i] > p) {
                p = finePeaks[i];
            }
        }
        out[b] = p;
        if (p > globalMax) {
            globalMax = p;
        }
    }

    if (globalMax > 1e-5f) {
        const float inv = 1.0f / globalMax;
        for (float& v : out) {
            const float norm = std::clamp(v * inv, 0.0f, 1.0f);
            // Gentle perceptual curve keeps quiet intros legible without squashing loudness drops.
            v = std::pow(norm, 0.72f);
        }
    }
    return out;
}

} // namespace opus::audio
