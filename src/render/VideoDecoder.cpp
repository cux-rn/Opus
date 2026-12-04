// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/render/VideoDecoder.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>

namespace opus::render {

namespace {

std::string toUtf8(const std::filesystem::path& path) {
    const std::u8string u8 = path.u8string();
    return {u8.begin(), u8.end()};
}

std::string avErrorString(int errnum) {
    char buf[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(errnum, buf, sizeof(buf));
    return buf;
}

int roundEven(int v) {
    return std::max(2, (v + 1) & ~1);
}

} // namespace

struct VideoDecoder::Impl {
    AVFormatContext* format = nullptr;
    AVCodecContext* codec = nullptr;
    SwsContext* sws = nullptr;
    AVPacket* packet = nullptr;
    AVFrame* frame = nullptr;
    AVFrame* latestFrame = nullptr;

    int streamIndex = -1;
    AVRational timeBase{1, 1000};
    int outWidth = 0;
    int outHeight = 0;
    double durationSec = 0.0;
    double lastDeliveredPts = -std::numeric_limits<double>::infinity();
    bool hasPendingFrame = false;
    double pendingPts = -std::numeric_limits<double>::infinity();
    bool eof = false;

    void reset() {
        if (latestFrame != nullptr) {
            av_frame_free(&latestFrame);
        }
        if (frame != nullptr) {
            av_frame_free(&frame);
        }
        if (packet != nullptr) {
            av_packet_free(&packet);
        }
        if (sws != nullptr) {
            sws_freeContext(sws);
            sws = nullptr;
        }
        if (codec != nullptr) {
            avcodec_free_context(&codec);
        }
        if (format != nullptr) {
            avformat_close_input(&format);
        }
        streamIndex = -1;
        outWidth = 0;
        outHeight = 0;
        durationSec = 0.0;
        lastDeliveredPts = -std::numeric_limits<double>::infinity();
        hasPendingFrame = false;
        pendingPts = -std::numeric_limits<double>::infinity();
        eof = false;
    }

    ~Impl() { reset(); }

    double framePtsSeconds(const AVFrame* f) const {
        const std::int64_t ts =
            f->best_effort_timestamp != AV_NOPTS_VALUE ? f->best_effort_timestamp : f->pts;
        if (ts == AV_NOPTS_VALUE) {
            return std::isfinite(lastDeliveredPts) ? (lastDeliveredPts + 1.0 / 30.0) : 0.0;
        }
        return static_cast<double>(ts) * av_q2d(timeBase);
    }

    bool readNextDecodedFrame(double& outPts) {
        while (true) {
            const int recv = avcodec_receive_frame(codec, frame);
            if (recv == 0) {
                outPts = framePtsSeconds(frame);
                return true;
            }
            if (recv == AVERROR_EOF) {
                eof = true;
                return false;
            }
            if (recv != AVERROR(EAGAIN)) {
                eof = true;
                return false;
            }

            // Need more packets from the demuxer.
            bool sent = false;
            while (!sent) {
                const int read = av_read_frame(format, packet);
                if (read < 0) {
                    avcodec_send_packet(codec, nullptr); // flush decoder
                    sent = true;
                    break;
                }
                if (packet->stream_index == streamIndex) {
                    const int send = avcodec_send_packet(codec, packet);
                    av_packet_unref(packet);
                    if (send < 0 && send != AVERROR(EAGAIN)) {
                        eof = true;
                        return false;
                    }
                    sent = true;
                } else {
                    av_packet_unref(packet);
                }
            }
        }
    }

    bool convertToRgba(const AVFrame* src, double pts, VideoFrame& outFrame) {
        if (src == nullptr || src->width <= 0 || src->height <= 0) {
            return false;
        }
        const auto srcFmt = static_cast<AVPixelFormat>(src->format);
        sws = sws_getCachedContext(sws, src->width, src->height, srcFmt, outWidth, outHeight, AV_PIX_FMT_RGBA,
                                   SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (sws == nullptr) {
            return false;
        }
        const std::size_t bytes =
            static_cast<std::size_t>(outWidth) * static_cast<std::size_t>(outHeight) * 4u;
        outFrame.rgba.resize(bytes);
        outFrame.width = outWidth;
        outFrame.height = outHeight;
        outFrame.ptsSeconds = pts;

        std::uint8_t* dstData[4] = {outFrame.rgba.data(), nullptr, nullptr, nullptr};
        int dstLinesize[4] = {outWidth * 4, 0, 0, 0};
        sws_scale(sws, src->data, src->linesize, 0, src->height, dstData, dstLinesize);
        lastDeliveredPts = pts;
        return true;
    }
};

VideoDecoder::VideoDecoder()
    : m_impl(std::make_unique<Impl>()) {}

VideoDecoder::~VideoDecoder() = default;
VideoDecoder::VideoDecoder(VideoDecoder&&) noexcept = default;
VideoDecoder& VideoDecoder::operator=(VideoDecoder&&) noexcept = default;

Result<void> VideoDecoder::open(const std::filesystem::path& path, int maxWidth, int maxHeight) {
    close();
    if (path.empty()) {
        return makeError(ErrorCode::InvalidArgument, "video path is empty");
    }

    const std::string utf8 = toUtf8(path);
    int err = avformat_open_input(&m_impl->format, utf8.c_str(), nullptr, nullptr);
    if (err < 0) {
        m_impl->reset();
        return makeError(ErrorCode::IoError, "avformat_open_input failed: " + avErrorString(err));
    }

    err = avformat_find_stream_info(m_impl->format, nullptr);
    if (err < 0) {
        m_impl->reset();
        return makeError(ErrorCode::Corrupt, "avformat_find_stream_info failed: " + avErrorString(err));
    }

    const AVCodec* decoder = nullptr;
    const int idx = av_find_best_stream(m_impl->format, AVMEDIA_TYPE_VIDEO, -1, -1, &decoder, 0);
    if (idx < 0 || decoder == nullptr) {
        m_impl->reset();
        return makeError(ErrorCode::Unsupported, "no decodable video stream found");
    }

    AVStream* stream = m_impl->format->streams[idx];
    m_impl->codec = avcodec_alloc_context3(decoder);
    if (m_impl->codec == nullptr) {
        m_impl->reset();
        return makeError(ErrorCode::Unknown, "avcodec_alloc_context3 failed");
    }

    err = avcodec_parameters_to_context(m_impl->codec, stream->codecpar);
    if (err < 0) {
        m_impl->reset();
        return makeError(ErrorCode::Corrupt, "avcodec_parameters_to_context failed: " + avErrorString(err));
    }

    m_impl->codec->thread_count = 2;
    err = avcodec_open2(m_impl->codec, decoder, nullptr);
    if (err < 0) {
        m_impl->reset();
        return makeError(ErrorCode::Unsupported, "avcodec_open2 failed: " + avErrorString(err));
    }

    const int srcW = m_impl->codec->width;
    const int srcH = m_impl->codec->height;
    if (srcW <= 0 || srcH <= 0) {
        m_impl->reset();
        return makeError(ErrorCode::Corrupt, "video has invalid dimensions");
    }

    const double scaleW = maxWidth > 0 ? static_cast<double>(maxWidth) / static_cast<double>(srcW) : 1.0;
    const double scaleH = maxHeight > 0 ? static_cast<double>(maxHeight) / static_cast<double>(srcH) : 1.0;
    const double scale = std::min({1.0, scaleW, scaleH});
    m_impl->outWidth = roundEven(static_cast<int>(std::llround(static_cast<double>(srcW) * scale)));
    m_impl->outHeight = roundEven(static_cast<int>(std::llround(static_cast<double>(srcH) * scale)));

    m_impl->streamIndex = idx;
    m_impl->timeBase = stream->time_base;
    if (stream->duration != AV_NOPTS_VALUE && stream->duration > 0) {
        m_impl->durationSec = static_cast<double>(stream->duration) * av_q2d(stream->time_base);
    } else if (m_impl->format->duration != AV_NOPTS_VALUE && m_impl->format->duration > 0) {
        m_impl->durationSec =
            static_cast<double>(m_impl->format->duration) / static_cast<double>(AV_TIME_BASE);
    }

    m_impl->packet = av_packet_alloc();
    m_impl->frame = av_frame_alloc();
    m_impl->latestFrame = av_frame_alloc();
    if (m_impl->packet == nullptr || m_impl->frame == nullptr || m_impl->latestFrame == nullptr) {
        m_impl->reset();
        return makeError(ErrorCode::Unknown, "failed to allocate FFmpeg frame/packet");
    }

    return {};
}

void VideoDecoder::close() {
    if (m_impl) {
        m_impl->reset();
    }
}

bool VideoDecoder::isOpen() const {
    return m_impl && m_impl->codec != nullptr;
}

int VideoDecoder::width() const {
    return m_impl ? m_impl->outWidth : 0;
}

int VideoDecoder::height() const {
    return m_impl ? m_impl->outHeight : 0;
}

double VideoDecoder::durationSeconds() const {
    return m_impl ? m_impl->durationSec : 0.0;
}

bool VideoDecoder::decodeAt(double targetSeconds, VideoFrame& outFrame) {
    if (!isOpen() || targetSeconds < 0.0) {
        return false;
    }

    const bool seekBack =
        std::isfinite(m_impl->lastDeliveredPts) && targetSeconds < m_impl->lastDeliveredPts - 0.08;
    const bool seekFarForward =
        std::isfinite(m_impl->lastDeliveredPts) && targetSeconds > m_impl->lastDeliveredPts + 1.8;
    const bool initialJump = !std::isfinite(m_impl->lastDeliveredPts) && targetSeconds > 0.5;

    if (seekBack || seekFarForward || initialJump) {
        const auto targetTs =
            static_cast<std::int64_t>(std::llround(targetSeconds / av_q2d(m_impl->timeBase)));
        av_seek_frame(m_impl->format, m_impl->streamIndex, std::max<std::int64_t>(0, targetTs),
                      AVSEEK_FLAG_BACKWARD);
        avcodec_flush_buffers(m_impl->codec);
        m_impl->lastDeliveredPts = -std::numeric_limits<double>::infinity();
        m_impl->hasPendingFrame = false;
        m_impl->pendingPts = -std::numeric_limits<double>::infinity();
        m_impl->eof = false;
    }

    if (m_impl->eof && !m_impl->hasPendingFrame) {
        return false;
    }

    // If a previously peeked frame is already right at or ahead of targetSeconds, hold or emit it.
    if (m_impl->hasPendingFrame) {
        if (m_impl->pendingPts > targetSeconds + 0.025) {
            return false; // Still waiting for this future frame's timestamp.
        }
        // Pending frame is now due! Continue scanning in case we jumped past it, keeping it as candidate.
    } else if (std::isfinite(m_impl->lastDeliveredPts) && targetSeconds < m_impl->lastDeliveredPts + 0.014) {
        return false; // Already showing the right frame for this tick.
    }

    bool haveCandidate = false;
    double candidatePts = -std::numeric_limits<double>::infinity();
    if (m_impl->hasPendingFrame && m_impl->pendingPts <= targetSeconds + 0.025) {
        haveCandidate = true;
        candidatePts = m_impl->pendingPts;
        m_impl->hasPendingFrame = false;
    }

    // Decode forward until we reach or pass `targetSeconds`. Only the final winning frame runs sws_scale.
    // 400 frames handles standard 250-300 frame H.264/HEVC GOPs in a single catch-up pass without looping.
    constexpr int kMaxCatchupFrames = 400;
    for (int i = 0; i < kMaxCatchupFrames && !m_impl->eof; ++i) {
        double pts = 0.0;
        if (!m_impl->readNextDecodedFrame(pts)) {
            break;
        }
        if (pts <= targetSeconds + 0.025) {
            av_frame_unref(m_impl->latestFrame);
            av_frame_move_ref(m_impl->latestFrame, m_impl->frame);
            haveCandidate = true;
            candidatePts = pts;
            // If this frame is already within one frame of target, emit immediately.
            if (pts >= targetSeconds - 0.018) {
                break;
            }
        } else {
            // Decoded a frame in the future: if we haven't delivered anything yet, show it now;
            // otherwise stash it as pending and emit our candidate (if any).
            if (!haveCandidate && !std::isfinite(m_impl->lastDeliveredPts)) {
                av_frame_unref(m_impl->latestFrame);
                av_frame_move_ref(m_impl->latestFrame, m_impl->frame);
                haveCandidate = true;
                candidatePts = pts;
                break;
            }
            // Emit candidate first if we have one; stash future frame in `latestFrame` after converting
            // candidate.
            if (haveCandidate) {
                const bool ok = m_impl->convertToRgba(m_impl->latestFrame, candidatePts, outFrame);
                av_frame_unref(m_impl->latestFrame);
                av_frame_move_ref(m_impl->latestFrame, m_impl->frame);
                m_impl->hasPendingFrame = true;
                m_impl->pendingPts = pts;
                return ok;
            }
            av_frame_unref(m_impl->latestFrame);
            av_frame_move_ref(m_impl->latestFrame, m_impl->frame);
            m_impl->hasPendingFrame = true;
            m_impl->pendingPts = pts;
            return false;
        }
    }

    if (haveCandidate) {
        return m_impl->convertToRgba(m_impl->latestFrame, candidatePts, outFrame);
    }
    return false;
}

} // namespace opus::render
