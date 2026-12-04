// SPDX-License-Identifier: GPL-3.0-or-later
#include "FfmpegUtil.h"
#include "opus/audio/Tags.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/dict.h>
}

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string_view>

namespace opus::audio {

namespace {

using Container = ffmpeg::OpenedInput;

Result<Container> openContainer(const std::filesystem::path& path) {
    // Header only: no avformat_find_stream_info(), which would decode packets.
    return ffmpeg::openLocalInput(path);
}

/// Container tags first; Ogg and FLAC keep their Vorbis comments on the stream instead.
std::string tag(const AVFormatContext* container, const char* key) {
    if (const AVDictionaryEntry* e = av_dict_get(container->metadata, key, nullptr, 0)) {
        return e->value;
    }
    for (unsigned i = 0; i < container->nb_streams; ++i) {
        if (const AVDictionaryEntry* e = av_dict_get(container->streams[i]->metadata, key, nullptr, 0)) {
            return e->value;
        }
    }
    return {};
}

/// "3/12" or "3" -> 3.
int leadingNumber(const std::string& text) {
    return text.empty() ? 0 : std::atoi(text.c_str());
}

const AVStream* attachedPicture(const AVFormatContext* container) {
    for (unsigned i = 0; i < container->nb_streams; ++i) {
        const AVStream* s = container->streams[i];
        if ((s->disposition & AV_DISPOSITION_ATTACHED_PIC) != 0 && s->attached_pic.size > 0) {
            return s;
        }
    }
    return nullptr;
}

double extractDurationSeconds(const AVFormatContext* container) {
    if (container == nullptr) {
        return 0.0;
    }
    if (container->duration > 0) {
        const double sec = static_cast<double>(container->duration) / AV_TIME_BASE;
        if (sec > 0.0 && std::isfinite(sec)) {
            return sec;
        }
    }
    for (unsigned i = 0; i < container->nb_streams; ++i) {
        const AVStream* s = container->streams[i];
        if (s != nullptr && s->codecpar != nullptr && s->codecpar->codec_type == AVMEDIA_TYPE_AUDIO &&
            s->duration > 0 && s->time_base.den > 0) {
            const double sec = static_cast<double>(s->duration) * av_q2d(s->time_base);
            if (sec > 0.0 && std::isfinite(sec)) {
                return sec;
            }
        }
    }
    return 0.0;
}

} // namespace

Result<TrackTags> readTags(const std::filesystem::path& path) {
    auto container = openContainer(path);
    if (!container) {
        return tl::unexpected(container.error());
    }
    AVFormatContext* c = container->get();
    TrackTags tags;
    tags.title = tag(c, "title");
    tags.artist = tag(c, "artist");
    tags.album = tag(c, "album");
    tags.albumArtist = tag(c, "album_artist");
    tags.trackNumber = leadingNumber(tag(c, "track"));
    tags.discNumber = leadingNumber(tag(c, "disc"));
    tags.durationSeconds = extractDurationSeconds(c);
    tags.hasPicture = attachedPicture(c) != nullptr;
    if (const ContainerMetadata* cm = container->containerMetadata(); cm != nullptr) {
        if (tags.title.empty() && !cm->title.empty()) {
            tags.title = cm->title;
        }
        if (tags.artist.empty() && !cm->artist.empty()) {
            tags.artist = cm->artist;
        }
        if (tags.album.empty() && !cm->album.empty()) {
            tags.album = cm->album;
        }
        if (tags.durationSeconds <= 0.0 && cm->durationSeconds > 0.0) {
            tags.durationSeconds = cm->durationSeconds;
        }
        if (cm->hasCover) {
            tags.hasPicture = true;
        }
    }
    // MP3 without Xing/VBRI headers and some Ogg containers leave duration unset until stream info
    // is probed; fall back to avformat_find_stream_info() only when duration is still missing.
    if (tags.durationSeconds <= 0.0) {
        avformat_find_stream_info(c, nullptr);
        tags.durationSeconds = extractDurationSeconds(c);
    }
    tags.cuesheet = tag(c, "cuesheet");
    if (c->nb_chapters >= 2) {
        tags.chapters.reserve(c->nb_chapters);
        for (unsigned i = 0; i < c->nb_chapters; ++i) {
            const AVChapter* ch = c->chapters[i];
            if (ch == nullptr || ch->time_base.den <= 0) {
                continue;
            }
            const double tb = static_cast<double>(ch->time_base.num) / static_cast<double>(ch->time_base.den);
            TrackChapter tc;
            tc.startSeconds = std::max(0.0, static_cast<double>(ch->start) * tb);
            tc.endSeconds = ch->end > ch->start ? static_cast<double>(ch->end) * tb : -1.0;
            if (const AVDictionaryEntry* t = av_dict_get(ch->metadata, "title", nullptr, 0);
                t != nullptr && t->value != nullptr) {
                tc.title = t->value;
            }
            tags.chapters.push_back(std::move(tc));
        }
    }
    return tags;
}

Result<std::vector<std::uint8_t>> readEmbeddedPicture(const std::filesystem::path& path) {
    if (ContainerPluginRegistry::instance().hasExtensionForPath(path)) {
        if (auto pluginCover = ContainerPluginRegistry::instance().readCoverFast(path);
            pluginCover && !pluginCover->empty()) {
            return pluginCover;
        }
    }
    auto container = openContainer(path);
    if (!container) {
        return tl::unexpected(container.error());
    }
    const AVStream* picture = attachedPicture(container->get());
    if (picture == nullptr) {
        return makeError(ErrorCode::NotFound, "no embedded picture");
    }
    const AVPacket& p = picture->attached_pic;
    return std::vector<std::uint8_t>(p.data, p.data + p.size);
}

namespace {

bool isLyricsKey(std::string_view key) noexcept {
    std::string lower;
    lower.reserve(key.size());
    for (const char c : key) {
        lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return lower == "lyrics" || lower.starts_with("lyrics-") || lower.starts_with("lyrics_") ||
           lower == "unsyncedlyrics" || lower.starts_with("unsyncedlyrics-") || lower == "lyric";
}

std::string findLyricsInDict(const AVDictionary* dict) {
    if (dict == nullptr) {
        return {};
    }
    const AVDictionaryEntry* entry = nullptr;
    while ((entry = av_dict_iterate(dict, entry)) != nullptr) {
        if (entry->key != nullptr && entry->value != nullptr && entry->value[0] != '\0' &&
            isLyricsKey(entry->key)) {
            return entry->value;
        }
    }
    return {};
}

} // namespace

Result<std::string> readEmbeddedLyrics(const std::filesystem::path& path) {
    auto container = openContainer(path);
    if (!container) {
        return tl::unexpected(container.error());
    }
    const AVFormatContext* c = container->get();
    if (std::string text = findLyricsInDict(c->metadata); !text.empty()) {
        return text;
    }
    for (unsigned i = 0; i < c->nb_streams; ++i) {
        if (std::string text = findLyricsInDict(c->streams[i]->metadata); !text.empty()) {
            return text;
        }
    }
    return makeError(ErrorCode::NotFound, "no embedded lyrics");
}

namespace {

std::optional<double> parseGainDb(const std::string& raw) {
    if (raw.empty()) {
        return std::nullopt;
    }
    char* end = nullptr;
    const double v = std::strtod(raw.c_str(), &end);
    if (end == raw.c_str() || !std::isfinite(v)) {
        return std::nullopt;
    }
    return std::clamp(v, -24.0, 24.0);
}

std::optional<double> parsePeak(const std::string& raw) {
    if (raw.empty()) {
        return std::nullopt;
    }
    char* end = nullptr;
    const double v = std::strtod(raw.c_str(), &end);
    if (end == raw.c_str() || !std::isfinite(v) || v <= 0.0) {
        return std::nullopt;
    }
    return std::clamp(v, 0.0, 4.0);
}

std::optional<double> parseR128GainDb(const std::string& raw) {
    if (raw.empty()) {
        return std::nullopt;
    }
    char* end = nullptr;
    const long q78 = std::strtol(raw.c_str(), &end, 10);
    if (end == raw.c_str()) {
        return std::nullopt;
    }
    // RFC 7845 R128_TRACK_GAIN is Q7.8 fixed-point dB referenced to -23 LUFS; shift +5 dB to match
    // ReplayGain's -18 LUFS reference.
    return std::clamp(static_cast<double>(q78) / 256.0 + 5.0, -24.0, 24.0);
}

ReplayGainInfo extractReplayGain(const AVFormatContext* c) {
    ReplayGainInfo rg;
    rg.trackGainDb = parseGainDb(tag(c, "replaygain_track_gain"));
    if (!rg.trackGainDb) {
        rg.trackGainDb = parseR128GainDb(tag(c, "r128_track_gain"));
    }
    rg.trackPeak = parsePeak(tag(c, "replaygain_track_peak"));
    rg.albumGainDb = parseGainDb(tag(c, "replaygain_album_gain"));
    if (!rg.albumGainDb) {
        rg.albumGainDb = parseR128GainDb(tag(c, "r128_album_gain"));
    }
    rg.albumPeak = parsePeak(tag(c, "replaygain_album_peak"));
    return rg;
}

bool isLosslessCodec(AVCodecID id) {
    if (ffmpeg::isDsdCodec(id)) {
        return true;
    }
    switch (id) {
    case AV_CODEC_ID_FLAC:
    case AV_CODEC_ID_ALAC:
    case AV_CODEC_ID_WAVPACK:
    case AV_CODEC_ID_APE:
    case AV_CODEC_ID_TTA:
    case AV_CODEC_ID_MLP:
    case AV_CODEC_ID_TRUEHD:
    case AV_CODEC_ID_PCM_S16LE:
    case AV_CODEC_ID_PCM_S16BE:
    case AV_CODEC_ID_PCM_S24LE:
    case AV_CODEC_ID_PCM_S24BE:
    case AV_CODEC_ID_PCM_S32LE:
    case AV_CODEC_ID_PCM_S32BE:
    case AV_CODEC_ID_PCM_F32LE:
    case AV_CODEC_ID_PCM_F64LE:
        return true;
    default:
        return false;
    }
}

void collectTags(const AVDictionary* dict, std::vector<std::pair<std::string, std::string>>& out) {
    if (dict == nullptr) {
        return;
    }
    const AVDictionaryEntry* e = nullptr;
    while ((e = av_dict_iterate(dict, e)) != nullptr) {
        if (e->key == nullptr || e->value == nullptr || e->value[0] == '\0') {
            continue;
        }
        if (isLyricsKey(e->key)) {
            continue; // skip multi-kilobyte embedded lyrics in tag table
        }
        const bool exists =
            std::any_of(out.begin(), out.end(), [&](const auto& p) { return p.first == e->key; });
        if (!exists) {
            out.emplace_back(e->key, e->value);
        }
    }
}

} // namespace

ReplayGainInfo readReplayGain(const std::filesystem::path& path) {
    auto container = openContainer(path);
    if (!container) {
        return {};
    }
    return extractReplayGain(container->get());
}

Result<AudioFileInfo> readFileInfo(const std::filesystem::path& path) {
    auto container = openContainer(path);
    if (!container) {
        return tl::unexpected(container.error());
    }
    AVFormatContext* c = container->get();
    avformat_find_stream_info(c, nullptr);

    AudioFileInfo info;
    std::error_code ec;
    info.fileSizeBytes = std::filesystem::file_size(path, ec);
    if (ec) {
        info.fileSizeBytes = 0;
    }
    if (c->duration > 0) {
        info.durationSeconds = static_cast<double>(c->duration) / AV_TIME_BASE;
    }
    info.bitRate = c->bit_rate;

    for (unsigned i = 0; i < c->nb_streams; ++i) {
        const AVStream* s = c->streams[i];
        if (s->codecpar == nullptr || s->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) {
            continue;
        }
        const AVCodecParameters* p = s->codecpar;
        const bool isDsd = ffmpeg::isDsdCodec(p->codec_id);
        info.codec = ffmpeg::formatCodecName(p->codec_id, p->sample_rate);
        info.sampleRate = p->sample_rate;
        info.channels = p->ch_layout.nb_channels;
        info.bitsPerSample = isDsd ? 0
                                   : (p->bits_per_raw_sample > 0 ? p->bits_per_raw_sample
                                                                 : av_get_bits_per_sample(p->codec_id));
        if (p->bit_rate > 0) {
            info.bitRate = p->bit_rate;
        }
        info.lossless = isLosslessCodec(p->codec_id);
        break;
    }

    info.replayGain = extractReplayGain(c);
    collectTags(c->metadata, info.tags);
    for (unsigned i = 0; i < c->nb_streams; ++i) {
        collectTags(c->streams[i]->metadata, info.tags);
    }
    if (const ContainerMetadata* cm = container->containerMetadata(); cm != nullptr) {
        auto addIfMissing = [&](const char* key, const std::string& val) {
            if (val.empty()) {
                return;
            }
            const bool exists = std::any_of(info.tags.begin(), info.tags.end(), [&](const auto& p) {
                if (p.first.size() != std::strlen(key)) {
                    return false;
                }
                for (std::size_t i = 0; i < p.first.size(); ++i) {
                    if (std::tolower(static_cast<unsigned char>(p.first[i])) !=
                        std::tolower(static_cast<unsigned char>(key[i]))) {
                        return false;
                    }
                }
                return true;
            });
            if (!exists) {
                info.tags.emplace_back(key, val);
            }
        };
        addIfMissing("title", cm->title);
        addIfMissing("artist", cm->artist);
        addIfMissing("album", cm->album);
        if (!cm->containerName.empty()) {
            addIfMissing("container", cm->containerName);
        }
        if (info.durationSeconds <= 0.0 && cm->durationSeconds > 0.0) {
            info.durationSeconds = cm->durationSeconds;
        }
        if (info.bitRate <= 0 && cm->bitRate > 0) {
            info.bitRate = cm->bitRate;
        }
    }
    return info;
}

} // namespace opus::audio
