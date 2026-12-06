// SPDX-License-Identifier: GPL-3.0-or-later
#include "FfmpegUtil.h"
#include "opus/audio/Decoder.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <vector>

namespace opus::audio {

namespace {

using ffmpeg::FormatDeleter;
using ffmpeg::pathToUtf8;

std::string ffmpegError(int code) {
    return ffmpeg::errorText(code);
}

struct CodecDeleter {
    void operator()(AVCodecContext* p) const { avcodec_free_context(&p); }
};
struct SwrDeleter {
    void operator()(SwrContext* p) const { swr_free(&p); }
};
struct PacketDeleter {
    void operator()(AVPacket* p) const { av_packet_free(&p); }
};
struct FrameDeleter {
    void operator()(AVFrame* p) const { av_frame_free(&p); }
};

std::string toLowerAscii(std::string_view s) {
    std::string out(s);
    for (char& ch : out) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch + 32);
        }
    }
    return out;
}

std::string sanitizeHeaderPart(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const char ch : s) {
        if (ch != '\r' && ch != '\n' && ch != '\0') {
            out.push_back(ch);
        }
    }
    return out;
}

std::string extractUrlHostLower(std::string_view url) {
    const std::size_t schemeEnd = url.find("://");
    if (schemeEnd == std::string_view::npos) {
        return {};
    }
    std::string_view rest = url.substr(schemeEnd + 3);
    const std::size_t slash = rest.find_first_of("/?#");
    if (slash != std::string_view::npos) {
        rest = rest.substr(0, slash);
    }
    const std::size_t at = rest.rfind('@');
    if (at != std::string_view::npos) {
        rest = rest.substr(at + 1);
    }
    const std::size_t colon = rest.rfind(':');
    if (colon != std::string_view::npos && rest.find(']') == std::string_view::npos) {
        rest = rest.substr(0, colon);
    }
    return toLowerAscii(rest);
}

bool hostEndsWith(std::string_view host, std::string_view suffix) {
    if (host.size() < suffix.size()) {
        return false;
    }
    if (host == suffix) {
        return true;
    }
    const std::size_t pos = host.size() - suffix.size();
    return host.substr(pos) == suffix && host[pos - 1] == '.';
}

std::string defaultRefererForHost(std::string_view host) {
    if (hostEndsWith(host, "126.net") || hostEndsWith(host, "163.com")) {
        return "https://music.163.com/";
    }
    if (hostEndsWith(host, "qq.com") || hostEndsWith(host, "gtimg.cn")) {
        return "https://y.qq.com/";
    }
    if (hostEndsWith(host, "kugou.com")) {
        return "https://www.kugou.com/";
    }
    if (hostEndsWith(host, "bilibili.com") || hostEndsWith(host, "bilivideo.com") ||
        hostEndsWith(host, "bilivideo.cn") || hostEndsWith(host, "hdslb.com")) {
        return "https://www.bilibili.com/";
    }
    if (hostEndsWith(host, "kuwo.cn")) {
        return "https://www.kuwo.cn/";
    }
    return {};
}

std::string normalizeFfmpegHttpProxy(std::string_view raw) {
    while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.front()))) {
        raw.remove_prefix(1);
    }
    while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.back()))) {
        raw.remove_suffix(1);
    }
    if (raw.empty()) {
        return {};
    }
    const std::string lower = toLowerAscii(raw);
    if (lower.rfind("socks", 0) == 0) {
        // FFmpeg's http protocol rejects socks5:// in http_proxy; leave unset rather than failing open.
        return {};
    }
    if (lower.find("://") == std::string::npos) {
        return "http://" + std::string(raw);
    }
    if (lower.rfind("http://", 0) == 0 || lower.rfind("https://", 0) == 0) {
        return std::string(raw);
    }
    return {};
}

int ffmpegInterruptCallback(void* opaque) {
    const auto* flag = static_cast<const std::atomic_bool*>(opaque);
    return (flag != nullptr && flag->load(std::memory_order_acquire)) ? 1 : 0;
}

class FfmpegDecoder final : public Decoder {
public:
    Result<void> openFile(const std::filesystem::path& path);
    Result<void> openStream(std::string_view url, const StreamOpenOptions& options);

    [[nodiscard]] const SourceFormat& format() const override { return m_format; }
    [[nodiscard]] std::int64_t durationFrames() const override { return m_durationFrames; }
    [[nodiscard]] bool isLiveStream() const override { return m_liveStream; }
    [[nodiscard]] std::string streamTitle() const override;
    [[nodiscard]] Result<std::size_t> read(std::span<double> out) override;
    [[nodiscard]] Result<void> seek(std::int64_t frame) override;

private:
    Result<void> openInput(const std::string& target, bool networkStream, const StreamOpenOptions& options,
                           const std::filesystem::path* localPath = nullptr);
    /// Decodes the next frame into m_pending. Returns false at end of stream.
    Result<bool> decodeNext();
    Result<void> convert(const AVFrame& frame);
    [[nodiscard]] std::int64_t sampleIndexOf(std::int64_t timestamp) const;

    std::shared_ptr<std::atomic_bool> m_cancelFlag;
    ffmpeg::OpenedInput m_container;
    std::unique_ptr<AVCodecContext, CodecDeleter> m_codec;
    std::unique_ptr<SwrContext, SwrDeleter> m_swr;
    std::unique_ptr<AVPacket, PacketDeleter> m_packet{av_packet_alloc()};
    std::unique_ptr<AVFrame, FrameDeleter> m_frame{av_frame_alloc()};
    AVStream* m_stream = nullptr;
    SourceFormat m_format;
    std::int64_t m_durationFrames = -1;
    bool m_networkStream = false;
    bool m_liveStream = false;

    std::vector<double> m_pending; ///< Converted, not yet delivered samples (interleaved).
    std::size_t m_pendingOffset = 0;
    std::int64_t m_nextFrame = 0;     ///< Index of the next frame read() will deliver.
    std::int64_t m_discardUntil = -1; ///< After a seek: drop frames before this index.
    int m_consecutiveCorrupt = 0;     ///< Bounded tolerance for isolated corrupt packets.
    bool m_inputDone = false;
    bool m_eof = false;
};

Result<void> FfmpegDecoder::openFile(const std::filesystem::path& path) {
    const std::string utf8 = pathToUtf8(path);
    if (Decoder::isStreamUrl(utf8)) {
        return openStream(utf8, {});
    }
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return makeError(ErrorCode::NotFound, "no such file: " + utf8);
    }
    return openInput(utf8, false, {}, &path);
}

Result<void> FfmpegDecoder::openStream(std::string_view url, const StreamOpenOptions& options) {
    if (!Decoder::isStreamUrl(url)) {
        return makeError(ErrorCode::InvalidArgument, "unsupported stream URL scheme");
    }
    return openInput(std::string(url), true, options, nullptr);
}

Result<void> FfmpegDecoder::openInput(const std::string& target, bool networkStream,
                                      const StreamOpenOptions& options,
                                      const std::filesystem::path* localPath) {
    // FFmpeg's chatter ("Skipping junk", "Estimating duration") must not reach the console.
    // TODO(audio): route warnings into opus logging once core has a logger.
    av_log_set_level(AV_LOG_ERROR);
    m_networkStream = networkStream;
    m_liveStream = networkStream;
    m_cancelFlag = options.cancelFlag;

    if (!networkStream && localPath != nullptr) {
        auto opened = ffmpeg::openLocalInput(*localPath);
        if (!opened) {
            return tl::unexpected(opened.error());
        }
        m_container = std::move(*opened);
    } else {
        AVDictionary* opts = nullptr;
        if (networkStream) {
            if (options.isLiveHint) {
                av_dict_set(&opts, "icy", "1", 0);
            }
            av_dict_set(&opts, "reconnect", "1", 0);
            av_dict_set(&opts, "reconnect_streamed", "1", 0);
            av_dict_set(&opts, "reconnect_on_network_error", "1", 0);
            av_dict_set(&opts, "reconnect_on_http_error", "500,502,503,504", 0);
            av_dict_set(&opts, "reconnect_delay_max", "5", 0);
            av_dict_set(&opts, "timeout", "10000000", 0); // 10 s I/O timeout (microseconds)

            std::string userAgent =
                "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
                "Chrome/126.0.0.0 Safari/537.36";
            bool hasReferer = false;
            std::string headerBlob;
            for (const auto& [rawKey, rawVal] : options.headers) {
                const std::string key = sanitizeHeaderPart(rawKey);
                const std::string val = sanitizeHeaderPart(rawVal);
                if (key.empty() || val.empty()) {
                    continue;
                }
                const std::string lowerKey = toLowerAscii(key);
                if (lowerKey == "user-agent") {
                    userAgent = val;
                    continue;
                }
                if (lowerKey == "referer") {
                    hasReferer = true;
                }
                headerBlob += key + ": " + val + "\r\n";
            }
            if (!hasReferer) {
                const std::string autoRef = defaultRefererForHost(extractUrlHostLower(target));
                if (!autoRef.empty()) {
                    headerBlob += "Referer: " + autoRef + "\r\n";
                }
            }
            av_dict_set(&opts, "user_agent", userAgent.c_str(), 0);
            if (!headerBlob.empty()) {
                av_dict_set(&opts, "headers", headerBlob.c_str(), 0);
            }
            const std::string proxyStr = normalizeFfmpegHttpProxy(options.httpProxy);
            if (!proxyStr.empty()) {
                av_dict_set(&opts, "http_proxy", proxyStr.c_str(), 0);
            }
        }

        AVFormatContext* raw = avformat_alloc_context();
        if (raw == nullptr) {
            av_dict_free(&opts);
            return makeError(ErrorCode::IoError, "cannot allocate format context");
        }
        if (m_cancelFlag) {
            raw->interrupt_callback.callback = &ffmpegInterruptCallback;
            raw->interrupt_callback.opaque = m_cancelFlag.get();
        }
        const int openRc =
            avformat_open_input(&raw, target.c_str(), nullptr, opts != nullptr ? &opts : nullptr);
        av_dict_free(&opts);
        if (openRc < 0) {
            if (raw != nullptr) {
                avformat_free_context(raw);
            }
            return makeError(networkStream ? ErrorCode::IoError : ErrorCode::Unsupported,
                             "cannot open: " + ffmpegError(openRc));
        }
        m_container.reset();
        m_container.format = raw;
    }

    AVFormatContext* raw = m_container.get();
    if (const int rc = avformat_find_stream_info(raw, nullptr); rc < 0) {
        return makeError(ErrorCode::Corrupt, "no stream info: " + ffmpegError(rc));
    }

    const AVCodec* codec = nullptr;
    const int index = av_find_best_stream(raw, AVMEDIA_TYPE_AUDIO, -1, -1, &codec, 0);
    if (index < 0 || codec == nullptr) {
        return makeError(ErrorCode::Unsupported, "no decodable audio stream");
    }
    m_stream = raw->streams[index];

    m_codec.reset(avcodec_alloc_context3(codec));
    if (!m_codec || avcodec_parameters_to_context(m_codec.get(), m_stream->codecpar) < 0) {
        return makeError(ErrorCode::Unsupported, "cannot configure decoder");
    }
    m_codec->pkt_timebase = m_stream->time_base;
    if (const int rc = avcodec_open2(m_codec.get(), codec, nullptr); rc < 0) {
        return makeError(ErrorCode::Unsupported, "cannot open decoder: " + ffmpegError(rc));
    }

    const AVCodecParameters* par = m_stream->codecpar;
    const bool isDsd = ffmpeg::isDsdCodec(codec->id);
    m_format.sampleRate = m_codec->sample_rate;
    m_format.channels = m_codec->ch_layout.nb_channels;
    m_format.bitsPerSample =
        isDsd ? 0 : (par->bits_per_raw_sample > 0 ? par->bits_per_raw_sample : par->bits_per_coded_sample);
    m_format.codec = ffmpeg::formatCodecName(codec->id, m_format.sampleRate);
    m_format.bitRate = par->bit_rate > 0 ? par->bit_rate : raw->bit_rate;
    const AVCodecDescriptor* descriptor = avcodec_descriptor_get(codec->id);
    m_format.lossless = isDsd || (descriptor != nullptr && (descriptor->props & AV_CODEC_PROP_LOSSLESS) != 0);
    m_format.floatingPoint =
        m_codec->sample_fmt == AV_SAMPLE_FMT_FLT || m_codec->sample_fmt == AV_SAMPLE_FMT_FLTP ||
        m_codec->sample_fmt == AV_SAMPLE_FMT_DBL || m_codec->sample_fmt == AV_SAMPLE_FMT_DBLP;
    if (!m_format.lossless) {
        m_format.bitsPerSample = 0;
    }
    if (m_format.sampleRate <= 0 || m_format.channels <= 0) {
        return makeError(ErrorCode::Corrupt, "invalid sample rate or channel count");
    }

    const AVRational perSample{1, m_format.sampleRate};
    if (m_stream->duration != AV_NOPTS_VALUE) {
        m_durationFrames = av_rescale_q(m_stream->duration, m_stream->time_base, perSample);
    } else if (raw->duration != AV_NOPTS_VALUE) {
        m_durationFrames = av_rescale(raw->duration, m_format.sampleRate, AV_TIME_BASE);
    }
    // Only treat HTTP(S) inputs without a finite duration or seekable Range I/O as live radio streams;
    // on-demand online tracks (MP3/FLAC/M4A with Content-Length + Accept-Ranges) remain fully seekable.
    const bool seekableIo = raw->pb != nullptr && (raw->pb->seekable & AVIO_SEEKABLE_NORMAL) != 0;
    m_liveStream = networkStream && (m_durationFrames <= 0 || !seekableIo);
    return {};
}

std::int64_t FfmpegDecoder::sampleIndexOf(std::int64_t timestamp) const {
    const std::int64_t start = m_stream->start_time != AV_NOPTS_VALUE ? m_stream->start_time : 0;
    return av_rescale_q(timestamp - start, m_stream->time_base, AVRational{1, m_format.sampleRate});
}

Result<void> FfmpegDecoder::convert(const AVFrame& frame) {
    if (!m_swr) {
        SwrContext* swr = nullptr;
        // Same rate and layout in and out: this is a pure format conversion to double, no resampling.
        if (swr_alloc_set_opts2(&swr, &frame.ch_layout, AV_SAMPLE_FMT_DBL, frame.sample_rate,
                                &frame.ch_layout, static_cast<AVSampleFormat>(frame.format),
                                frame.sample_rate, 0, nullptr) < 0 ||
            swr_init(swr) < 0) {
            swr_free(&swr);
            return makeError(ErrorCode::Unsupported, "cannot create sample converter");
        }
        m_swr.reset(swr);
    }
    const int channels = frame.ch_layout.nb_channels;
    if (frame.nb_samples <= 0 || channels <= 0 || channels != m_format.channels) {
        // Skip corrupt mid-stream frames with mismatched channel layout or empty sample count
        // rather than misaligning interleaved stride in read().
        m_pending.clear();
        m_pendingOffset = 0;
        return {};
    }
    m_pending.resize(static_cast<std::size_t>(frame.nb_samples) * static_cast<std::size_t>(channels));
    auto* dst = reinterpret_cast<std::uint8_t*>(m_pending.data());
    const int produced = swr_convert(m_swr.get(), &dst, frame.nb_samples,
                                     const_cast<const std::uint8_t**>(frame.extended_data), frame.nb_samples);
    if (produced < 0) {
        return makeError(ErrorCode::Corrupt, "sample conversion failed: " + ffmpegError(produced));
    }
    m_pending.resize(static_cast<std::size_t>(produced) * static_cast<std::size_t>(channels));
    // Scrub non-finite or extreme corrupt PCM spikes so a damaged packet can never poison
    // downstream 64-bit IIR filters (PEQ / Tilt EQ / bs2b / Limiter) into permanent NaN silence.
    for (double& s : m_pending) {
        if (!std::isfinite(s)) {
            s = 0.0;
        } else if (s > 16.0) {
            s = 16.0;
        } else if (s < -16.0) {
            s = -16.0;
        }
    }
    m_pendingOffset = 0;

    // Frame position: trust the timestamp when there is one, otherwise continue the count.
    std::int64_t first = m_nextFrame;
    if (frame.best_effort_timestamp != AV_NOPTS_VALUE) {
        first = sampleIndexOf(frame.best_effort_timestamp);
    }
    if (m_discardUntil >= 0) {
        const std::int64_t drop = std::clamp<std::int64_t>(m_discardUntil - first, 0, produced);
        m_pendingOffset = static_cast<std::size_t>(drop) * static_cast<std::size_t>(channels);
        first += drop;
        if (first >= m_discardUntil) {
            m_discardUntil = -1;
        }
    }
    m_nextFrame = first;
    return {};
}

Result<bool> FfmpegDecoder::decodeNext() {
    constexpr int kMaxConsecutiveCorrupt = 32;
    while (true) {
        const int rc = avcodec_receive_frame(m_codec.get(), m_frame.get());
        if (rc == 0) {
            m_consecutiveCorrupt = 0;
            auto converted = convert(*m_frame);
            av_frame_unref(m_frame.get());
            if (!converted) {
                return tl::unexpected(converted.error());
            }
            if (m_pendingOffset >= m_pending.size()) {
                continue;
            }
            return true;
        }
        if (rc == AVERROR_EOF) {
            return false;
        }
        if (rc == AVERROR_INVALIDDATA) {
            if (++m_consecutiveCorrupt > kMaxConsecutiveCorrupt) {
                return makeError(ErrorCode::Corrupt, "decode failed: " + ffmpegError(rc));
            }
            continue;
        }
        if (rc != AVERROR(EAGAIN)) {
            return makeError(ErrorCode::Corrupt, "decode failed: " + ffmpegError(rc));
        }
        if (m_inputDone) {
            return false;
        }
        // Feed the next packet of our stream, or start draining at end of input.
        const int readRc = av_read_frame(m_container.get(), m_packet.get());
        if (readRc < 0) {
            const bool cancelled = m_cancelFlag && m_cancelFlag->load(std::memory_order_acquire);
            if (m_networkStream && !cancelled && readRc != AVERROR_EOF && readRc != AVERROR_EXIT) {
                return makeError(ErrorCode::IoError, "stream interrupted: " + ffmpegError(readRc));
            }
            m_inputDone = true;
            avcodec_send_packet(m_codec.get(), nullptr);
            continue;
        }
        if (m_packet->stream_index == m_stream->index) {
            const int sendRc = avcodec_send_packet(m_codec.get(), m_packet.get());
            if (sendRc == AVERROR_INVALIDDATA) {
                if (++m_consecutiveCorrupt > kMaxConsecutiveCorrupt) {
                    av_packet_unref(m_packet.get());
                    return makeError(ErrorCode::Corrupt, "corrupt audio stream: " + ffmpegError(sendRc));
                }
            } else if (sendRc < 0 && sendRc != AVERROR(EAGAIN)) {
                av_packet_unref(m_packet.get());
                return makeError(ErrorCode::Corrupt, "send packet failed: " + ffmpegError(sendRc));
            }
        }
        av_packet_unref(m_packet.get());
    }
}

Result<std::size_t> FfmpegDecoder::read(std::span<double> out) {
    const auto channels = static_cast<std::size_t>(m_format.channels);
    const std::size_t wantFrames = out.size() / channels;
    std::size_t written = 0;
    while (written < wantFrames && !m_eof) {
        if (m_pendingOffset >= m_pending.size()) {
            auto more = decodeNext();
            if (!more) {
                return tl::unexpected(more.error());
            }
            if (!*more) {
                m_eof = true;
                break;
            }
            continue;
        }
        const std::size_t available = (m_pending.size() - m_pendingOffset) / channels;
        const std::size_t take = std::min(available, wantFrames - written);
        std::memcpy(out.data() + written * channels, m_pending.data() + m_pendingOffset,
                    take * channels * sizeof(double));
        m_pendingOffset += take * channels;
        written += take;
        m_nextFrame += static_cast<std::int64_t>(take);
    }
    return written;
}

std::string FfmpegDecoder::streamTitle() const {
    if (!m_container || m_container->metadata == nullptr) {
        return {};
    }
    if (const AVDictionaryEntry* st =
            av_dict_get(m_container->metadata, "StreamTitle", nullptr, AV_DICT_IGNORE_SUFFIX);
        st != nullptr && st->value != nullptr && st->value[0] != '\0') {
        return st->value;
    }
    if (const AVDictionaryEntry* icy =
            av_dict_get(m_container->metadata, "icy-name", nullptr, AV_DICT_IGNORE_SUFFIX);
        icy != nullptr && icy->value != nullptr && icy->value[0] != '\0') {
        return icy->value;
    }
    return {};
}

Result<void> FfmpegDecoder::seek(std::int64_t frame) {
    if (m_liveStream) {
        return {};
    }
    frame = std::max<std::int64_t>(frame, 0);
    const std::int64_t start = m_stream->start_time != AV_NOPTS_VALUE ? m_stream->start_time : 0;
    const std::int64_t timestamp =
        start + av_rescale_q(frame, AVRational{1, m_format.sampleRate}, m_stream->time_base);
    if (const int rc = av_seek_frame(m_container.get(), m_stream->index, timestamp, AVSEEK_FLAG_BACKWARD);
        rc < 0) {
        return makeError(ErrorCode::IoError, "seek failed: " + ffmpegError(rc));
    }
    avcodec_flush_buffers(m_codec.get());
    m_pending.clear();
    m_pendingOffset = 0;
    m_inputDone = false;
    m_eof = false;
    m_discardUntil = frame;
    m_nextFrame = frame;
    return {};
}

} // namespace

bool Decoder::isStreamUrl(std::string_view value) noexcept {
    if (value.size() < 8) {
        return false;
    }
    auto lowerEq = [](std::string_view a, std::string_view b) {
        if (a.size() != b.size()) {
            return false;
        }
        for (std::size_t i = 0; i < a.size(); ++i) {
            const char ca = (a[i] >= 'A' && a[i] <= 'Z') ? static_cast<char>(a[i] + 32) : a[i];
            if (ca != b[i]) {
                return false;
            }
        }
        return true;
    };
    return lowerEq(value.substr(0, 7), "http://") || lowerEq(value.substr(0, 8), "https://");
}

Result<std::unique_ptr<Decoder>> Decoder::open(const std::filesystem::path& path) {
    auto decoder = std::make_unique<FfmpegDecoder>();
    if (auto opened = decoder->openFile(path); !opened) {
        return tl::unexpected(opened.error());
    }
    return std::unique_ptr<Decoder>(std::move(decoder));
}

Result<std::unique_ptr<Decoder>> Decoder::openUrl(std::string_view url, std::string_view httpProxy) {
    StreamOpenOptions opts;
    opts.httpProxy = std::string(httpProxy);
    return openUrl(url, opts);
}

Result<std::unique_ptr<Decoder>> Decoder::openUrl(std::string_view url, const StreamOpenOptions& options) {
    auto decoder = std::make_unique<FfmpegDecoder>();
    if (auto opened = decoder->openStream(url, options); !opened) {
        return tl::unexpected(opened.error());
    }
    return std::unique_ptr<Decoder>(std::move(decoder));
}

} // namespace opus::audio
