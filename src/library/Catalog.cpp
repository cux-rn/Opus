// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/library/Catalog.h"

#include "opus/audio/ContainerPluginRegistry.h"
#include "opus/audio/Tags.h"
#include "opus/library/ChartSetAnalyzer.h"
#include "opus/sources/CueSheetParser.h"
#include "opus/sources/GeometryDashMetadata.h"
#include "opus/sources/OsuFileParser.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <map>
#include <string_view>
#include <system_error>
#include <unordered_set>

namespace opus::library {

namespace {

std::filesystem::path fromUtf8(const std::string& text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

std::string toUtf8(const std::filesystem::path& path) {
    const std::u8string u8 = path.u8string();
    return {u8.begin(), u8.end()};
}

/// Leading and trailing white space only (chart metadata often carries a stray space; a leading
/// underscore can be part of a name and stays).
std::string trimSpaces(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) {
        return {};
    }
    const auto last = text.find_last_not_of(" \t\r\n");
    return std::string(text.substr(first, last - first + 1));
}

bool isFile(const std::filesystem::path& path) {
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec);
}

std::int64_t fileTimeSeconds(const std::filesystem::path& path) {
    std::error_code ec;
    const auto ft = std::filesystem::last_write_time(path, ec);
    if (ec) {
        return 0;
    }
    const auto sys = std::chrono::clock_cast<std::chrono::system_clock>(ft);
    return std::chrono::duration_cast<std::chrono::seconds>(sys.time_since_epoch()).count();
}

std::int64_t fileSizeBytes(const std::filesystem::path& path) {
    std::error_code ec;
    const auto sz = std::filesystem::file_size(path, ec);
    return ec ? 0 : static_cast<std::int64_t>(sz);
}

std::string normalizePathKey(const std::filesystem::path& path) {
    std::string utf8 = toUtf8(path);
    for (char& c : utf8) {
        if (c == '\\') {
            c = '/';
        } else if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return utf8;
}

std::string normalizeRelKey(std::string_view name) {
    std::string out;
    out.reserve(name.size());
    for (const char c : name) {
        if (c == '\\') {
            out.push_back('/');
        } else if (c >= 'A' && c <= 'Z') {
            out.push_back(static_cast<char>(c - 'A' + 'a'));
        } else {
            out.push_back(c);
        }
    }
    while (!out.empty() && out.front() == '/') {
        out.erase(out.begin());
    }
    return out;
}

std::filesystem::path resolveSetFile(const sources::ChartSet& set, const std::string& relName) {
    if (!set.fileOverrides.empty()) {
        const auto it = set.fileOverrides.find(normalizeRelKey(relName));
        if (it != set.fileOverrides.end()) {
            return it->second;
        }
        return {};
    }
    return set.folder / fromUtf8(relName);
}

std::string trimmed(std::string_view text) {
    const auto first = text.find_first_not_of(" \t_");
    if (first == std::string_view::npos) {
        return {};
    }
    const auto last = text.find_last_not_of(" \t_");
    return std::string(text.substr(first, last - first + 1));
}

/// A folder's cover image, looked up once per folder.
class CoverFinder {
public:
    std::filesystem::path find(const std::filesystem::path& folder) {
        const auto [it, inserted] = m_cache.try_emplace(folder);
        if (inserted) {
            static constexpr std::array<std::string_view, 8> kNames{"cover.jpg",  "cover.png", "folder.jpg",
                                                                    "folder.png", "front.jpg", "front.png",
                                                                    "album.jpg",  "Cover.jpg"};
            for (const std::string_view name : kNames) {
                const auto candidate = folder / std::filesystem::path(name);
                if (isFile(candidate)) {
                    it->second = candidate;
                    break;
                }
            }
        }
        return it->second;
    }

private:
    std::map<std::filesystem::path, std::filesystem::path> m_cache;
};

} // namespace

bool isAudioExtension(const std::filesystem::path& extension) {
    static constexpr std::array<std::string_view, 16> kExtensions{
        ".mp3", ".flac", ".ogg", ".opus", ".m4a", ".aac", ".wav", ".wv",
        ".ape", ".aiff", ".aif", ".tta",  ".mpc", ".wma", ".dsf", ".dff"};
    std::string ext = toUtf8(extension);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (std::find(kExtensions.begin(), kExtensions.end(), ext) != kExtensions.end()) {
        return true;
    }
    return audio::ContainerPluginRegistry::instance().hasExtension(ext);
}

bool isPackPlaceholder(const AnalyzedTrack& track, const std::filesystem::path& audioPath) {
    if (!track.fromPack) {
        return false;
    }
    if (!isFile(audioPath)) {
        return true; // Pack difficulty points at a missing placeholder audio (e.g. ".mp3" /
                     // "Placeholder.mp3").
    }
    auto lowerAscii = [](std::string_view s) {
        std::string out(s);
        std::transform(out.begin(), out.end(), out.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return out;
    };
    const std::string stem =
        lowerAscii(toUtf8(!track.audioFile.empty() ? fromUtf8(track.audioFile).stem() : audioPath.stem()));
    if (stem.empty() || stem == "delete" || stem == "placeholder" || stem == "null" ||
        stem.find("delete upon download") != std::string::npos ||
        stem.find("delete_upon_download") != std::string::npos ||
        stem.find("deleteupondownload") != std::string::npos ||
        stem.find("deletethis") != std::string::npos || stem.find("delete_this") != std::string::npos) {
        return true;
    }
    std::string title = lowerAscii(trimSpaces(track.title));
    // Strip leading punctuation / track numbers like "- Delete" or "00.delete upon download".
    while (!title.empty() &&
           (title.front() == '-' || title.front() == '_' || title.front() == '.' || title.front() == ' ' ||
            std::isdigit(static_cast<unsigned char>(title.front())))) {
        title.erase(title.begin());
    }
    return title == "delete" || title == "delete..." || title == "delete it" || title == "zdelete" ||
           title.find("delete upon download") != std::string::npos ||
           title.find("deleteupondownload") != std::string::npos ||
           title.find("delete after download") != std::string::npos ||
           title.find("delete this") != std::string::npos || title.find("delete_this") != std::string::npos ||
           title.find("need delete") != std::string::npos;
}

std::vector<Song> songsFromChartSets(const std::vector<sources::ChartSet>& sets,
                                     const std::atomic_bool* cancel) {
    std::vector<Song> songs;
    for (const sources::ChartSet& set : sets) {
        if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) {
            break;
        }
        const ChartSetAnalysis analysis = analyzeChartSet(set);
        std::vector<std::ptrdiff_t> songOfTrack(analysis.tracks.size(), -1);
        // Originals (and anything without a known original) first, so variants can find them.
        for (std::size_t t = 0; t < analysis.tracks.size(); ++t) {
            const AnalyzedTrack& track = analysis.tracks[t];
            if (track.kind == VersionKind::Speed && track.baseTrack) {
                continue;
            }
            const sources::Chart& chart = set.charts[track.charts.front()];
            const auto audioPath = resolveSetFile(set, track.audioFile);
            if (audioPath.empty() || isPackPlaceholder(track, audioPath)) {
                continue;
            }
            Song song;
            song.audio = audioPath;
            const std::string latinTitle = trimSpaces(track.title);
            const std::string latinArtist = trimSpaces(track.artist);
            const std::string unicodeTitle = trimSpaces(track.titleUnicode);
            const std::string unicodeArtist = trimSpaces(track.artistUnicode);
            song.title = !unicodeTitle.empty() ? unicodeTitle : latinTitle;
            song.artist = !unicodeArtist.empty() ? unicodeArtist : latinArtist;
            if (song.title != latinTitle) {
                song.altTitle = latinTitle;
            }
            if (song.artist != latinArtist) {
                song.altArtist = latinArtist;
            }
            if (track.fromPack && !track.packTitle.empty()) {
                const std::string packName = trimSpaces(track.packTitle);
                if (!packName.empty() && packName != song.title) {
                    song.album = packName;
                }
            }
            song.source = chart.format == sources::ChartFormat::Malody      ? SongSource::Malody
                          : chart.format == sources::ChartFormat::StepMania ? SongSource::StepMania
                          : chart.format == sources::ChartFormat::Quaver    ? SongSource::Quaver
                          : chart.format == sources::ChartFormat::Taiko     ? SongSource::Taiko
                          : !set.fileOverrides.empty()                      ? SongSource::OsuLazer
                                                                            : SongSource::Osu;
            song.mapper = chart.creator;
            song.bpm = track.mainBpm;
            if (chart.format == sources::ChartFormat::Osu) {
                song.gameMode = chart.mode;
                song.previewTimeMs = chart.previewTimeMs;
                song.originSource = trimSpaces(chart.source);
                song.beatmapTags = trimSpaces(chart.tags);
            }
            song.addedAt = fileTimeSeconds(song.audio);
            song.fileMtime = song.addedAt;
            song.fileSize = fileSizeBytes(song.audio);
            bool storyboardHasInlineEvents = false;
            bool storyboardIsOsu = false;
            for (const std::size_t c : track.charts) {
                const sources::Chart& candidate = set.charts[c];
                if (song.video.empty() && !candidate.video.empty()) {
                    const auto videoFile = resolveSetFile(set, candidate.video);
                    if (!videoFile.empty() && isFile(videoFile)) {
                        song.video = videoFile;
                        song.videoOffsetMs = candidate.videoOffsetMs;
                        song.hasVideo = true;
                    }
                }
                if ((candidate.hasStoryboardEvents || set.hasOsbFile) && !candidate.file.empty()) {
                    const bool candIsOsu = candidate.format == sources::ChartFormat::Osu ||
                                           candidate.format == sources::ChartFormat::Taiko;
                    const bool betterChoice =
                        song.storyboard.empty() || (candIsOsu && !storyboardIsOsu) ||
                        (candIsOsu && candidate.hasStoryboardEvents && !storyboardHasInlineEvents);
                    if (betterChoice) {
                        song.storyboard = candidate.file;
                        song.hasStoryboard = true;
                        storyboardIsOsu = candIsOsu;
                        storyboardHasInlineEvents = candidate.hasStoryboardEvents;
                    }
                }
                if (candidate.durationSeconds > song.durationSeconds) {
                    song.durationSeconds = candidate.durationSeconds;
                }
                if (!candidate.md5.empty()) {
                    song.beatmapHashes.push_back(candidate.md5);
                }
                if (song.previewTimeMs < 0 && candidate.previewTimeMs >= 0) {
                    song.previewTimeMs = candidate.previewTimeMs;
                }
                if (song.originSource.empty() && !candidate.source.empty()) {
                    song.originSource = trimSpaces(candidate.source);
                }
                if (song.beatmapTags.empty() && !candidate.tags.empty()) {
                    song.beatmapTags = trimSpaces(candidate.tags);
                }
                if (song.artwork.empty() && !candidate.background.empty()) {
                    const auto image = resolveSetFile(set, candidate.background);
                    if (!image.empty() && isFile(image)) {
                        song.artwork = image;
                    }
                }
            }
            if (song.hasStoryboard && !song.storyboard.empty() &&
                !sources::storyboardHasPlayableAsset(song.storyboard, set.folder, set.fileOverrides)) {
                song.storyboard.clear();
                song.hasStoryboard = false;
            }
            if (song.video.empty() && !set.osbVideo.empty()) {
                const auto videoFile = resolveSetFile(set, set.osbVideo);
                if (!videoFile.empty() && isFile(videoFile)) {
                    song.video = videoFile;
                    song.videoOffsetMs = set.osbVideoOffsetMs;
                    song.hasVideo = true;
                }
            }
            songOfTrack[t] = static_cast<std::ptrdiff_t>(songs.size());
            songs.push_back(std::move(song));
        }
        for (const AnalyzedTrack& track : analysis.tracks) {
            if (track.kind == VersionKind::Speed && track.baseTrack) {
                const std::ptrdiff_t base = songOfTrack[*track.baseTrack];
                if (base >= 0) {
                    Song& baseSong = songs[static_cast<std::size_t>(base)];
                    ++baseSong.speedVersions;
                    for (const std::size_t c : track.charts) {
                        if (!set.charts[c].md5.empty()) {
                            baseSong.beatmapHashes.push_back(set.charts[c].md5);
                        }
                    }
                }
            }
        }
    }
    return songs;
}

std::vector<Song> scanMusicFolder(const std::filesystem::path& root, const std::atomic_bool* cancel) {
    return scanMusicFolderIncremental(root, {}, cancel);
}

std::vector<Song>
scanMusicFolderIncremental(const std::filesystem::path& root,
                           const std::unordered_map<std::string, CachedMusicFile>& previousByNormPath,
                           const std::atomic_bool* cancel) {
    std::vector<Song> songs;
    const bool isGdFolder = sources::isGeometryDashFolder(root);
    CoverFinder covers;
    std::vector<std::filesystem::path> audioFiles;
    std::vector<std::filesystem::path> cueFiles;

    std::error_code ec;
    const auto options = std::filesystem::directory_options::skip_permission_denied;
    for (auto it = std::filesystem::recursive_directory_iterator(root, options, ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) {
            return songs;
        }
        const std::filesystem::directory_entry& entry = *it;
        std::error_code typeError;
        if (!entry.is_regular_file(typeError)) {
            continue;
        }
        std::string ext = toUtf8(entry.path().extension());
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (ext == ".cue") {
            cueFiles.push_back(entry.path());
        } else if (isAudioExtension(entry.path().extension())) {
            audioFiles.push_back(entry.path());
        }
    }

    // Expand .cue sheets referencing real single-file lossless images in the same folder, and mark
    // those backing images so they are not duplicated as one giant unsplit track.
    std::unordered_set<std::string> cueCoveredAudio;
    for (const std::filesystem::path& cuePath : cueFiles) {
        if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) {
            return songs;
        }
        const auto sheet = sources::parseCueSheetFile(cuePath);
        if (!sheet) {
            continue;
        }
        const std::filesystem::path dir = cuePath.parent_path();
        std::map<std::filesystem::path, std::pair<double, bool>> imageMeta; // path -> (duration, embeddedArt)
        bool addedAny = false;
        for (const sources::CueTrack& ct : sheet->tracks) {
            if (ct.file.empty()) {
                continue;
            }
            const std::filesystem::path audioPath = dir / fromUtf8(ct.file);
            if (!isFile(audioPath)) {
                continue;
            }
            auto [it, inserted] = imageMeta.try_emplace(audioPath, 0.0, false);
            if (inserted) {
                if (auto tags = audio::readTags(audioPath)) {
                    it->second = {tags->durationSeconds, tags->hasPicture};
                }
            }
            Song song;
            song.audio = audioPath;
            song.source = SongSource::Folder;
            song.title = trimSpaces(!ct.title.empty() ? ct.title : ("Track " + std::to_string(ct.number)));
            song.artist = trimSpaces(!ct.performer.empty() ? ct.performer : sheet->performer);
            song.album = trimSpaces(sheet->title);
            song.trackNumber = ct.number;
            song.cueStartSeconds = ct.startSeconds;
            song.cueEndSeconds = ct.endSeconds;
            if (ct.endSeconds > ct.startSeconds) {
                song.durationSeconds = ct.endSeconds - ct.startSeconds;
            } else if (it->second.first > ct.startSeconds) {
                song.durationSeconds = it->second.first - ct.startSeconds;
            }
            song.embeddedArtwork = it->second.second;
            song.artwork = covers.find(dir);
            song.addedAt = fileTimeSeconds(audioPath);
            song.fileMtime = song.addedAt;
            song.fileSize = fileSizeBytes(audioPath);
            songs.push_back(std::move(song));
            addedAny = true;
        }
        if (addedAny) {
            for (const auto& [audioPath, _] : imageMeta) {
                cueCoveredAudio.insert(normalizePathKey(audioPath));
            }
        }
    }

    for (const std::filesystem::path& audioPath : audioFiles) {
        if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) {
            break;
        }
        const std::string key = normalizePathKey(audioPath);
        if (cueCoveredAudio.contains(key)) {
            continue;
        }
        const std::string stem = toUtf8(audioPath.stem());
        const std::string ext = toUtf8(audioPath.extension());
        if (isGdFolder && sources::isGeometryDashSfxFile(stem, ext)) {
            continue;
        }

        const std::int64_t mtime = fileTimeSeconds(audioPath);
        const std::int64_t size = fileSizeBytes(audioPath);
        if (!previousByNormPath.empty() && mtime != 0 && size > 0) {
            if (const auto found = previousByNormPath.find(key);
                found != previousByNormPath.end() && found->second.mtime == mtime &&
                found->second.size == size && found->second.song.durationSeconds > 0.0) {
                songs.push_back(found->second.song);
                continue;
            }
        }

        const auto tags = audio::readTags(audioPath);
        const std::filesystem::path cover = covers.find(audioPath.parent_path());

        // 1. Expand embedded CUESHEET tag (e.g. FLAC Vorbis Comment / WavPack APEv2) into logical tracks.
        if (tags && !tags->cuesheet.empty()) {
            if (const auto sheet = sources::parseCueSheetText(tags->cuesheet);
                sheet && sheet->tracks.size() >= 2) {
                const std::string fallbackAlbum =
                    trimSpaces(!sheet->title.empty() ? sheet->title : tags->album);
                const std::string fallbackArtist = trimSpaces(
                    !sheet->performer.empty() ? sheet->performer
                                              : (!tags->artist.empty() ? tags->artist : tags->albumArtist));
                for (const sources::CueTrack& ct : sheet->tracks) {
                    Song song;
                    song.audio = audioPath;
                    song.source = SongSource::Folder;
                    song.title =
                        trimSpaces(!ct.title.empty() ? ct.title : ("Track " + std::to_string(ct.number)));
                    song.artist = trimSpaces(!ct.performer.empty() ? ct.performer : fallbackArtist);
                    song.album = fallbackAlbum;
                    song.trackNumber = ct.number;
                    song.discNumber = tags->discNumber;
                    song.cueStartSeconds = ct.startSeconds;
                    song.cueEndSeconds = ct.endSeconds;
                    if (ct.endSeconds > ct.startSeconds) {
                        song.durationSeconds = ct.endSeconds - ct.startSeconds;
                    } else if (tags->durationSeconds > ct.startSeconds) {
                        song.durationSeconds = tags->durationSeconds - ct.startSeconds;
                    }
                    song.embeddedArtwork = tags->hasPicture;
                    song.artwork = cover;
                    song.addedAt = mtime;
                    song.fileMtime = mtime;
                    song.fileSize = size;
                    songs.push_back(std::move(song));
                }
                continue;
            }
        }

        // 2. Expand embedded container chapters (e.g. FLAC binary CUESHEET block / MKA / M4B).
        if (tags && tags->chapters.size() >= 2) {
            const std::string album = trimSpaces(
                !tags->album.empty() ? tags->album
                                     : (!tags->title.empty() ? tags->title : toUtf8(audioPath.stem())));
            const std::string artist = trimSpaces(!tags->artist.empty() ? tags->artist : tags->albumArtist);
            for (std::size_t idx = 0; idx < tags->chapters.size(); ++idx) {
                const audio::TrackChapter& ch = tags->chapters[idx];
                Song song;
                song.audio = audioPath;
                song.source = SongSource::Folder;
                song.title = trimSpaces(!ch.title.empty() ? ch.title : ("Track " + std::to_string(idx + 1)));
                song.artist = artist;
                song.album = album;
                song.trackNumber = static_cast<int>(idx + 1);
                song.discNumber = tags->discNumber;
                song.cueStartSeconds = ch.startSeconds;
                song.cueEndSeconds = ch.endSeconds;
                if (ch.endSeconds > ch.startSeconds) {
                    song.durationSeconds = ch.endSeconds - ch.startSeconds;
                } else if (tags->durationSeconds > ch.startSeconds) {
                    song.durationSeconds = tags->durationSeconds - ch.startSeconds;
                }
                song.embeddedArtwork = tags->hasPicture;
                song.artwork = cover;
                song.addedAt = mtime;
                song.fileMtime = mtime;
                song.fileSize = size;
                songs.push_back(std::move(song));
            }
            continue;
        }

        Song song;
        song.audio = audioPath;
        song.source = isGdFolder ? SongSource::GeometryDash : SongSource::Folder;
        if (tags) {
            song.title = trimSpaces(tags->title);
            song.artist = trimSpaces(!tags->artist.empty() ? tags->artist : tags->albumArtist);
            song.album = trimSpaces(tags->album);
            song.trackNumber = tags->trackNumber;
            song.discNumber = tags->discNumber;
            song.durationSeconds = tags->durationSeconds;
            song.embeddedArtwork = tags->hasPicture;
        }
        song.addedAt = mtime;
        song.fileMtime = mtime;
        song.fileSize = size;
        if (isGdFolder) {
            if (const auto gdInfo = sources::lookupGeometryDashTrack(stem)) {
                if (song.title.empty()) {
                    song.title = gdInfo->title;
                }
                if (song.artist.empty() && !gdInfo->artist.empty()) {
                    song.artist = gdInfo->artist;
                }
                if (song.album.empty() && !gdInfo->album.empty()) {
                    song.album = gdInfo->album;
                }
                if (song.trackNumber == 0 && gdInfo->trackNumber > 0) {
                    song.trackNumber = gdInfo->trackNumber;
                }
            }
        }
        if (song.title.empty() || song.artist.empty() || song.trackNumber == 0 || song.discNumber == 0) {
            const FilenameTags inferred = inferTagsFromFilename(stem);
            if (song.title.empty()) {
                song.title = !inferred.title.empty() ? inferred.title : stem;
            }
            if (song.artist.empty() && !inferred.artist.empty()) {
                song.artist = inferred.artist;
            }
            if (song.trackNumber == 0 && inferred.trackNumber > 0) {
                song.trackNumber = inferred.trackNumber;
            }
            if (song.discNumber == 0 && inferred.discNumber > 0) {
                song.discNumber = inferred.discNumber;
            }
        }
        song.artwork = cover;
        songs.push_back(std::move(song));
    }
    return songs;
}

namespace {

bool isAsciiDigit(char c) noexcept {
    return c >= '0' && c <= '9';
}

bool isAsciiSpace(char c) noexcept {
    return c == ' ' || c == '\t';
}

/// Finds the first artist-title separator (" - ", " – ", " — ") and returns its offset and byte length.
std::pair<std::size_t, std::size_t> findArtistTitleSeparator(std::string_view s) noexcept {
    static constexpr std::string_view kSeps[] = {
        " - ",
        " \xE2\x80\x93 ", // en-dash
        " \xE2\x80\x94 ", // em-dash
    };
    std::size_t bestPos = std::string_view::npos;
    std::size_t bestLen = 0;
    for (const std::string_view sep : kSeps) {
        if (const std::size_t pos = s.find(sep); pos != std::string_view::npos && pos < bestPos) {
            bestPos = pos;
            bestLen = sep.size();
        }
    }
    return {bestPos, bestLen};
}

} // namespace

FilenameTags inferTagsFromFilename(std::string_view stem) {
    FilenameTags out;
    std::string_view s = stem;
    while (!s.empty() && isAsciiSpace(s.front())) {
        s.remove_prefix(1);
    }
    while (!s.empty() && isAsciiSpace(s.back())) {
        s.remove_suffix(1);
    }
    if (s.empty()) {
        return out;
    }

    // 1. Optional leading "D-TT" disc+track prefix (e.g. "1-03. Artist - Title", "2-12 Song").
    if (s.size() >= 5 && isAsciiDigit(s[0]) && s[0] != '0' && s[1] == '-' && isAsciiDigit(s[2]) &&
        isAsciiDigit(s[3])) {
        std::size_t pos = 4;
        if (pos < s.size() && isAsciiDigit(s[pos])) {
            ++pos;
        }
        std::size_t rest = pos;
        bool validSep = false;
        if (rest < s.size() && (s[rest] == '.' || s[rest] == ')')) {
            ++rest;
            while (rest < s.size() && isAsciiSpace(s[rest])) {
                ++rest;
            }
            validSep = rest < s.size();
        } else if (rest + 2 < s.size() && s.substr(rest, 3) == " - ") {
            rest += 3;
            while (rest < s.size() && isAsciiSpace(s[rest])) {
                ++rest;
            }
            validSep = rest < s.size();
        } else if (rest < s.size() && isAsciiSpace(s[rest])) {
            while (rest < s.size() && isAsciiSpace(s[rest])) {
                ++rest;
            }
            validSep = rest < s.size();
        }
        if (validSep) {
            int track = 0;
            for (std::size_t i = 2; i < pos; ++i) {
                track = track * 10 + (s[i] - '0');
            }
            if (track > 0) {
                out.discNumber = s[0] - '0';
                out.trackNumber = track;
                s.remove_prefix(rest);
            }
        }
    }

    // 2. Otherwise optional leading track number ("01. ", "03 - ", "12) ", or "01 Title" / "12 Artist -
    // Title").
    if (out.trackNumber == 0) {
        std::size_t digits = 0;
        while (digits < s.size() && isAsciiDigit(s[digits]) && digits < 4) {
            ++digits;
        }
        if (digits >= 1 && digits <= 3 && digits < s.size()) {
            int track = 0;
            for (std::size_t i = 0; i < digits; ++i) {
                track = track * 10 + (s[i] - '0');
            }
            std::size_t rest = digits;
            bool matched = false;
            if (track > 0) {
                if ((s[rest] == '.' || s[rest] == ')') && rest + 1 < s.size() && isAsciiSpace(s[rest + 1])) {
                    rest += 2;
                    while (rest < s.size() && isAsciiSpace(s[rest])) {
                        ++rest;
                    }
                    matched = rest < s.size();
                } else if (rest + 2 < s.size() && s.substr(rest, 3) == " - ") {
                    rest += 3;
                    while (rest < s.size() && isAsciiSpace(s[rest])) {
                        ++rest;
                    }
                    matched = rest < s.size();
                } else if (digits == 2 && isAsciiSpace(s[rest])) {
                    while (rest < s.size() && isAsciiSpace(s[rest])) {
                        ++rest;
                    }
                    if (rest < s.size()) {
                        const bool leadingZero = s[0] == '0';
                        const auto [sepPos, sepLen] = findArtistTitleSeparator(s.substr(rest));
                        matched = leadingZero || (sepPos != std::string_view::npos && sepLen > 0);
                    }
                }
            }
            if (matched) {
                out.trackNumber = track;
                s.remove_prefix(rest);
            }
        }
    }

    // 3. Split "Artist - Title" (supporting hyphen, en-dash, and em-dash).
    const auto [sepPos, sepLen] = findArtistTitleSeparator(s);
    if (sepPos != std::string_view::npos && sepLen > 0) {
        const std::string artist = trimmed(s.substr(0, sepPos));
        const std::string title = trimmed(s.substr(sepPos + sepLen));
        if (!artist.empty() && !title.empty()) {
            out.artist = artist;
            out.title = title;
            return out;
        }
    }

    out.title = trimmed(s);
    return out;
}

} // namespace opus::library
