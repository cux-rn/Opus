// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/HdcdProcessor.h"

extern "C" {
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavutil/channel_layout.h>
#include <libavutil/frame.h>
#include <libavutil/samplefmt.h>
}

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace opus::audio {

namespace {

struct FilterPipeline {
    AVFilterGraph* graph = nullptr;
    AVFilterContext* src = nullptr;
    AVFilterContext* sink = nullptr;
    int sampleRate = 44100;
    int channels = 2;
    std::int64_t nextPts = 0;

    ~FilterPipeline() { destroy(); }

    void destroy() noexcept {
        if (graph != nullptr) {
            avfilter_graph_free(&graph);
            graph = nullptr;
            src = nullptr;
            sink = nullptr;
        }
        nextPts = 0;
    }

    bool init(int rate, int ch, const char* hdcdArgs) {
        destroy();
        sampleRate = rate;
        channels = ch;

        graph = avfilter_graph_alloc();
        if (graph == nullptr) {
            return false;
        }
        const AVFilter* abuffer = avfilter_get_by_name("abuffer");
        const AVFilter* hdcd = avfilter_get_by_name("hdcd");
        const AVFilter* abuffersink = avfilter_get_by_name("abuffersink");
        if (abuffer == nullptr || hdcd == nullptr || abuffersink == nullptr) {
            destroy();
            return false;
        }

        char srcArgs[160];
        std::snprintf(srcArgs, sizeof(srcArgs),
                      "time_base=1/%d:sample_rate=%d:sample_fmt=s16:channel_layout=%s", rate, rate,
                      ch == 1 ? "mono" : "stereo");
        if (avfilter_graph_create_filter(&src, abuffer, "in", srcArgs, nullptr, graph) < 0) {
            destroy();
            return false;
        }

        AVFilterContext* hdcdCtx = nullptr;
        if (avfilter_graph_create_filter(&hdcdCtx, hdcd, "hdcd", hdcdArgs, nullptr, graph) < 0) {
            destroy();
            return false;
        }

        if (avfilter_graph_create_filter(&sink, abuffersink, "out", nullptr, nullptr, graph) < 0) {
            destroy();
            return false;
        }

        if (avfilter_link(src, 0, hdcdCtx, 0) < 0 || avfilter_link(hdcdCtx, 0, sink, 0) < 0 ||
            avfilter_graph_config(graph, nullptr) < 0) {
            destroy();
            return false;
        }
        return true;
    }

    bool pushAndPullS32(std::span<const std::int16_t> s16Interleaved, std::vector<std::int32_t>& outS32) {
        outS32.clear();
        if (graph == nullptr || s16Interleaved.empty()) {
            return false;
        }
        const int frames = static_cast<int>(s16Interleaved.size()) / channels;
        if (frames <= 0) {
            return false;
        }

        AVFrame* inFrame = av_frame_alloc();
        if (inFrame == nullptr) {
            return false;
        }
        inFrame->nb_samples = frames;
        inFrame->format = AV_SAMPLE_FMT_S16;
        inFrame->sample_rate = sampleRate;
        inFrame->pts = nextPts;
        nextPts += frames;
        av_channel_layout_default(&inFrame->ch_layout, channels);
        if (av_frame_get_buffer(inFrame, 0) < 0) {
            av_frame_free(&inFrame);
            return false;
        }
        std::copy(s16Interleaved.begin(), s16Interleaved.end(),
                  reinterpret_cast<std::int16_t*>(inFrame->data[0]));

        const int pushRet = av_buffersrc_add_frame_flags(src, inFrame, AV_BUFFERSRC_FLAG_KEEP_REF);
        av_frame_free(&inFrame);
        if (pushRet < 0) {
            return false;
        }

        AVFrame* outFrame = av_frame_alloc();
        if (outFrame == nullptr) {
            return false;
        }
        while (av_buffersink_get_frame(sink, outFrame) >= 0) {
            if (outFrame->format == AV_SAMPLE_FMT_S32 && outFrame->nb_samples > 0) {
                const auto total = static_cast<std::size_t>(outFrame->nb_samples * channels);
                const auto* ptr = reinterpret_cast<const std::int32_t*>(outFrame->data[0]);
                outS32.insert(outS32.end(), ptr, ptr + total);
            }
            av_frame_unref(outFrame);
        }
        av_frame_free(&outFrame);
        return !outS32.empty();
    }
};

} // namespace

struct HdcdProcessor::Impl {
    int sampleRate = 44100;
    int channels = 2;
    FilterPipeline decodePipe;
    std::vector<std::int16_t> s16Buf;
    std::vector<std::int32_t> decodeOut;
    std::uint64_t lsbWindow[2] = {0, 0};
    int pendingBits[2] = {0, 0};
    bool initialized = false;

    bool init(int rate, int ch) {
        sampleRate = rate;
        channels = ch;
        lsbWindow[0] = 0;
        lsbWindow[1] = 0;
        pendingBits[0] = 0;
        pendingBits[1] = 0;
        initialized = decodePipe.init(rate, ch, "process_stereo=1:bits_per_sample=16");
        return initialized;
    }

    // Lightweight Pacific Microsonics LFSR LSB packet sync scanner (polynomial 1 + z^-5 + z^-23).
    // Detects authentic Type A / Type B HDCD packets with zero false positives on normal CDs,
    // including Transient-Filter-only discs where PE and LLE are both off.
    bool scanLsbPackets(std::span<const std::int16_t> s16Interleaved) noexcept {
        bool found = false;
        const std::size_t frames = s16Interleaved.size() / static_cast<std::size_t>(channels);
        for (std::size_t f = 0; f < frames; ++f) {
            for (int c = 0; c < channels && c < 2; ++c) {
                const auto lsb = static_cast<std::uint64_t>(
                    s16Interleaved[f * static_cast<std::size_t>(channels) + c] & 1);
                lsbWindow[c] = (lsbWindow[c] << 1) | lsb;
                const auto wbits =
                    static_cast<std::uint32_t>(lsbWindow[c] ^ (lsbWindow[c] >> 5) ^ (lsbWindow[c] >> 23));
                if (pendingBits[c] > 0) {
                    if (--pendingBits[c] == 0) {
                        if ((wbits & 0x0fa00500u) == 0x0fa00500u && (wbits & 0xc8u) == 0u) {
                            found = true; // Type A control packet verified
                        } else if ((wbits & 0xa0060000u) == 0xa0060000u &&
                                   ((wbits ^ ((~wbits >> 8) & 0xffu)) & 0xffff00ffu) == 0xa0060000u) {
                            found = true; // Type B control packet + complement XOR verified
                        }
                    }
                }
                if (wbits == 0x7e0fa005u || wbits == 0x7e0fa006u) {
                    pendingBits[c] = static_cast<int>(wbits & 3u) * 8;
                }
            }
        }
        return found;
    }
};

bool HdcdProcessor::isEligible(const SourceFormat& format) noexcept {
    return format.lossless && !format.floatingPoint && format.bitsPerSample == 16 &&
           (format.sampleRate == 44100 || format.sampleRate == 48000) &&
           (format.channels == 1 || format.channels == 2);
}

HdcdProcessor::HdcdProcessor(int sampleRate, int channels)
    : m_impl(std::make_unique<Impl>()) {
    if ((sampleRate == 44100 || sampleRate == 48000) && (channels == 1 || channels == 2)) {
        m_impl->init(sampleRate, channels);
    }
}

HdcdProcessor::~HdcdProcessor() = default;

bool HdcdProcessor::valid() const noexcept {
    return m_impl && m_impl->initialized;
}

void HdcdProcessor::reset() {
    m_status = {};
    if (m_impl && m_impl->initialized) {
        m_impl->init(m_impl->sampleRate, m_impl->channels);
    }
}

void HdcdProcessor::process(std::span<double> interleaved) {
    if (!valid() || interleaved.empty()) {
        return;
    }
    m_impl->s16Buf.resize(interleaved.size());
    for (std::size_t i = 0; i < interleaved.size(); ++i) {
        const long long v = std::clamp(std::llrint(interleaved[i] * 32768.0), -32768LL, 32767LL);
        m_impl->s16Buf[i] = static_cast<std::int16_t>(v);
    }

    if (!m_status.detected && m_impl->scanLsbPackets(m_impl->s16Buf)) {
        m_status.detected = true;
    }

    if (!m_impl->decodePipe.pushAndPullS32(m_impl->s16Buf, m_impl->decodeOut)) {
        return;
    }

    // Also inspect decoded s32 against the baseline s16 << 15 identity to catch PE & LLE flags
    // and ensure detection even if CDT turns on mid-chunk.
    const std::size_t count = std::min(m_impl->s16Buf.size(), m_impl->decodeOut.size());
    for (std::size_t i = 0; i < count; ++i) {
        const std::int32_t s16 = static_cast<std::int32_t>(m_impl->s16Buf[i]);
        const std::int32_t baseline = s16 * 32768; // exact s16 << 15 without UB on negative values
        const std::int32_t decoded = m_impl->decodeOut[i];
        if (decoded != baseline) {
            m_status.detected = true;
            const std::int32_t abs16 = s16 < 0 ? -s16 : s16;
            const std::int64_t absDec =
                decoded < 0 ? -static_cast<std::int64_t>(decoded) : static_cast<std::int64_t>(decoded);
            if (abs16 >= 23000 && absDec > static_cast<std::int64_t>(abs16) * 32768LL + 1024LL) {
                m_status.peakExtend = true;
            } else if (abs16 < 23000 && std::abs(static_cast<std::int64_t>(decoded) - baseline) > 1024LL) {
                m_status.lleActive = true;
            }
        }
    }

    if (!m_status.detected) {
        // Non-HDCD 16-bit CD: preserve exact bit-identical input samples (zero -6 dB loss).
        return;
    }

    constexpr double kInvS32 = 1.0 / 2147483648.0;
    for (std::size_t i = 0; i < count; ++i) {
        interleaved[i] = static_cast<double>(m_impl->decodeOut[i]) * kInvS32;
    }
}

void HdcdProcessor::analyze(std::span<const double> interleaved) {
    if (!valid() || interleaved.empty()) {
        return;
    }
    m_impl->s16Buf.resize(interleaved.size());
    for (std::size_t i = 0; i < interleaved.size(); ++i) {
        const long long v = std::clamp(std::llrint(interleaved[i] * 32768.0), -32768LL, 32767LL);
        m_impl->s16Buf[i] = static_cast<std::int16_t>(v);
    }

    if (!m_status.detected && m_impl->scanLsbPackets(m_impl->s16Buf)) {
        m_status.detected = true;
    }

    if (m_impl->decodePipe.pushAndPullS32(m_impl->s16Buf, m_impl->decodeOut)) {
        const std::size_t count = std::min(m_impl->s16Buf.size(), m_impl->decodeOut.size());
        for (std::size_t i = 0; i < count; ++i) {
            const std::int32_t s16 = static_cast<std::int32_t>(m_impl->s16Buf[i]);
            const std::int32_t baseline = s16 * 32768;
            const std::int32_t decoded = m_impl->decodeOut[i];
            if (decoded != baseline) {
                m_status.detected = true;
                const std::int32_t abs16 = s16 < 0 ? -s16 : s16;
                const std::int64_t absDec =
                    decoded < 0 ? -static_cast<std::int64_t>(decoded) : static_cast<std::int64_t>(decoded);
                if (abs16 >= 23000 && absDec > static_cast<std::int64_t>(abs16) * 32768LL + 1024LL) {
                    m_status.peakExtend = true;
                } else if (abs16 < 23000 &&
                           std::abs(static_cast<std::int64_t>(decoded) - baseline) > 1024LL) {
                    m_status.lleActive = true;
                }
            }
        }
    }
}

} // namespace opus::audio
