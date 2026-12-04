// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/sources/OsuHitsoundParser.h"

#include "opus/sources/OsuLazerScanner.h"
#include "opus/sources/Text.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <string>

namespace opus::sources {

namespace {

constexpr std::uintmax_t kMaxOsuBytes = 64ull * 1024 * 1024;
constexpr std::uintmax_t kMaxRealmBytes = 512ull * 1024 * 1024;
constexpr double kChordMergeSeconds = 0.003;
constexpr std::size_t kMaxUniqueSamples = 256;

struct TimingSampleState {
    double timeMs = 0.0;
    HitsoundSet sampleSet = HitsoundSet::Default;
    int sampleIndex = 0;
    float volume = 1.0f;
};

struct HitSampleFields {
    HitsoundSet normalSet = HitsoundSet::Default;
    HitsoundSet additionSet = HitsoundSet::Default;
    int index = 0;
    int volumePct = 0;
    std::string filename;
};

bool nthCsvField(std::string_view line, std::size_t index, std::string_view& out) {
    std::size_t start = 0;
    for (std::size_t col = 0; col <= index; ++col) {
        const std::size_t comma = line.find(',', start);
        if (col == index) {
            out = (comma == std::string_view::npos) ? line.substr(start) : line.substr(start, comma - start);
            return true;
        }
        if (comma == std::string_view::npos) {
            return false;
        }
        start = comma + 1;
    }
    return false;
}

HitsoundSet parseSampleSetName(std::string_view raw) {
    const std::string low = text::toLowerAscii(text::trim(raw));
    if (low == "soft") {
        return HitsoundSet::Soft;
    }
    if (low == "drum") {
        return HitsoundSet::Drum;
    }
    return HitsoundSet::Normal;
}

HitsoundSet parseSampleSetId(std::int64_t id) noexcept {
    switch (id) {
    case 1:
        return HitsoundSet::Normal;
    case 2:
        return HitsoundSet::Soft;
    case 3:
        return HitsoundSet::Drum;
    default:
        return HitsoundSet::Default;
    }
}

const char* sampleSetPrefix(HitsoundSet set) noexcept {
    switch (set) {
    case HitsoundSet::Soft:
        return "soft";
    case HitsoundSet::Drum:
        return "drum";
    case HitsoundSet::Default:
    case HitsoundSet::Normal:
        return "normal";
    }
    return "normal";
}

std::string_view stripQuotes(std::string_view s) {
    s = text::trim(s);
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') {
        return s.substr(1, s.size() - 2);
    }
    return s;
}

std::string normalizeRelKey(std::string_view raw) {
    std::string out = text::toLowerAscii(text::trim(raw));
    for (char& ch : out) {
        if (ch == '\\') {
            ch = '/';
        }
    }
    while (out.starts_with("./")) {
        out.erase(0, 2);
    }
    while (!out.empty() && out.front() == '/') {
        out.erase(0, 1);
    }
    return out;
}

HitSampleFields parseHitSampleField(std::string_view field, bool skipLeadingEndTime) {
    HitSampleFields out;
    field = text::trim(field);
    if (field.empty()) {
        return out;
    }
    std::size_t pos = 0;
    auto nextPart = [&field, &pos](std::string_view& part) -> bool {
        if (pos > field.size()) {
            return false;
        }
        const std::size_t colon = field.find(':', pos);
        if (colon == std::string_view::npos) {
            part = field.substr(pos);
            pos = field.size() + 1;
        } else {
            part = field.substr(pos, colon - pos);
            pos = colon + 1;
        }
        return true;
    };

    std::string_view part;
    if (skipLeadingEndTime && !nextPart(part)) {
        return out;
    }
    if (nextPart(part)) {
        if (const auto v = text::parseInt(part)) {
            out.normalSet = parseSampleSetId(*v);
        }
    }
    if (nextPart(part)) {
        if (const auto v = text::parseInt(part)) {
            out.additionSet = parseSampleSetId(*v);
        }
    }
    if (nextPart(part)) {
        if (const auto v = text::parseInt(part)) {
            out.index = static_cast<int>(std::clamp<std::int64_t>(*v, 0, 1000000));
        }
    }
    if (nextPart(part)) {
        if (const auto v = text::parseInt(part)) {
            out.volumePct = static_cast<int>(std::clamp<std::int64_t>(*v, 0, 100));
        }
    }
    if (pos <= field.size()) {
        // Remainder (which may contain colons on rare paths, though Windows forbids them) is filename.
        const std::string_view fn = stripQuotes(field.substr(pos));
        if (!fn.empty()) {
            out.filename = std::string(fn);
        }
    }
    return out;
}

TimingSampleState timingStateAt(const std::vector<TimingSampleState>& points, double timeMs,
                                HitsoundSet defaultSet) {
    TimingSampleState fallback{0.0, defaultSet, 0, 1.0f};
    if (points.empty()) {
        return fallback;
    }
    auto it = std::upper_bound(points.begin(), points.end(), timeMs,
                               [](double t, const TimingSampleState& p) { return t < p.timeMs; });
    if (it == points.begin()) {
        TimingSampleState st = points.front();
        if (st.sampleSet == HitsoundSet::Default) {
            st.sampleSet = defaultSet;
        }
        return st;
    }
    --it;
    TimingSampleState st = *it;
    if (st.sampleSet == HitsoundSet::Default) {
        st.sampleSet = defaultSet;
    }
    return st;
}

bool isHitsoundAudioExtension(std::string_view lowerExt) {
    return lowerExt == ".wav" || lowerExt == ".ogg" || lowerExt == ".mp3";
}

std::unordered_map<std::string, std::filesystem::path>
indexBeatmapAudioFiles(const std::filesystem::path& dir) {
    std::unordered_map<std::string, std::filesystem::path> files;
    std::error_code ec;
    if (dir.empty() || !std::filesystem::is_directory(dir, ec)) {
        return files;
    }
    // Index root and up to one level of subdirectories (some beatmaps store custom hitsounds in subfolders).
    std::filesystem::recursive_directory_iterator it(
        dir, std::filesystem::directory_options::skip_permission_denied, ec);
    const std::filesystem::recursive_directory_iterator end;
    for (; !ec && it != end; it.increment(ec)) {
        if (it.depth() > 2) {
            it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(ec)) {
            continue;
        }
        const std::string ext = text::toLowerAscii(text::toUtf8(it->path().extension()));
        if (!isHitsoundAudioExtension(ext)) {
            continue;
        }
        const auto rel = std::filesystem::relative(it->path(), dir, ec);
        if (ec || rel.empty()) {
            continue;
        }
        const std::string key = normalizeRelKey(text::toUtf8(rel));
        if (!key.empty()) {
            files.emplace(key, it->path());
        }
    }
    return files;
}

const std::filesystem::path*
lookupAudioInMap(const std::unordered_map<std::string, std::filesystem::path>& fileMap,
                 std::string_view relName) {
    const std::string baseKey = normalizeRelKey(relName);
    if (baseKey.empty()) {
        return nullptr;
    }
    if (const auto it = fileMap.find(baseKey); it != fileMap.end()) {
        return &it->second;
    }
    // osu! allows omitting audio extensions on custom hitsound filenames (and standard `<set>-<sound>`
    // names).
    static constexpr std::array<std::string_view, 3> kExts{".wav", ".ogg", ".mp3"};
    const std::size_t dot = baseKey.find_last_of('.');
    const std::size_t slash = baseKey.find_last_of('/');
    const bool hasExt = (dot != std::string::npos) && (slash == std::string::npos || dot > slash);
    if (!hasExt) {
        for (const std::string_view ext : kExts) {
            std::string candidate;
            candidate.reserve(baseKey.size() + ext.size());
            candidate.append(baseKey);
            candidate.append(ext);
            if (const auto it = fileMap.find(candidate); it != fileMap.end()) {
                return &it->second;
            }
        }
    } else {
        // Also try replacing extension when a beatmap references `.wav` but ships `.ogg` (common in osu!).
        const std::string stem = baseKey.substr(0, dot);
        for (const std::string_view ext : kExts) {
            std::string candidate;
            candidate.reserve(stem.size() + ext.size());
            candidate.append(stem);
            candidate.append(ext);
            if (candidate == baseKey) {
                continue;
            }
            if (const auto it = fileMap.find(candidate); it != fileMap.end()) {
                return &it->second;
            }
        }
    }
    return nullptr;
}

std::string extractAudioFilename(std::string_view osuText) {
    bool inGeneral = false;
    std::size_t pos = 0;
    while (pos < osuText.size()) {
        const std::size_t nl = osuText.find('\n', pos);
        const std::size_t end = (nl == std::string_view::npos) ? osuText.size() : nl;
        std::string_view line = text::trim(osuText.substr(pos, end - pos));
        pos = (nl == std::string_view::npos) ? osuText.size() : (nl + 1);
        if (line.empty() || line.starts_with("//")) {
            continue;
        }
        if (line.front() == '[' && line.back() == ']') {
            if (inGeneral) {
                break;
            }
            inGeneral = (text::trim(line.substr(1, line.size() - 2)) == "General");
            continue;
        }
        if (inGeneral) {
            const std::size_t colon = line.find(':');
            if (colon != std::string_view::npos && text::trim(line.substr(0, colon)) == "AudioFilename") {
                return std::string(text::trim(line.substr(colon + 1)));
            }
        }
    }
    return {};
}

bool readFileString(const std::filesystem::path& path, std::uintmax_t maxBytes, std::string& out) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        return false;
    }
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec || size == 0 || size > maxBytes) {
        return false;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return false;
    }
    out.assign(static_cast<std::size_t>(size), '\0');
    return static_cast<bool>(in.read(out.data(), static_cast<std::streamsize>(out.size())));
}

std::optional<OsuBeatmapHitsounds> tryFindOsuLazerHitsounds(const std::filesystem::path& audioPath) {
    // osu! lazer stores content-addressed files at `<lazerRoot>/files/<h[0]>/<h[0..1]>/<sha256>`.
    const auto p1 = audioPath.parent_path();
    const auto p2 = p1.parent_path();
    const auto filesDir = p2.parent_path();
    const auto lazerRoot = filesDir.parent_path();
    if (lazerRoot.empty() || text::toLowerAscii(text::toUtf8(filesDir.filename())) != "files" ||
        !isOsuLazerRoot(lazerRoot)) {
        return std::nullopt;
    }
    const std::string targetHash = text::toLowerAscii(text::toUtf8(audioPath.filename()));
    if (targetHash.size() < 4) {
        return std::nullopt;
    }

    const std::filesystem::path realmPath = lazerRoot / "client.realm";
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(realmPath, ec);
    if (ec || size == 0 || size > kMaxRealmBytes) {
        return std::nullopt;
    }
    std::ifstream in(realmPath, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    if (!in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
        return std::nullopt;
    }
    const auto parsed = parseOsuLazerRealmBytes(bytes);
    if (!parsed) {
        return std::nullopt;
    }

    for (const auto& set : *parsed) {
        std::string audioRelLower;
        for (const auto& [rel, hash] : set.files) {
            if (text::toLowerAscii(hash) == targetHash) {
                audioRelLower = normalizeRelKey(rel);
                break;
            }
        }
        if (audioRelLower.empty()) {
            continue;
        }
        const std::string audioBaseLower = [&audioRelLower]() {
            const std::size_t slash = audioRelLower.find_last_of('/');
            return slash == std::string::npos ? audioRelLower : audioRelLower.substr(slash + 1);
        }();

        std::unordered_map<std::string, std::filesystem::path> fileMap;
        std::vector<std::filesystem::path> osuPaths;
        for (const auto& [rel, hash] : set.files) {
            if (hash.size() < 2) {
                continue;
            }
            const std::string hLow = text::toLowerAscii(hash);
            const std::filesystem::path realPath =
                lazerRoot / "files" / hLow.substr(0, 1) / hLow.substr(0, 2) / hLow;
            const std::string relNorm = normalizeRelKey(rel);
            if (relNorm.ends_with(".osu")) {
                osuPaths.push_back(realPath);
            } else {
                const std::size_t dot = relNorm.find_last_of('.');
                if (dot != std::string::npos && isHitsoundAudioExtension(relNorm.substr(dot))) {
                    fileMap.emplace(relNorm, realPath);
                }
            }
        }

        OsuBeatmapHitsounds best;
        for (const auto& osuPath : osuPaths) {
            std::string contents;
            if (!readFileString(osuPath, kMaxOsuBytes, contents)) {
                continue;
            }
            const std::string af = extractAudioFilename(contents);
            if (!af.empty()) {
                const std::string afNorm = normalizeRelKey(af);
                const std::size_t slash = afNorm.find_last_of('/');
                const std::string afBase = slash == std::string::npos ? afNorm : afNorm.substr(slash + 1);
                if (afBase != audioBaseLower) {
                    continue;
                }
            }
            OsuBeatmapHitsounds resolved = resolveOsuBeatmapHitsounds(contents, fileMap);
            if (resolved.events.size() > best.events.size() ||
                (resolved.events.size() == best.events.size() && resolved.hasCustomSamples &&
                 !best.hasCustomSamples)) {
                best = std::move(resolved);
            }
        }
        return best;
    }
    return std::nullopt;
}

} // namespace

std::vector<OsuHitsoundEvent> parseOsuHitsounds(std::string_view osuText) {
    HitsoundSet generalSampleSet = HitsoundSet::Normal;
    std::vector<TimingSampleState> timingPoints;
    struct RawHit {
        double timeMs = 0.0;
        std::uint8_t mask = kHitSoundNormal;
        float explicitVolume = -1.0f; ///< >= 0 when overridden by hitSample or `[Events]` Sample.
        HitsoundSet normalSet = HitsoundSet::Default;
        HitsoundSet additionSet = HitsoundSet::Default;
        int sampleIndex = 0; ///< 0 = inherit from active TimingPoint.
        std::string customFilename;
    };
    std::vector<RawHit> rawHits;

    enum class Section {
        None,
        General,
        Events,
        TimingPoints,
        HitObjects,
        Other
    };
    Section section = Section::None;

    std::size_t pos = 0;
    while (pos < osuText.size()) {
        const std::size_t nl = osuText.find('\n', pos);
        const std::size_t end = (nl == std::string_view::npos) ? osuText.size() : nl;
        std::string_view line = text::trim(osuText.substr(pos, end - pos));
        pos = (nl == std::string_view::npos) ? osuText.size() : (nl + 1);

        if (line.empty() || line.starts_with("//")) {
            continue;
        }
        if (line.front() == '[' && line.back() == ']') {
            const std::string_view name = text::trim(line.substr(1, line.size() - 2));
            if (name == "General") {
                section = Section::General;
            } else if (name == "Events") {
                section = Section::Events;
            } else if (name == "TimingPoints") {
                section = Section::TimingPoints;
            } else if (name == "HitObjects") {
                section = Section::HitObjects;
            } else {
                section = Section::Other;
            }
            continue;
        }

        if (section == Section::General) {
            const std::size_t colon = line.find(':');
            if (colon != std::string_view::npos && text::trim(line.substr(0, colon)) == "SampleSet") {
                generalSampleSet = parseSampleSetName(line.substr(colon + 1));
            }
        } else if (section == Section::Events) {
            // Storyboard audio sample: `Sample,<time>,<layer>,"<filepath>"[,<volume>]` or `5,...`
            std::string_view typeField;
            std::string_view timeField;
            std::string_view fileField;
            if (!nthCsvField(line, 0, typeField)) {
                continue;
            }
            const std::string_view evType = text::trim(typeField);
            if (evType != "Sample" && evType != "5") {
                continue;
            }
            if (!nthCsvField(line, 1, timeField) || !nthCsvField(line, 3, fileField)) {
                continue;
            }
            const auto tMs = text::parseDouble(timeField);
            const std::string_view fn = stripQuotes(fileField);
            if (!tMs || *tMs < 0.0 || fn.empty()) {
                continue;
            }
            float vol = 1.0f;
            std::string_view volField;
            if (nthCsvField(line, 4, volField)) {
                if (const auto pct = text::parseDouble(volField)) {
                    vol = static_cast<float>(std::clamp(*pct / 100.0, 0.05, 1.0));
                }
            }
            rawHits.push_back(
                {*tMs, 0u, vol, HitsoundSet::Default, HitsoundSet::Default, 0, std::string(fn)});
        } else if (section == Section::TimingPoints) {
            // time,beatLength,meter,sampleSet,sampleIndex,volume,uninherited,effects
            std::string_view timeField;
            if (!nthCsvField(line, 0, timeField)) {
                continue;
            }
            const auto tMs = text::parseDouble(timeField);
            if (!tMs) {
                continue;
            }
            TimingSampleState st{};
            st.timeMs = *tMs;
            std::string_view setField;
            if (nthCsvField(line, 3, setField)) {
                if (const auto sId = text::parseInt(setField)) {
                    st.sampleSet = parseSampleSetId(*sId);
                }
            }
            std::string_view idxField;
            if (nthCsvField(line, 4, idxField)) {
                if (const auto idx = text::parseInt(idxField)) {
                    st.sampleIndex = static_cast<int>(std::clamp<std::int64_t>(*idx, 0, 1000000));
                }
            }
            std::string_view volField;
            if (nthCsvField(line, 5, volField)) {
                if (const auto pct = text::parseDouble(volField)) {
                    st.volume = static_cast<float>(std::clamp(*pct / 100.0, 0.05, 1.0));
                }
            }
            timingPoints.push_back(st);
        } else if (section == Section::HitObjects) {
            // Format: x,y,time,type,hitSound,objectParams...,hitSample
            std::string_view timeField;
            std::string_view typeField;
            std::string_view soundField;
            if (!nthCsvField(line, 2, timeField)) {
                continue;
            }
            const auto tMs = text::parseDouble(timeField);
            if (!tMs || *tMs < 0.0) {
                continue;
            }
            const int objType = [&]() -> int {
                if (nthCsvField(line, 3, typeField)) {
                    if (const auto v = text::parseInt(typeField)) {
                        return static_cast<int>(*v);
                    }
                }
                return 1;
            }();
            std::uint8_t mask = kHitSoundNormal;
            if (nthCsvField(line, 4, soundField)) {
                if (const auto bits = text::parseInt(soundField)) {
                    const auto b = static_cast<std::uint8_t>(*bits & 0x0F);
                    // In osu!, Normal always layers underneath unless overridden, so keep Normal | extras.
                    mask = static_cast<std::uint8_t>(kHitSoundNormal | b);
                }
            }

            HitSampleFields hs;
            std::string_view hsField;
            if ((objType & 128) != 0) {
                // osu!mania hold: col 5 is `endTime:normalSet:additionSet:index:volume:filename`.
                if (nthCsvField(line, 5, hsField)) {
                    hs = parseHitSampleField(hsField, /*skipLeadingEndTime=*/true);
                }
            } else if ((objType & 2) != 0) {
                // Slider: optional edgeSounds (col 8), edgeSets (col 9), hitSample (col 10).
                std::string_view edgeSoundsField;
                if (nthCsvField(line, 8, edgeSoundsField)) {
                    const std::size_t bar = edgeSoundsField.find('|');
                    const std::string_view headSound =
                        bar == std::string_view::npos ? edgeSoundsField : edgeSoundsField.substr(0, bar);
                    if (const auto bits = text::parseInt(headSound)) {
                        mask = static_cast<std::uint8_t>(kHitSoundNormal | (*bits & 0x0F));
                    }
                }
                if (nthCsvField(line, 10, hsField)) {
                    hs = parseHitSampleField(hsField, false);
                }
                std::string_view edgeSetsField;
                if (nthCsvField(line, 9, edgeSetsField)) {
                    const std::size_t bar = edgeSetsField.find('|');
                    const std::string_view headSet =
                        bar == std::string_view::npos ? edgeSetsField : edgeSetsField.substr(0, bar);
                    const std::size_t colon = headSet.find(':');
                    if (colon != std::string_view::npos) {
                        if (const auto ns = text::parseInt(headSet.substr(0, colon))) {
                            if (parseSampleSetId(*ns) != HitsoundSet::Default) {
                                hs.normalSet = parseSampleSetId(*ns);
                            }
                        }
                        if (const auto as = text::parseInt(headSet.substr(colon + 1))) {
                            if (parseSampleSetId(*as) != HitsoundSet::Default) {
                                hs.additionSet = parseSampleSetId(*as);
                            }
                        }
                    }
                }
            } else if ((objType & 8) != 0) {
                // Spinner: col 5 is endTime, col 6 is hitSample.
                if (nthCsvField(line, 6, hsField)) {
                    hs = parseHitSampleField(hsField, false);
                }
            } else {
                // Hit circle: col 5 is hitSample.
                if (nthCsvField(line, 5, hsField)) {
                    hs = parseHitSampleField(hsField, false);
                }
            }

            const float explicitVol =
                hs.volumePct > 0 ? static_cast<float>(std::clamp(hs.volumePct / 100.0, 0.05, 1.0)) : -1.0f;
            rawHits.push_back(
                {*tMs, mask, explicitVol, hs.normalSet, hs.additionSet, hs.index, std::move(hs.filename)});
        }
    }

    if (rawHits.empty()) {
        return {};
    }

    std::stable_sort(
        timingPoints.begin(), timingPoints.end(),
        [](const TimingSampleState& a, const TimingSampleState& b) { return a.timeMs < b.timeMs; });
    std::stable_sort(rawHits.begin(), rawHits.end(),
                     [](const RawHit& a, const RawHit& b) { return a.timeMs < b.timeMs; });

    std::vector<OsuHitsoundEvent> out;
    out.reserve(rawHits.size());
    for (RawHit& hit : rawHits) {
        const double sec = hit.timeMs / 1000.0;
        const TimingSampleState tp = timingStateAt(timingPoints, hit.timeMs, generalSampleSet);
        const float vol = hit.explicitVolume >= 0.0f ? hit.explicitVolume : tp.volume;
        const HitsoundSet resolvedNormal =
            hit.normalSet != HitsoundSet::Default ? hit.normalSet : tp.sampleSet;
        const HitsoundSet resolvedAddition =
            hit.additionSet != HitsoundSet::Default ? hit.additionSet : resolvedNormal;
        const int resolvedIndex = hit.sampleIndex > 0 ? hit.sampleIndex : tp.sampleIndex;

        const bool canMerge =
            !out.empty() && hit.customFilename.empty() && out.back().customFilename.empty() &&
            hit.mask != 0u && out.back().mask != 0u && (sec - out.back().timeSeconds) <= kChordMergeSeconds &&
            out.back().normalSet == resolvedNormal && out.back().additionSet == resolvedAddition &&
            out.back().sampleIndex == resolvedIndex;
        if (canMerge) {
            out.back().mask = static_cast<std::uint8_t>(out.back().mask | hit.mask);
            out.back().volume = std::max(out.back().volume, vol);
        } else {
            out.push_back({sec, hit.mask, vol, resolvedNormal, resolvedAddition, resolvedIndex,
                           std::move(hit.customFilename)});
        }
    }
    return out;
}

Result<std::vector<OsuHitsoundEvent>> parseOsuHitsoundsFile(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        return makeError(ErrorCode::NotFound, "beatmap .osu file not found");
    }
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec || size > kMaxOsuBytes) {
        return makeError(ErrorCode::IoError, "beatmap .osu file unreadable or too large");
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return makeError(ErrorCode::IoError, "cannot open beatmap .osu file");
    }
    std::string contents(static_cast<std::size_t>(size), '\0');
    if (!contents.empty() && !in.read(contents.data(), static_cast<std::streamsize>(contents.size()))) {
        return makeError(ErrorCode::IoError, "failed reading beatmap .osu file");
    }
    return parseOsuHitsounds(contents);
}

OsuBeatmapHitsounds
resolveOsuBeatmapHitsounds(std::string_view osuText,
                           const std::unordered_map<std::string, std::filesystem::path>& fileMap) {
    const auto parsed = parseOsuHitsounds(osuText);
    OsuBeatmapHitsounds result;
    if (parsed.empty()) {
        return result;
    }

    std::unordered_map<std::string, int> pathToId;
    auto internSample = [&](const std::filesystem::path& filePath) -> int {
        const std::string key = text::toLowerAscii(text::toUtf8(filePath));
        if (const auto it = pathToId.find(key); it != pathToId.end()) {
            return it->second;
        }
        if (result.sampleFiles.size() >= kMaxUniqueSamples) {
            return -1;
        }
        const int id = static_cast<int>(result.sampleFiles.size());
        result.sampleFiles.push_back(filePath);
        pathToId.emplace(key, id);
        return id;
    };

    static constexpr std::array<const char*, 4> kSoundNames{"hitnormal", "hitwhistle", "hitfinish",
                                                            "hitclap"};

    result.events.reserve(parsed.size());
    for (const OsuHitsoundEvent& ev : parsed) {
        OsuBeatmapHitsounds::ResolvedEvent rev{};
        rev.timeSeconds = ev.timeSeconds;
        rev.mask = ev.mask;
        rev.volume = ev.volume;

        // 1. Explicit hitSample filename or storyboard `[Events]` Sample takes priority.
        if (!ev.customFilename.empty() && !fileMap.empty()) {
            if (const auto* match = lookupAudioInMap(fileMap, ev.customFilename)) {
                const int id = internSample(*match);
                if (id >= 0) {
                    rev.customFileSampleId = id;
                    result.hasCustomSamples = true;
                }
            }
        }

        // Storyboard `[Events]` Sample lines have mask == 0; drop them if their audio file is missing.
        if (rev.mask == 0u && rev.customFileSampleId < 0) {
            continue;
        }

        // 2. Standard beatmap custom hitsounds (`sampleIndex >= 1`: `<set>-<sound>` or `<set>-<sound><N>`).
        if (rev.customFileSampleId < 0 && ev.sampleIndex >= 1 && !fileMap.empty()) {
            for (int bit = 0; bit < 4; ++bit) {
                if ((ev.mask & static_cast<std::uint8_t>(1u << bit)) == 0u) {
                    continue;
                }
                const HitsoundSet bank = (bit == 0) ? ev.normalSet : ev.additionSet;
                std::string stem = std::string(sampleSetPrefix(bank)) + "-" + kSoundNames[bit];
                if (ev.sampleIndex >= 2) {
                    stem += std::to_string(ev.sampleIndex);
                }
                if (const auto* match = lookupAudioInMap(fileMap, stem)) {
                    const int id = internSample(*match);
                    if (id >= 0) {
                        rev.sampleIds[static_cast<std::size_t>(bit)] = id;
                        result.hasCustomSamples = true;
                    }
                }
            }
        }

        result.events.push_back(rev);
    }

    return result;
}

OsuBeatmapHitsounds resolveOsuBeatmapHitsounds(std::string_view osuText,
                                               const std::filesystem::path& beatmapDir) {
    return resolveOsuBeatmapHitsounds(osuText, indexBeatmapAudioFiles(beatmapDir));
}

OsuBeatmapHitsounds findOsuBeatmapHitsoundsForAudio(const std::filesystem::path& audioPath) {
    if (auto lazer = tryFindOsuLazerHitsounds(audioPath)) {
        return std::move(*lazer);
    }

    std::error_code ec;
    const auto dir = audioPath.parent_path();
    if (dir.empty() || !std::filesystem::is_directory(dir, ec)) {
        return {};
    }
    const std::string targetFile = text::toLowerAscii(text::toUtf8(audioPath.filename()));
    std::string bestOsu;
    std::size_t bestEventCount = 0;

    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (ec || !entry.is_regular_file(ec)) {
            continue;
        }
        if (text::toLowerAscii(text::toUtf8(entry.path().extension())) != ".osu") {
            continue;
        }
        std::string contents;
        if (!readFileString(entry.path(), kMaxOsuBytes, contents)) {
            continue;
        }
        const std::string af = extractAudioFilename(contents);
        if (!targetFile.empty() && !af.empty()) {
            const std::filesystem::path afPath(text::fromUtf8(af));
            if (text::toLowerAscii(text::toUtf8(afPath.filename())) != targetFile) {
                continue;
            }
        }
        const auto events = parseOsuHitsounds(contents);
        if (events.size() > bestEventCount) {
            bestEventCount = events.size();
            bestOsu = std::move(contents);
        }
    }
    if (bestOsu.empty()) {
        return {};
    }
    return resolveOsuBeatmapHitsounds(bestOsu, dir);
}

std::vector<OsuHitsoundEvent> findOsuHitsoundsForAudio(const std::filesystem::path& audioPath) {
    std::error_code ec;
    const auto dir = audioPath.parent_path();
    if (dir.empty() || !std::filesystem::is_directory(dir, ec)) {
        return {};
    }
    const std::string targetFile = text::toLowerAscii(text::toUtf8(audioPath.filename()));
    std::vector<OsuHitsoundEvent> best;

    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (ec || !entry.is_regular_file(ec)) {
            continue;
        }
        if (text::toLowerAscii(text::toUtf8(entry.path().extension())) != ".osu") {
            continue;
        }
        std::string contents;
        if (!readFileString(entry.path(), kMaxOsuBytes, contents)) {
            continue;
        }
        const std::string af = extractAudioFilename(contents);
        if (!targetFile.empty() && !af.empty()) {
            const std::filesystem::path afPath(text::fromUtf8(af));
            if (text::toLowerAscii(text::toUtf8(afPath.filename())) != targetFile) {
                continue;
            }
        }
        auto events = parseOsuHitsounds(contents);
        if (events.size() > best.size()) {
            best = std::move(events);
        }
    }
    return best;
}

} // namespace opus::sources
