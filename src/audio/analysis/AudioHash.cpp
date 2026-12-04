// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/AudioHash.h"

#include "../FfmpegUtil.h"

extern "C" {
#include <libavcodec/packet.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/sha.h>
}

#include <array>
#include <cstdint>
#include <memory>

namespace opus::audio {

namespace {

struct PacketDeleter {
    void operator()(AVPacket* p) const { av_packet_free(&p); }
};

struct ShaDeleter {
    void operator()(AVSHA* p) const { av_free(p); }
};

void hashLe32(AVSHA* sha, std::uint32_t value) {
    const std::array<std::uint8_t, 4> bytes = {
        static_cast<std::uint8_t>(value & 0xFFu),
        static_cast<std::uint8_t>((value >> 8) & 0xFFu),
        static_cast<std::uint8_t>((value >> 16) & 0xFFu),
        static_cast<std::uint8_t>((value >> 24) & 0xFFu),
    };
    av_sha_update(sha, bytes.data(), bytes.size());
}

} // namespace

Result<std::string> computeAudioHash(const std::filesystem::path& path, double startSeconds,
                                     double endSeconds, const std::atomic_bool* cancel) {
    auto opened = ffmpeg::openLocalInput(path);
    if (!opened) {
        return tl::unexpected(opened.error());
    }
    ffmpeg::OpenedInput format = std::move(*opened);

    if (const int err = avformat_find_stream_info(format.get(), nullptr); err < 0) {
        return makeError(ErrorCode::Corrupt, "avformat_find_stream_info failed: " + ffmpeg::errorText(err));
    }

    const int streamIndex = av_find_best_stream(format.get(), AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (streamIndex < 0) {
        return makeError(ErrorCode::Unsupported, "No audio stream found");
    }

    const AVStream* stream = format->streams[streamIndex];
    const AVCodecParameters* codecpar = stream->codecpar;
    if (codecpar == nullptr) {
        return makeError(ErrorCode::Corrupt, "Missing audio codec parameters");
    }

    std::unique_ptr<AVSHA, ShaDeleter> sha(av_sha_alloc());
    if (!sha || av_sha_init(sha.get(), 256) < 0) {
        return makeError(ErrorCode::Unknown, "av_sha_init failed");
    }

    // Bind codec identity so incompatible compressed payloads never collide.
    hashLe32(sha.get(), static_cast<std::uint32_t>(codecpar->codec_id));
    hashLe32(sha.get(), static_cast<std::uint32_t>(codecpar->sample_rate));
    hashLe32(sha.get(), static_cast<std::uint32_t>(codecpar->ch_layout.nb_channels));

    const bool rangeFilter = startSeconds > 0.0 || endSeconds >= 0.0;
    const double tb = stream->time_base.den > 0 ? av_q2d(stream->time_base) : 0.0;

    if (startSeconds > 0.0 && tb > 0.0) {
        const auto targetTs = static_cast<std::int64_t>(startSeconds / tb);
        (void)av_seek_frame(format.get(), streamIndex, targetTs, AVSEEK_FLAG_BACKWARD);
    }

    std::unique_ptr<AVPacket, PacketDeleter> packet(av_packet_alloc());
    if (!packet) {
        return makeError(ErrorCode::Unknown, "av_packet_alloc failed");
    }

    std::uint64_t hashedBytes = 0;
    while (true) {
        if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) {
            return makeError(ErrorCode::Cancelled, "AudioHash cancelled");
        }
        const int rd = av_read_frame(format.get(), packet.get());
        if (rd == AVERROR_EOF) {
            break;
        }
        if (rd < 0) {
            av_packet_unref(packet.get());
            break;
        }

        if (packet->stream_index == streamIndex && packet->data != nullptr && packet->size > 0) {
            bool include = true;
            if (rangeFilter && tb > 0.0) {
                const std::int64_t ts = packet->pts != AV_NOPTS_VALUE ? packet->pts : packet->dts;
                if (ts != AV_NOPTS_VALUE) {
                    const double pktStart = static_cast<double>(ts) * tb;
                    const double pktDur =
                        packet->duration > 0 ? static_cast<double>(packet->duration) * tb : 0.0;
                    const double pktEnd = pktStart + pktDur;
                    if (endSeconds >= 0.0 && pktStart >= endSeconds) {
                        av_packet_unref(packet.get());
                        break;
                    }
                    if (startSeconds > 0.0 && pktEnd < startSeconds) {
                        include = false;
                    }
                }
            }
            if (include) {
                av_sha_update(sha.get(), packet->data, static_cast<std::size_t>(packet->size));
                hashedBytes += static_cast<std::uint64_t>(packet->size);
            }
        }
        av_packet_unref(packet.get());
    }

    if (hashedBytes == 0) {
        return makeError(ErrorCode::Corrupt, "Audio stream produced zero payload bytes");
    }

    std::array<std::uint8_t, 32> digest{};
    av_sha_final(sha.get(), digest.data());

    // Emit the first 128 bits (16 bytes) as 32 lowercase hex characters.
    static constexpr char kHex[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(32);
    for (std::size_t i = 0; i < 16; ++i) {
        hex.push_back(kHex[(digest[i] >> 4) & 0x0Fu]);
        hex.push_back(kHex[digest[i] & 0x0Fu]);
    }
    return hex;
}

} // namespace opus::audio
