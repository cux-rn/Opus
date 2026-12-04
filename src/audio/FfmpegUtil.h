// SPDX-License-Identifier: GPL-3.0-or-later
// Private helpers shared by the FFmpeg-based parts of opus_audio.
#pragma once

#include "opus/audio/ContainerPluginRegistry.h"
#include "opus/core/Result.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavformat/avio.h>
#include <libavutil/error.h>
#include <libavutil/mem.h>
}

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>

namespace opus::audio::ffmpeg {

inline bool isDsdCodec(AVCodecID id) noexcept {
    switch (id) {
    case AV_CODEC_ID_DSD_LSBF:
    case AV_CODEC_ID_DSD_MSBF:
    case AV_CODEC_ID_DSD_LSBF_PLANAR:
    case AV_CODEC_ID_DSD_MSBF_PLANAR:
        return true;
    default:
        return false;
    }
}

/// Human-friendly codec name; converts FFmpeg's internal DSD decoder ids ("dsd_lsbf_planar")
/// into standard DSD64/DSD128/DSD256/DSD512/DSD1024 labels based on FFmpeg's byte sample rate.
inline std::string formatCodecName(AVCodecID id, int sampleRate) {
    if (isDsdCodec(id)) {
        if (sampleRate > 0) {
            // FFmpeg reports DSD stream sample_rate as bit_rate_per_channel / 8 (e.g. 352800 Hz for DSD64).
            const std::int64_t bitRateHz = static_cast<std::int64_t>(sampleRate) * 8;
            const auto matchFamily = [&](std::int64_t baseHz) -> int {
                const double mult = static_cast<double>(bitRateHz) / static_cast<double>(baseHz);
                const int rounded = static_cast<int>(std::lround(mult));
                if (rounded >= 64 && (rounded & (rounded - 1)) == 0 &&
                    std::abs(mult - static_cast<double>(rounded)) < 0.01) {
                    return rounded;
                }
                return 0;
            };
            int mult = matchFamily(44100);
            if (mult == 0) {
                mult = matchFamily(48000);
            }
            if (mult > 0) {
                return "DSD" + std::to_string(mult);
            }
        }
        return "DSD";
    }
    const char* name = avcodec_get_name(id);
    return name != nullptr ? std::string(name) : std::string{};
}

inline std::string errorText(int code) {
    char buffer[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(code, buffer, sizeof(buffer));
    return buffer;
}

/// FFmpeg takes UTF-8 file names on every platform.
inline std::string pathToUtf8(const std::filesystem::path& path) {
    const std::u8string u8 = path.u8string();
    return {reinterpret_cast<const char*>(u8.data()), u8.size()};
}

struct FormatDeleter {
    void operator()(AVFormatContext* p) const { avformat_close_input(&p); }
};

/// Owns an opened `AVFormatContext` plus optional custom `AVIOContext` / `ContainerStream` in exact
/// tear-down order (close format context first, free AVIO buffer & context, then close stream).
struct OpenedInput {
    AVFormatContext* format = nullptr;
    AVIOContext* avio = nullptr;
    std::unique_ptr<ContainerStream> containerStream;

    OpenedInput() = default;
    ~OpenedInput() { reset(); }

    OpenedInput(const OpenedInput&) = delete;
    OpenedInput& operator=(const OpenedInput&) = delete;

    OpenedInput(OpenedInput&& other) noexcept
        : format(std::exchange(other.format, nullptr))
        , avio(std::exchange(other.avio, nullptr))
        , containerStream(std::move(other.containerStream)) {}

    OpenedInput& operator=(OpenedInput&& other) noexcept {
        if (this != &other) {
            reset();
            format = std::exchange(other.format, nullptr);
            avio = std::exchange(other.avio, nullptr);
            containerStream = std::move(other.containerStream);
        }
        return *this;
    }

    void reset() noexcept {
        if (format != nullptr) {
            avformat_close_input(&format);
        }
        if (avio != nullptr) {
            av_freep(&avio->buffer);
            avio_context_free(&avio);
        }
        containerStream.reset();
    }

    [[nodiscard]] AVFormatContext* get() const noexcept { return format; }
    [[nodiscard]] AVFormatContext* operator->() const noexcept { return format; }
    [[nodiscard]] explicit operator bool() const noexcept { return format != nullptr; }
    [[nodiscard]] const ContainerMetadata* containerMetadata() const noexcept {
        return (containerStream && containerStream->hasMetadata()) ? &containerStream->metadata() : nullptr;
    }
};

namespace detail {

inline int containerReadPacket(void* opaque, std::uint8_t* buf, int bufSize) {
    if (opaque == nullptr || buf == nullptr || bufSize <= 0) {
        return AVERROR(EINVAL);
    }
    auto* stream = static_cast<ContainerStream*>(opaque);
    const std::size_t got = stream->read(buf, static_cast<std::size_t>(bufSize));
    return got > 0 ? static_cast<int>(got) : AVERROR_EOF;
}

inline std::int64_t containerSeekPacket(void* opaque, std::int64_t offset, int whence) {
    if (opaque == nullptr) {
        return AVERROR(EINVAL);
    }
    auto* stream = static_cast<ContainerStream*>(opaque);
    if ((whence & AVSEEK_SIZE) != 0) {
        return stream->audioSize();
    }
    const std::int64_t pos = stream->seek(offset, whence & ~AVSEEK_FORCE);
    return pos >= 0 ? pos : AVERROR(EINVAL);
}

} // namespace detail

/// Opens a local audio file (routing extensions claimed by enabled native container plugins through
/// custom read-only `AVIOContext` streams) into an `OpenedInput`.
inline Result<OpenedInput> openLocalInput(const std::filesystem::path& path) {
    av_log_set_level(AV_LOG_ERROR);
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return makeError(ErrorCode::NotFound, "no such file: " + pathToUtf8(path));
    }

    auto& registry = ContainerPluginRegistry::instance();
    if (registry.hasExtensionForPath(path)) {
        auto streamRes = registry.openStream(path);
        if (!streamRes) {
            return tl::unexpected(streamRes.error());
        }
        constexpr int kAvioBufSize = 32768;
        auto* avioBuf = static_cast<std::uint8_t*>(av_malloc(kAvioBufSize));
        if (avioBuf == nullptr) {
            return makeError(ErrorCode::Unknown, "out of memory allocating container AVIO buffer");
        }
        AVIOContext* avio =
            avio_alloc_context(avioBuf, kAvioBufSize, /*write_flag=*/0, streamRes->get(),
                               &detail::containerReadPacket, nullptr, &detail::containerSeekPacket);
        if (avio == nullptr) {
            av_free(avioBuf);
            return makeError(ErrorCode::Unknown, "failed to allocate container AVIOContext");
        }
        AVFormatContext* fmt = avformat_alloc_context();
        if (fmt == nullptr) {
            av_freep(&avio->buffer);
            avio_context_free(&avio);
            return makeError(ErrorCode::Unknown, "failed to allocate AVFormatContext");
        }
        fmt->pb = avio;
        fmt->flags |= AVFMT_FLAG_CUSTOM_IO;

        const std::string hint = (*streamRes)->formatFilenameHint();
        const int rc = avformat_open_input(&fmt, hint.c_str(), nullptr, nullptr);
        if (rc < 0) {
            // On failure avformat_open_input already freed fmt, but leaves custom AVIOContext to us.
            av_freep(&avio->buffer);
            avio_context_free(&avio);
            return makeError(ErrorCode::Unsupported,
                             "cannot open container plugin audio stream: " + errorText(rc));
        }

        OpenedInput opened;
        opened.format = fmt;
        opened.avio = avio;
        opened.containerStream = std::move(*streamRes);
        return opened;
    }

    AVFormatContext* raw = nullptr;
    if (const int rc = avformat_open_input(&raw, pathToUtf8(path).c_str(), nullptr, nullptr); rc < 0) {
        return makeError(ErrorCode::Unsupported, "cannot open: " + errorText(rc));
    }
    OpenedInput opened;
    opened.format = raw;
    return opened;
}

} // namespace opus::audio::ffmpeg
