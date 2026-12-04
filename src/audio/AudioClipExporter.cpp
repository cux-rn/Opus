// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/AudioClipExporter.h"

#include "opus/audio/Decoder.h"
#include "opus/audio/Limiter.h"
#include "opus/audio/Resampler.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <memory>
#include <system_error>
#include <vector>

namespace opus::audio {
namespace {

void putU16(std::ofstream& out, std::uint16_t v) {
    const char bytes[2] = {static_cast<char>(v & 0xFFu), static_cast<char>((v >> 8) & 0xFFu)};
    out.write(bytes, 2);
}

void putU32(std::ofstream& out, std::uint32_t v) {
    const char bytes[4] = {static_cast<char>(v & 0xFFu), static_cast<char>((v >> 8) & 0xFFu),
                           static_cast<char>((v >> 16) & 0xFFu), static_cast<char>((v >> 24) & 0xFFu)};
    out.write(bytes, 4);
}

void writeWavHeader(std::ofstream& out, int sampleRate, int channels, std::uint32_t dataBytes) {
    const auto ch = static_cast<std::uint16_t>(channels);
    const auto sr = static_cast<std::uint32_t>(sampleRate);
    const auto blockAlign = static_cast<std::uint16_t>(ch * 3u);
    const std::uint32_t byteRate = sr * blockAlign;
    out.write("RIFF", 4);
    putU32(out, 36u + dataBytes);
    out.write("WAVE", 4);
    out.write("fmt ", 4);
    putU32(out, 16u);
    putU16(out, 1u); // PCM
    putU16(out, ch);
    putU32(out, sr);
    putU32(out, byteRate);
    putU16(out, blockAlign);
    putU16(out, 24u);
    out.write("data", 4);
    putU32(out, dataBytes);
}

void appendS24(std::vector<char>& dst, std::span<const double> samples) {
    dst.clear();
    dst.reserve(samples.size() * 3u);
    for (double s : samples) {
        const double clamped = std::clamp(s, -1.0, 1.0);
        const auto q = static_cast<std::int32_t>(std::llround(clamped * 8388607.0));
        const auto u = static_cast<std::uint32_t>(q);
        dst.push_back(static_cast<char>(u & 0xFFu));
        dst.push_back(static_cast<char>((u >> 8) & 0xFFu));
        dst.push_back(static_cast<char>((u >> 16) & 0xFFu));
    }
}

} // namespace

Result<ClipExportResult> exportProcessedWav(const ClipExportOptions& options, std::atomic_bool* cancel) {
    if (options.sourcePath.empty() || options.outputPath.empty()) {
        return tl::unexpected(Error{ErrorCode::InvalidArgument, "Source and output paths are required."});
    }
    std::error_code eqEc;
    if (std::filesystem::exists(options.outputPath, eqEc) &&
        std::filesystem::equivalent(options.sourcePath, options.outputPath, eqEc)) {
        return tl::unexpected(Error{ErrorCode::InvalidArgument,
                                    "Output path must differ from source file (source is read-only)."});
    }

    auto decRes = Decoder::open(options.sourcePath);
    if (!decRes) {
        return tl::unexpected(decRes.error());
    }
    std::unique_ptr<Decoder> decoder = std::move(*decRes);
    const SourceFormat fmt = decoder->format();
    if (fmt.sampleRate <= 0 || fmt.channels <= 0) {
        return tl::unexpected(Error{ErrorCode::InvalidArgument, "Unsupported source audio format."});
    }

    const int sr = fmt.sampleRate;
    const int ch = fmt.channels;
    const auto chSz = static_cast<std::size_t>(ch);

    const std::int64_t startFrame =
        options.startSeconds > 0.0 ? static_cast<std::int64_t>(std::llround(options.startSeconds * sr)) : 0;
    const std::int64_t endFrame = options.endSeconds > options.startSeconds
                                      ? static_cast<std::int64_t>(std::llround(options.endSeconds * sr))
                                      : -1;
    if (startFrame > 0) {
        if (auto seekRes = decoder->seek(startFrame); !seekRes) {
            return tl::unexpected(seekRes.error());
        }
    }

    const double speed = std::clamp(options.speed, 0.25, 4.0);
    const double pitch = std::clamp(options.pitchSemitones, -12.0, 12.0);
    const bool speedActive = std::abs(speed - 1.0) > 1e-4 || std::abs(pitch) > 1e-4;
    const bool useStretcher = speedActive && (options.preservePitch || std::abs(pitch) > 1e-4);
    const bool useResampler = speedActive && !useStretcher;
    const bool eqActive = options.eq.isActive();
    const bool spatialActive = options.spatial.isActive();
    const bool anyDsp = speedActive || eqActive || spatialActive;

    std::unique_ptr<Resampler> resampler;
    std::unique_ptr<TimeStretcher> stretcher;
    std::unique_ptr<ParametricEq> eq;
    std::unique_ptr<Crossfeed> spatial;
    std::unique_ptr<Limiter> limiter;

    if (useResampler) {
        resampler = std::make_unique<Resampler>(ch, speed);
    } else if (useStretcher) {
        stretcher = std::make_unique<TimeStretcher>(sr, ch, options.stretchAlgorithm, speed, pitch);
    }
    if (eqActive) {
        eq = std::make_unique<ParametricEq>(sr, ch);
        eq->setSettings(options.eq);
    }
    if (spatialActive) {
        spatial = std::make_unique<Crossfeed>(sr, ch);
        spatial->setSettings(options.spatial);
    }
    if (anyDsp) {
        limiter = std::make_unique<Limiter>(sr, ch);
    }

    if (options.outputPath.has_parent_path()) {
        std::error_code dirEc;
        std::filesystem::create_directories(options.outputPath.parent_path(), dirEc);
    }
    std::filesystem::path tmpPath = options.outputPath;
    tmpPath += ".opus.tmp";

    std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
    if (!out) {
        return tl::unexpected(Error{ErrorCode::IoError, "Could not create output WAV file."});
    }
    writeWavHeader(out, sr, ch, 0u);

    constexpr std::size_t kChunkFrames = 4096;
    std::vector<double> decodeBuf(kChunkFrames * chSz);
    std::vector<double> procBuf;
    std::vector<char> pcmBytes;
    std::uint64_t totalOutFrames = 0;
    std::uint64_t limiterDropFrames = limiter ? static_cast<std::uint64_t>(limiter->latencyFrames()) : 0;

    auto writeProcessed = [&](std::span<double> samples) -> bool {
        if (samples.empty()) {
            return true;
        }
        if (eq) {
            eq->process(samples);
        }
        if (spatial) {
            spatial->process(samples);
        }
        if (limiter) {
            limiter->process(samples);
        }
        std::size_t frameCount = samples.size() / chSz;
        std::size_t offsetFrames = 0;
        if (limiterDropFrames > 0) {
            const std::uint64_t drop = std::min<std::uint64_t>(limiterDropFrames, frameCount);
            offsetFrames = static_cast<std::size_t>(drop);
            limiterDropFrames -= drop;
            frameCount -= offsetFrames;
        }
        if (frameCount == 0) {
            return true;
        }
        const auto slice = samples.subspan(offsetFrames * chSz, frameCount * chSz);
        appendS24(pcmBytes, slice);
        // Standard 32-bit RIFF WAV max payload is ~4 GiB.
        const std::uint64_t nextBytes = (totalOutFrames + frameCount) * chSz * 3u;
        if (nextBytes > static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max() - 64u)) {
            return false;
        }
        out.write(pcmBytes.data(), static_cast<std::streamsize>(pcmBytes.size()));
        if (!out) {
            return false;
        }
        totalOutFrames += frameCount;
        return true;
    };

    std::int64_t posFrame = startFrame;
    bool cancelled = false;
    while (true) {
        if (cancel && cancel->load(std::memory_order_relaxed)) {
            cancelled = true;
            break;
        }
        std::size_t wantFrames = kChunkFrames;
        if (endFrame > 0) {
            if (posFrame >= endFrame) {
                break;
            }
            wantFrames = std::min<std::size_t>(wantFrames, static_cast<std::size_t>(endFrame - posFrame));
        }
        auto readRes = decoder->read(std::span<double>(decodeBuf.data(), wantFrames * chSz));
        if (!readRes) {
            out.close();
            std::error_code rmEc;
            std::filesystem::remove(tmpPath, rmEc);
            return tl::unexpected(readRes.error());
        }
        const std::size_t got = *readRes;
        if (got == 0) {
            break;
        }
        posFrame += static_cast<std::int64_t>(got);

        std::span<double> chunk(decodeBuf.data(), got * chSz);
        if (resampler) {
            procBuf.clear();
            resampler->process(chunk, procBuf);
            if (!writeProcessed(procBuf)) {
                break;
            }
        } else if (stretcher) {
            procBuf.clear();
            stretcher->process(chunk, procBuf);
            if (!writeProcessed(procBuf)) {
                break;
            }
        } else {
            if (!writeProcessed(chunk)) {
                break;
            }
        }
    }

    if (cancelled) {
        out.close();
        std::error_code rmEc;
        std::filesystem::remove(tmpPath, rmEc);
        return tl::unexpected(Error{ErrorCode::Unknown, "Export cancelled."});
    }

    // Flush DSP filter tails cleanly.
    if (resampler) {
        const auto tailFrames =
            static_cast<std::size_t>(std::max<std::int64_t>(0, std::llround(resampler->delayFrames()))) + 128;
        std::vector<double> zeros(tailFrames * chSz, 0.0);
        procBuf.clear();
        resampler->process(zeros, procBuf);
        (void)writeProcessed(procBuf);
    } else if (stretcher) {
        procBuf.clear();
        stretcher->flush(procBuf);
        (void)writeProcessed(procBuf);
    }
    if (limiter && limiter->latencyFrames() > 0) {
        std::vector<double> tail(static_cast<std::size_t>(limiter->latencyFrames()) * chSz, 0.0);
        (void)writeProcessed(tail);
    }

    const auto dataBytes = static_cast<std::uint32_t>(totalOutFrames * chSz * 3u);
    out.seekp(0, std::ios::beg);
    writeWavHeader(out, sr, ch, dataBytes);
    out.flush();
    const bool good = static_cast<bool>(out);
    out.close();
    if (!good) {
        std::error_code rmEc;
        std::filesystem::remove(tmpPath, rmEc);
        return tl::unexpected(Error{ErrorCode::IoError, "Failed while finalizing WAV output."});
    }

    std::error_code mvEc;
    std::filesystem::remove(options.outputPath, mvEc);
    mvEc.clear();
    std::filesystem::rename(tmpPath, options.outputPath, mvEc);
    if (mvEc) {
        std::error_code rmEc;
        std::filesystem::remove(tmpPath, rmEc);
        return tl::unexpected(Error{ErrorCode::IoError, "Failed to move rendered WAV to destination."});
    }

    return ClipExportResult{totalOutFrames, sr, ch,
                            static_cast<double>(totalOutFrames) / static_cast<double>(sr)};
}

} // namespace opus::audio
