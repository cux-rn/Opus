// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/sources/OsuDbParser.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string_view>
#include <system_error>
#include <vector>

namespace opus::sources {

namespace {

constexpr std::uintmax_t kMaxOsuDbBytes = 256ull * 1024 * 1024;
constexpr std::uint32_t kMaxBeatmapCount = 2'000'000u;

std::string lowerAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

class BinaryReader {
public:
    explicit BinaryReader(std::span<const std::uint8_t> data)
        : m_data(data) {}

    [[nodiscard]] bool skip(std::size_t n) {
        if (n > m_data.size() - m_pos) {
            return false;
        }
        m_pos += n;
        return true;
    }

    [[nodiscard]] bool readU8(std::uint8_t& out) {
        if (m_pos + 1u > m_data.size()) {
            return false;
        }
        out = m_data[m_pos++];
        return true;
    }

    [[nodiscard]] bool readU16(std::uint16_t& out) {
        if (m_pos + 2u > m_data.size()) {
            return false;
        }
        out = static_cast<std::uint16_t>(m_data[m_pos]) |
              (static_cast<std::uint16_t>(m_data[m_pos + 1u]) << 8u);
        m_pos += 2u;
        return true;
    }

    [[nodiscard]] bool readU32(std::uint32_t& out) {
        if (m_pos + 4u > m_data.size()) {
            return false;
        }
        out = static_cast<std::uint32_t>(m_data[m_pos]) |
              (static_cast<std::uint32_t>(m_data[m_pos + 1u]) << 8u) |
              (static_cast<std::uint32_t>(m_data[m_pos + 2u]) << 16u) |
              (static_cast<std::uint32_t>(m_data[m_pos + 3u]) << 24u);
        m_pos += 4u;
        return true;
    }

    [[nodiscard]] bool readU64(std::uint64_t& out) {
        std::uint32_t lo = 0;
        std::uint32_t hi = 0;
        if (!readU32(lo) || !readU32(hi)) {
            return false;
        }
        out = static_cast<std::uint64_t>(lo) | (static_cast<std::uint64_t>(hi) << 32u);
        return true;
    }

    [[nodiscard]] bool readF32(float& out) {
        std::uint32_t bits = 0;
        if (!readU32(bits)) {
            return false;
        }
        std::memcpy(&out, &bits, sizeof(float));
        return true;
    }

    [[nodiscard]] bool readF64(double& out) {
        std::uint64_t bits = 0;
        if (!readU64(bits)) {
            return false;
        }
        std::memcpy(&out, &bits, sizeof(double));
        return true;
    }

    [[nodiscard]] bool readUleb128(std::uint64_t& out) {
        out = 0;
        unsigned shift = 0;
        for (int i = 0; i < 10; ++i) {
            std::uint8_t b = 0;
            if (!readU8(b)) {
                return false;
            }
            out |= static_cast<std::uint64_t>(b & 0x7Fu) << shift;
            if ((b & 0x80u) == 0u) {
                return true;
            }
            shift += 7u;
        }
        return false;
    }

    [[nodiscard]] bool readOsuString(std::string& out) {
        out.clear();
        std::uint8_t ind = 0;
        if (!readU8(ind)) {
            return false;
        }
        if (ind == 0x00u) {
            return true;
        }
        if (ind != 0x0Bu) {
            return false;
        }
        std::uint64_t len = 0;
        if (!readUleb128(len) || len > m_data.size() - m_pos) {
            return false;
        }
        out.assign(reinterpret_cast<const char*>(m_data.data() + m_pos), static_cast<std::size_t>(len));
        m_pos += static_cast<std::size_t>(len);
        return true;
    }

    [[nodiscard]] bool skipOsuString() {
        std::uint8_t ind = 0;
        if (!readU8(ind)) {
            return false;
        }
        if (ind == 0x00u) {
            return true;
        }
        if (ind != 0x0Bu) {
            return false;
        }
        std::uint64_t len = 0;
        if (!readUleb128(len) || len > m_data.size() - m_pos) {
            return false;
        }
        m_pos += static_cast<std::size_t>(len);
        return true;
    }

private:
    std::span<const std::uint8_t> m_data;
    std::size_t m_pos = 0;
};

} // namespace

Result<std::unordered_map<std::string, OsuBeatmapDbEntry>>
parseOsuDbBytes(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < 20u) {
        return makeError(ErrorCode::Corrupt, "osu!.db header truncated");
    }
    BinaryReader r(bytes);
    std::uint32_t version = 0;
    std::uint32_t folderCount = 0;
    std::uint8_t accountUnlocked = 0;
    std::uint64_t unlockDate = 0;
    std::uint32_t beatmapCount = 0;

    if (!r.readU32(version) || !r.readU32(folderCount) || !r.readU8(accountUnlocked) ||
        !r.readU64(unlockDate) || !r.skipOsuString() || !r.readU32(beatmapCount)) {
        return makeError(ErrorCode::Corrupt, "failed to parse osu!.db header");
    }
    if (version < 20070000u || version > 21000000u || beatmapCount > kMaxBeatmapCount) {
        return makeError(ErrorCode::Corrupt, "osu!.db header has out-of-range version or beatmap count");
    }

    std::unordered_map<std::string, OsuBeatmapDbEntry> entries;
    entries.reserve(beatmapCount);
    std::string md5;

    for (std::uint32_t i = 0; i < beatmapCount; ++i) {
        if (version < 20191106u) {
            std::uint32_t entrySize = 0;
            if (!r.readU32(entrySize)) {
                return makeError(ErrorCode::Corrupt, "truncated osu!.db entry size");
            }
        }
        // artist, artistUnicode, title, titleUnicode, creator, difficulty, audioFilename, md5, osuFilename
        if (!r.skipOsuString() || !r.skipOsuString() || !r.skipOsuString() || !r.skipOsuString() ||
            !r.skipOsuString() || !r.skipOsuString() || !r.skipOsuString() || !r.readOsuString(md5) ||
            !r.skipOsuString()) {
            return makeError(ErrorCode::Corrupt, "truncated osu!.db beatmap strings");
        }
        // rankedStatus(1) + hitCircles(2) + sliders(2) + spinners(2) + lastModified(8) = 15 bytes
        if (!r.skip(15u)) {
            return makeError(ErrorCode::Corrupt, "truncated osu!.db beatmap counts");
        }
        double cs = 0.0;
        if (version < 20140609u) {
            std::uint8_t ar = 0;
            std::uint8_t csB = 0;
            std::uint8_t hp = 0;
            std::uint8_t od = 0;
            if (!r.readU8(ar) || !r.readU8(csB) || !r.readU8(hp) || !r.readU8(od)) {
                return makeError(ErrorCode::Corrupt, "truncated osu!.db legacy difficulty");
            }
            cs = static_cast<double>(csB);
        } else {
            float ar = 0.0f;
            float csF = 0.0f;
            float hp = 0.0f;
            float od = 0.0f;
            if (!r.readF32(ar) || !r.readF32(csF) || !r.readF32(hp) || !r.readF32(od)) {
                return makeError(ErrorCode::Corrupt, "truncated osu!.db float difficulty");
            }
            cs = static_cast<double>(csF);
        }
        // sliderVelocity(8)
        if (!r.skip(8u)) {
            return makeError(ErrorCode::Corrupt, "truncated osu!.db slider velocity");
        }

        double modeSr[4]{0.0, 0.0, 0.0, 0.0};
        if (version >= 20140609u) {
            for (int m = 0; m < 4; ++m) {
                std::uint32_t pairCount = 0;
                if (!r.readU32(pairCount) || pairCount > 10000u) {
                    return makeError(ErrorCode::Corrupt, "invalid osu!.db star-rating pair count");
                }
                for (std::uint32_t p = 0; p < pairCount; ++p) {
                    std::uint8_t t1 = 0;
                    std::uint32_t mods = 0;
                    std::uint8_t t2 = 0;
                    double sr = 0.0;
                    if (!r.readU8(t1) || !r.readU32(mods) || !r.readU8(t2)) {
                        return makeError(ErrorCode::Corrupt, "truncated osu!.db star-rating pair");
                    }
                    if (version >= 20250107u) {
                        float srF = 0.0f;
                        if (!r.readF32(srF)) {
                            return makeError(ErrorCode::Corrupt, "truncated osu!.db float32 star rating");
                        }
                        sr = static_cast<double>(srF);
                    } else {
                        if (!r.readF64(sr)) {
                            return makeError(ErrorCode::Corrupt, "truncated osu!.db float64 star rating");
                        }
                    }
                    if (mods == 0u && std::isfinite(sr) && sr > 0.0 && sr < 100.0) {
                        modeSr[m] = sr;
                    }
                }
            }
        }

        // drainTime(4) + totalTime(4) + previewTime(4) = 12 bytes
        if (!r.skip(12u)) {
            return makeError(ErrorCode::Corrupt, "truncated osu!.db durations");
        }
        std::uint32_t tpCount = 0;
        if (!r.readU32(tpCount) || tpCount > 2'000'000u || !r.skip(static_cast<std::size_t>(tpCount) * 17u)) {
            return makeError(ErrorCode::Corrupt, "truncated osu!.db timing points");
        }
        // diffId(4)+setId(4)+threadId(4)+grades(4)+localOffset(2)+stackLeniency(4) = 22 bytes
        if (!r.skip(22u)) {
            return makeError(ErrorCode::Corrupt, "truncated osu!.db metadata ids");
        }
        std::uint8_t mode = 0;
        if (!r.readU8(mode)) {
            return makeError(ErrorCode::Corrupt, "truncated osu!.db mode");
        }
        // source, tags, onlineOffset(2), font, unplayed(1), lastPlayed(8), isOsz2(1), folderName,
        // lastChecked(8), ignoreSound(1), ignoreSkin(1), disableSb(1), disableVid(1), visualOv(1),
        // [legacy unknown(2)], lastModTime(4), maniaScrollSpeed(1)
        if (!r.skipOsuString() || !r.skipOsuString() || !r.skip(2u) || !r.skipOsuString() || !r.skip(10u) ||
            !r.skipOsuString() || !r.skip(13u)) {
            return makeError(ErrorCode::Corrupt, "truncated osu!.db tail");
        }
        if (version < 20140609u && !r.skip(2u)) {
            return makeError(ErrorCode::Corrupt, "truncated osu!.db legacy tail");
        }
        if (!r.skip(5u)) {
            return makeError(ErrorCode::Corrupt, "truncated osu!.db entry footer");
        }

        const std::string key = lowerAscii(md5);
        if (!key.empty()) {
            OsuBeatmapDbEntry entry;
            entry.md5 = key;
            entry.mode = mode <= 3u ? static_cast<int>(mode) : -1;
            entry.starRating = (mode <= 3u) ? modeSr[mode] : 0.0;
            entry.circleSize = cs;
            entries.emplace(key, std::move(entry));
        }
    }

    return entries;
}

Result<std::unordered_map<std::string, OsuBeatmapDbEntry>> readOsuDb(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) || ec) {
        return makeError(ErrorCode::NotFound, "osu!.db not found");
    }
    const std::uintmax_t sz = std::filesystem::file_size(path, ec);
    if (ec || sz < 20u || sz > kMaxOsuDbBytes) {
        return makeError(ErrorCode::Unsupported, "osu!.db has invalid size");
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return makeError(ErrorCode::IoError, "failed to open osu!.db");
    }
    std::vector<std::uint8_t> buf(static_cast<std::size_t>(sz));
    if (!in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()))) {
        return makeError(ErrorCode::IoError, "failed to read osu!.db");
    }
    return parseOsuDbBytes(buf);
}

} // namespace opus::sources
