// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/TagWriter.h"

#include "FfmpegUtil.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/dict.h>
}

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <memory>
#include <string_view>
#include <vector>

namespace opus::audio {

namespace {

using InputCtx = std::unique_ptr<AVFormatContext, ffmpeg::FormatDeleter>;

struct OutputDeleter {
    void operator()(AVFormatContext* p) const {
        if (p == nullptr) {
            return;
        }
        if ((p->oformat != nullptr) && ((p->oformat->flags & AVFMT_NOFILE) == 0) && (p->pb != nullptr)) {
            avio_closep(&p->pb);
        }
        avformat_free_context(p);
    }
};
using OutputCtx = std::unique_ptr<AVFormatContext, OutputDeleter>;

struct PacketDeleter {
    void operator()(AVPacket* p) const { av_packet_free(&p); }
};
using PacketPtr = std::unique_ptr<AVPacket, PacketDeleter>;

std::string lowerExtension(const std::filesystem::path& path) {
    std::string ext = ffmpeg::pathToUtf8(path.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext;
}

bool supportsAttachedPicRemux(std::string_view ext) {
    return ext == ".flac" || ext == ".mp3" || ext == ".m4a" || ext == ".mp4";
}

bool usesStreamVorbisComments(std::string_view ext) {
    return ext == ".ogg" || ext == ".opus" || ext == ".flac";
}

std::string formatBpm(double bpm) {
    if (!std::isfinite(bpm) || bpm <= 0.0) {
        return {};
    }
    const double rounded = std::round(bpm * 100.0) / 100.0;
    char buf[32] = {};
    if (std::abs(rounded - std::round(rounded)) < 0.005) {
        std::snprintf(buf, sizeof(buf), "%.0f", std::round(rounded));
    } else {
        std::snprintf(buf, sizeof(buf), "%.2f", rounded);
        std::string s(buf);
        while (!s.empty() && s.back() == '0') {
            s.pop_back();
        }
        if (!s.empty() && s.back() == '.') {
            s.pop_back();
        }
        return s;
    }
    return buf;
}

std::string timestampSuffix() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tmBuf{};
#ifdef _WIN32
    localtime_s(&tmBuf, &t);
#else
    localtime_r(&t, &tmBuf);
#endif
    char buf[32] = {};
    std::snprintf(buf, sizeof(buf), "%04d%02d%02d-%02d%02d%02d", tmBuf.tm_year + 1900, tmBuf.tm_mon + 1,
                  tmBuf.tm_mday, tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec);
    return buf;
}

std::filesystem::path pathFromUtf8(const std::string& utf8) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

std::filesystem::path uniqueBackupPath(const std::filesystem::path& original) {
    const std::string base = ffmpeg::pathToUtf8(original) + ".opus.bak." + timestampSuffix();
    std::filesystem::path candidate = pathFromUtf8(base);
    std::error_code ec;
    for (int i = 1; std::filesystem::exists(candidate, ec) && i < 1000; ++i) {
        candidate = pathFromUtf8(base + "-" + std::to_string(i));
    }
    return candidate;
}

std::filesystem::path uniqueTempPath(const std::filesystem::path& original, const std::string& ext) {
    const std::filesystem::path parent = original.parent_path();
    const std::string stem = ffmpeg::pathToUtf8(original.stem());
    const std::string stamp = timestampSuffix();
    std::filesystem::path candidate = parent / pathFromUtf8(stem + ".opus.tmp." + stamp + ext);
    std::error_code ec;
    for (int i = 1; std::filesystem::exists(candidate, ec) && i < 1000; ++i) {
        candidate = parent / pathFromUtf8(stem + ".opus.tmp." + stamp + "-" + std::to_string(i) + ext);
    }
    return candidate;
}

int applyRequestToDict(AVDictionary** dict, const TagWriteRequest& request) {
    int updated = 0;
    const auto setOrClear = [&](const char* key, const std::optional<std::string>& val) {
        if (!val.has_value()) {
            return;
        }
        av_dict_set(dict, key, val->empty() ? nullptr : val->c_str(), 0);
        ++updated;
    };
    setOrClear("title", request.title);
    setOrClear("artist", request.artist);
    setOrClear("album", request.album);
    if (request.bpm.has_value()) {
        const std::string formatted = formatBpm(*request.bpm);
        av_dict_set(dict, "TBPM", nullptr, 0);
        av_dict_set(dict, "bpm", formatted.empty() ? nullptr : formatted.c_str(), 0);
        ++updated;
    }
    return updated;
}

Result<void> verifyReadableAudio(const std::filesystem::path& path) {
    AVFormatContext* raw = nullptr;
    if (const int rc = avformat_open_input(&raw, ffmpeg::pathToUtf8(path).c_str(), nullptr, nullptr);
        rc < 0) {
        return makeError(ErrorCode::IoError, "verification open failed: " + ffmpeg::errorText(rc));
    }
    InputCtx ctx(raw);
    if (const int rc = avformat_find_stream_info(ctx.get(), nullptr); rc < 0) {
        return makeError(ErrorCode::IoError, "verification stream info failed: " + ffmpeg::errorText(rc));
    }
    for (unsigned i = 0; i < ctx->nb_streams; ++i) {
        if (ctx->streams[i]->codecpar != nullptr &&
            ctx->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
            return {};
        }
    }
    return makeError(ErrorCode::IoError, "verification failed: remuxed file has no audio stream");
}

} // namespace

bool canWriteTagsToFile(const std::filesystem::path& path) {
    static constexpr std::array<std::string_view, 11> kSupported = {
        ".flac", ".mp3", ".ogg", ".opus", ".m4a", ".mp4", ".wav", ".wv", ".aiff", ".aif", ".mka"};
    const std::string ext = lowerExtension(path);
    return std::find(kSupported.begin(), kSupported.end(), ext) != kSupported.end();
}

Result<TagWriteResult> writeTagsWithBackup(const std::filesystem::path& path,
                                           const TagWriteRequest& request) {
    av_log_set_level(AV_LOG_ERROR);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        return makeError(ErrorCode::NotFound, "audio file not found: " + ffmpeg::pathToUtf8(path));
    }
    if (!canWriteTagsToFile(path)) {
        return makeError(ErrorCode::Unsupported,
                         "format does not support lossless tag write-back: " + lowerExtension(path));
    }
    if (!request.title.has_value() && !request.artist.has_value() && !request.album.has_value() &&
        !request.bpm.has_value()) {
        return makeError(ErrorCode::InvalidArgument, "no metadata fields specified");
    }

    const std::uintmax_t origSize = std::filesystem::file_size(path, ec);
    if (ec || origSize == 0) {
        return makeError(ErrorCode::IoError, "cannot read original file size");
    }

    // 1. Mandatory verified backup BEFORE any write operation (Golden Rule #6).
    const std::filesystem::path backupPath = uniqueBackupPath(path);
    std::filesystem::copy_file(path, backupPath, std::filesystem::copy_options::none, ec);
    if (ec) {
        return makeError(ErrorCode::IoError, "failed to create backup: " + ec.message());
    }
    const std::uintmax_t backupSize = std::filesystem::file_size(backupPath, ec);
    if (ec || backupSize != origSize) {
        std::filesystem::remove(backupPath, ec);
        return makeError(ErrorCode::IoError,
                         "backup size mismatch; aborting without modifying original file");
    }

    const std::string ext = lowerExtension(path);
    const std::filesystem::path tempPath = uniqueTempPath(path, ext);
    auto removeTemp = [&] {
        std::error_code rmEc;
        std::filesystem::remove(tempPath, rmEc);
    };

    int updatedFields = 0;
    {
        AVFormatContext* inRaw = nullptr;
        if (const int rc = avformat_open_input(&inRaw, ffmpeg::pathToUtf8(path).c_str(), nullptr, nullptr);
            rc < 0) {
            return makeError(ErrorCode::Unsupported, "cannot open source: " + ffmpeg::errorText(rc));
        }
        InputCtx inCtx(inRaw);
        if (const int rc = avformat_find_stream_info(inCtx.get(), nullptr); rc < 0) {
            return makeError(ErrorCode::Unsupported, "cannot inspect streams: " + ffmpeg::errorText(rc));
        }

        AVFormatContext* outRaw = nullptr;
        if (const int rc = avformat_alloc_output_context2(&outRaw, nullptr, nullptr,
                                                          ffmpeg::pathToUtf8(tempPath).c_str());
            rc < 0 || outRaw == nullptr) {
            return makeError(ErrorCode::Unsupported, "cannot create muxer: " + ffmpeg::errorText(rc));
        }
        OutputCtx outCtx(outRaw);

        // Copy container metadata and apply requested tag updates.
        av_dict_copy(&outCtx->metadata, inCtx->metadata, 0);
        updatedFields = applyRequestToDict(&outCtx->metadata, request);

        std::vector<int> streamMap(inCtx->nb_streams, -1);
        const bool keepPic = supportsAttachedPicRemux(ext);
        const bool mirrorToAudioStream = usesStreamVorbisComments(ext);
        int audioOutCount = 0;

        for (unsigned i = 0; i < inCtx->nb_streams; ++i) {
            const AVStream* inSt = inCtx->streams[i];
            if (inSt->codecpar == nullptr) {
                continue;
            }
            const bool isAudio = (inSt->codecpar->codec_type == AVMEDIA_TYPE_AUDIO);
            const bool isPic = (inSt->disposition & AV_DISPOSITION_ATTACHED_PIC) != 0;
            if (!isAudio && !(isPic && keepPic)) {
                continue;
            }
            AVStream* outSt = avformat_new_stream(outCtx.get(), nullptr);
            if (outSt == nullptr) {
                removeTemp();
                return makeError(ErrorCode::Unknown, "failed to allocate output stream");
            }
            if (const int rc = avcodec_parameters_copy(outSt->codecpar, inSt->codecpar); rc < 0) {
                removeTemp();
                return makeError(ErrorCode::Unknown, "failed to copy stream parameters");
            }
            outSt->codecpar->codec_tag = 0;
            outSt->time_base = inSt->time_base;
            outSt->disposition = inSt->disposition;
            av_dict_copy(&outSt->metadata, inSt->metadata, 0);
            if (isAudio) {
                ++audioOutCount;
                if (mirrorToAudioStream) {
                    (void)applyRequestToDict(&outSt->metadata, request);
                }
            }
            streamMap[i] = outSt->index;
        }

        if (audioOutCount == 0) {
            removeTemp();
            return makeError(ErrorCode::Unsupported, "source file contains no audio stream");
        }

        if ((outCtx->oformat->flags & AVFMT_NOFILE) == 0) {
            if (const int rc = avio_open(&outCtx->pb, ffmpeg::pathToUtf8(tempPath).c_str(), AVIO_FLAG_WRITE);
                rc < 0) {
                removeTemp();
                return makeError(ErrorCode::IoError,
                                 "cannot open temporary output: " + ffmpeg::errorText(rc));
            }
        }

        if (const int rc = avformat_write_header(outCtx.get(), nullptr); rc < 0) {
            removeTemp();
            return makeError(ErrorCode::IoError, "cannot write container header: " + ffmpeg::errorText(rc));
        }

        PacketPtr pkt(av_packet_alloc());
        if (!pkt) {
            removeTemp();
            return makeError(ErrorCode::Unknown, "out of memory allocating packet");
        }

        int readRc = 0;
        while ((readRc = av_read_frame(inCtx.get(), pkt.get())) >= 0) {
            const int inIdx = pkt->stream_index;
            if (inIdx < 0 || static_cast<std::size_t>(inIdx) >= streamMap.size() || streamMap[inIdx] < 0) {
                av_packet_unref(pkt.get());
                continue;
            }
            const AVStream* inSt = inCtx->streams[inIdx];
            const AVStream* outSt = outCtx->streams[streamMap[inIdx]];
            pkt->stream_index = streamMap[inIdx];
            av_packet_rescale_ts(pkt.get(), inSt->time_base, outSt->time_base);
            pkt->pos = -1;
            const int writeRc = av_interleaved_write_frame(outCtx.get(), pkt.get());
            av_packet_unref(pkt.get());
            if (writeRc < 0) {
                removeTemp();
                return makeError(ErrorCode::IoError,
                                 "stream copy write failed: " + ffmpeg::errorText(writeRc));
            }
        }
        if (readRc != AVERROR_EOF) {
            removeTemp();
            return makeError(ErrorCode::IoError, "stream copy read failed: " + ffmpeg::errorText(readRc));
        }

        if (const int rc = av_write_trailer(outCtx.get()); rc < 0) {
            removeTemp();
            return makeError(ErrorCode::IoError,
                             "failed writing container trailer: " + ffmpeg::errorText(rc));
        }
    }

    // 2. Verify remuxed temporary file before touching the original path.
    if (auto vr = verifyReadableAudio(tempPath); !vr) {
        removeTemp();
        return tl::unexpected(vr.error());
    }

    // 3. Replace original file (backup is already safely on disk).
    std::filesystem::rename(tempPath, path, ec);
    if (ec) {
        // On Windows, rename fails if destination exists or is open; try remove + rename with rollback.
        std::error_code rmEc;
        std::filesystem::remove(path, rmEc);
        if (rmEc) {
            removeTemp();
            return makeError(ErrorCode::IoError,
                             "cannot replace original file (may be in use): " + rmEc.message());
        }
        ec.clear();
        std::filesystem::rename(tempPath, path, ec);
        if (ec) {
            std::error_code restoreEc;
            std::filesystem::copy_file(backupPath, path, std::filesystem::copy_options::overwrite_existing,
                                       restoreEc);
            removeTemp();
            return makeError(ErrorCode::IoError,
                             "replace failed (original restored from backup): " + ec.message());
        }
    }

    TagWriteResult res;
    res.backupPath = backupPath;
    res.updatedFields = updatedFields;
    return res;
}

} // namespace opus::audio
