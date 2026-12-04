// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/sources/OsuCollectionParser.h"

#include "opus/sources/Text.h"

#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <limits>
#include <unordered_set>

namespace opus::sources {

namespace {

constexpr std::uintmax_t kMaxCollectionDbBytes = 64ull * 1024 * 1024;
constexpr std::int32_t kMaxCollections = 100000;
constexpr std::int32_t kMaxBeatmapsPerCollection = 1000000;

constexpr std::array<std::uint32_t, 64> kMd5K{
    0xd76aa478u, 0xe8c7b756u, 0x242070dbu, 0xc1bdceeeu, 0xf57c0fafu, 0x4787c62au, 0xa8304613u, 0xfd469501u,
    0x698098d8u, 0x8b44f7afu, 0xffff5bb1u, 0x895cd7beu, 0x6b901122u, 0xfd987193u, 0xa679438eu, 0x49b40821u,
    0xf61e2562u, 0xc040b340u, 0x265e5a51u, 0xe9b6c7aau, 0xd62f105du, 0x02441453u, 0xd8a1e681u, 0xe7d3fbc8u,
    0x21e1cde6u, 0xc33707d6u, 0xf4d50d87u, 0x455a14edu, 0xa9e3e905u, 0xfcefa3f8u, 0x676f02d9u, 0x8d2a4c8au,
    0xfffa3942u, 0x8771f681u, 0x6d9d6122u, 0xfde5380cu, 0xa4beea44u, 0x4bdecfa9u, 0xf6bb4b60u, 0xbebfbc70u,
    0x289b7ec6u, 0xeaa127fau, 0xd4ef3085u, 0x04881d05u, 0xd9d4d039u, 0xe6db99e5u, 0x1fa27cf8u, 0xc4ac5665u,
    0xf4292244u, 0x432aff97u, 0xab9423a7u, 0xfc93a039u, 0x655b59c3u, 0x8f0ccc92u, 0xffeff47du, 0x85845dd1u,
    0x6fa87e4fu, 0xfe2ce6e0u, 0xa3014314u, 0x4e0811a1u, 0xf7537e82u, 0xbd3af235u, 0x2ad7d2bbu, 0xeb86d391u,
};

constexpr std::array<std::uint32_t, 64> kMd5Shift{
    7,  12, 17, 22, 7,  12, 17, 22, 7,  12, 17, 22, 7,  12, 17, 22, 5,  9,  14, 20, 5,  9,
    14, 20, 5,  9,  14, 20, 5,  9,  14, 20, 4,  11, 16, 23, 4,  11, 16, 23, 4,  11, 16, 23,
    4,  11, 16, 23, 6,  10, 15, 21, 6,  10, 15, 21, 6,  10, 15, 21, 6,  10, 15, 21,
};

std::uint32_t rotLeft(std::uint32_t x, std::uint32_t s) noexcept {
    return (x << s) | (x >> (32u - s));
}

void md5Block(std::array<std::uint32_t, 4>& state, const std::uint8_t* block) noexcept {
    std::array<std::uint32_t, 16> m{};
    for (std::size_t i = 0; i < 16; ++i) {
        m[i] = static_cast<std::uint32_t>(block[i * 4]) |
               (static_cast<std::uint32_t>(block[i * 4 + 1]) << 8) |
               (static_cast<std::uint32_t>(block[i * 4 + 2]) << 16) |
               (static_cast<std::uint32_t>(block[i * 4 + 3]) << 24);
    }
    std::uint32_t a = state[0];
    std::uint32_t b = state[1];
    std::uint32_t c = state[2];
    std::uint32_t d = state[3];
    for (std::size_t i = 0; i < 64; ++i) {
        std::uint32_t f = 0;
        std::size_t g = 0;
        if (i < 16) {
            f = (b & c) | ((~b) & d);
            g = i;
        } else if (i < 32) {
            f = (d & b) | ((~d) & c);
            g = (5 * i + 1) % 16;
        } else if (i < 48) {
            f = b ^ c ^ d;
            g = (3 * i + 5) % 16;
        } else {
            f = c ^ (b | (~d));
            g = (7 * i) % 16;
        }
        const std::uint32_t temp = d;
        d = c;
        c = b;
        b = b + rotLeft(a + f + kMd5K[i] + m[g], kMd5Shift[i]);
        a = temp;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
}

class BinaryReader {
public:
    explicit BinaryReader(std::span<const std::uint8_t> bytes) noexcept
        : m_bytes(bytes) {}

    [[nodiscard]] Result<std::uint8_t> readByte() {
        if (m_pos >= m_bytes.size()) {
            return makeError(ErrorCode::Corrupt, "unexpected end of collection.db");
        }
        return m_bytes[m_pos++];
    }

    [[nodiscard]] Result<std::int32_t> readInt32() {
        if (m_bytes.size() - m_pos < 4) {
            return makeError(ErrorCode::Corrupt, "unexpected end of collection.db (int32)");
        }
        const std::uint32_t v = static_cast<std::uint32_t>(m_bytes[m_pos]) |
                                (static_cast<std::uint32_t>(m_bytes[m_pos + 1]) << 8) |
                                (static_cast<std::uint32_t>(m_bytes[m_pos + 2]) << 16) |
                                (static_cast<std::uint32_t>(m_bytes[m_pos + 3]) << 24);
        m_pos += 4;
        return static_cast<std::int32_t>(v);
    }

    /// osu! string: 0x00 (empty), or 0x0B + ULEB128 length + UTF-8 bytes.
    [[nodiscard]] Result<std::string> readOsuString() {
        const auto marker = readByte();
        if (!marker) {
            return tl::unexpected(marker.error());
        }
        if (*marker == 0x00) {
            return std::string();
        }
        if (*marker != 0x0B) {
            return makeError(ErrorCode::Corrupt, "invalid string marker in collection.db");
        }
        std::uint64_t length = 0;
        unsigned shift = 0;
        while (true) {
            const auto b = readByte();
            if (!b) {
                return tl::unexpected(b.error());
            }
            length |= static_cast<std::uint64_t>(*b & 0x7Fu) << shift;
            if ((*b & 0x80u) == 0) {
                break;
            }
            shift += 7;
            if (shift > 35) {
                return makeError(ErrorCode::Corrupt, "ULEB128 overflow in collection.db");
            }
        }
        if (length > m_bytes.size() - m_pos) {
            return makeError(ErrorCode::Corrupt, "string length exceeds collection.db size");
        }
        std::string out(reinterpret_cast<const char*>(m_bytes.data() + m_pos),
                        static_cast<std::size_t>(length));
        m_pos += static_cast<std::size_t>(length);
        return out;
    }

private:
    std::span<const std::uint8_t> m_bytes;
    std::size_t m_pos = 0;
};

} // namespace

std::string md5Hex(std::string_view data) {
    std::array<std::uint32_t, 4> state{0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u};
    const auto* ptr = reinterpret_cast<const std::uint8_t*>(data.data());
    std::size_t remaining = data.size();
    while (remaining >= 64) {
        md5Block(state, ptr);
        ptr += 64;
        remaining -= 64;
    }

    std::array<std::uint8_t, 128> tail{};
    if (remaining > 0) {
        std::memcpy(tail.data(), ptr, remaining);
    }
    tail[remaining] = 0x80u;
    const std::size_t paddedLen = remaining < 56 ? 64 : 128;
    const std::uint64_t bitLen = static_cast<std::uint64_t>(data.size()) * 8ull;
    for (std::size_t i = 0; i < 8; ++i) {
        tail[paddedLen - 8 + i] = static_cast<std::uint8_t>((bitLen >> (i * 8)) & 0xFFu);
    }
    md5Block(state, tail.data());
    if (paddedLen == 128) {
        md5Block(state, tail.data() + 64);
    }

    static constexpr char kHex[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(32);
    for (const std::uint32_t word : state) {
        for (int b = 0; b < 4; ++b) {
            const auto byte = static_cast<std::uint8_t>((word >> (b * 8)) & 0xFFu);
            hex.push_back(kHex[byte >> 4]);
            hex.push_back(kHex[byte & 0x0Fu]);
        }
    }
    return hex;
}

Result<OsuCollections> parseOsuCollectionBytes(std::span<const std::uint8_t> bytes) {
    BinaryReader reader(bytes);
    const auto version = reader.readInt32();
    if (!version) {
        return tl::unexpected(version.error());
    }
    const auto count = reader.readInt32();
    if (!count) {
        return tl::unexpected(count.error());
    }
    if (*count < 0 || *count > kMaxCollections) {
        return makeError(ErrorCode::Corrupt, "collection count out of range");
    }

    OsuCollections result;
    result.version = *version;
    result.collections.reserve(static_cast<std::size_t>(*count));
    for (std::int32_t i = 0; i < *count; ++i) {
        const auto name = reader.readOsuString();
        if (!name) {
            return tl::unexpected(name.error());
        }
        const auto mapCount = reader.readInt32();
        if (!mapCount) {
            return tl::unexpected(mapCount.error());
        }
        if (*mapCount < 0 || *mapCount > kMaxBeatmapsPerCollection) {
            return makeError(ErrorCode::Corrupt, "beatmap count out of range in collection.db");
        }
        OsuCollection col;
        col.name = *name;
        col.beatmaps.reserve(static_cast<std::size_t>(*mapCount));
        for (std::int32_t j = 0; j < *mapCount; ++j) {
            const auto hash = reader.readOsuString();
            if (!hash) {
                return tl::unexpected(hash.error());
            }
            if (!hash->empty()) {
                col.beatmaps.push_back(text::toLowerAscii(*hash));
            }
        }
        result.collections.push_back(std::move(col));
    }
    return result;
}

Result<OsuCollections> readOsuCollections(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        return makeError(ErrorCode::NotFound, "collection.db not found");
    }
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec || size > kMaxCollectionDbBytes) {
        return makeError(ErrorCode::IoError, "collection.db size unreadable or too large");
    }
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return makeError(ErrorCode::IoError, "cannot open collection.db");
    }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    if (!bytes.empty() &&
        !file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
        return makeError(ErrorCode::IoError, "failed reading collection.db");
    }
    return parseOsuCollectionBytes(bytes);
}

namespace {

constexpr std::int32_t kDefaultOsuDbVersion = 20261118;

void writeInt32(std::vector<std::uint8_t>& out, std::int32_t v) {
    const auto u = static_cast<std::uint32_t>(v);
    out.push_back(static_cast<std::uint8_t>(u & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((u >> 8) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((u >> 16) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((u >> 24) & 0xFFu));
}

void writeOsuString(std::vector<std::uint8_t>& out, const std::string& s) {
    if (s.empty()) {
        out.push_back(0x00);
        return;
    }
    out.push_back(0x0B);
    std::size_t len = s.size();
    do {
        auto byte = static_cast<std::uint8_t>(len & 0x7Fu);
        len >>= 7;
        if (len > 0) {
            byte |= 0x80u;
        }
        out.push_back(byte);
    } while (len > 0);
    out.insert(out.end(), s.begin(), s.end());
}

std::string timestampSuffix() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &tt);
#else
    localtime_r(&tt, &tm);
#endif
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%04d%02d%02d-%02d%02d%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                  tm.tm_hour, tm.tm_min, tm.tm_sec);
    return std::string(buf);
}

std::filesystem::path chooseUniqueBackupPath(const std::filesystem::path& dbPath) {
    const std::string stamp = timestampSuffix();
    std::error_code ec;
    for (int attempt = 0; attempt < 1000; ++attempt) {
        std::filesystem::path candidate = dbPath;
        std::string ext = ".bak." + stamp;
        if (attempt > 0) {
            ext += "-" + std::to_string(attempt);
        }
        candidate += ext;
        if (!std::filesystem::exists(candidate, ec)) {
            return candidate;
        }
    }
    std::filesystem::path fallback = dbPath;
    fallback += ".bak." + stamp + "-final";
    return fallback;
}

} // namespace

std::vector<std::uint8_t> serializeOsuCollections(const OsuCollections& collections) {
    std::vector<std::uint8_t> out;
    out.reserve(64 + collections.collections.size() * 64);
    writeInt32(out, collections.version > 0 ? collections.version : kDefaultOsuDbVersion);
    writeInt32(out, static_cast<std::int32_t>(collections.collections.size()));
    for (const OsuCollection& col : collections.collections) {
        writeOsuString(out, col.name);
        writeInt32(out, static_cast<std::int32_t>(col.beatmaps.size()));
        for (const std::string& hash : col.beatmaps) {
            writeOsuString(out, text::toLowerAscii(hash));
        }
    }
    return out;
}

Result<OsuCollectionExportReport> exportOsuCollectionDb(const std::filesystem::path& dbPath,
                                                        const OsuCollection& exportedCollection) {
    if (dbPath.empty()) {
        return makeError(ErrorCode::InvalidArgument, "collection.db destination path is empty");
    }
    if (exportedCollection.name.empty()) {
        return makeError(ErrorCode::InvalidArgument, "collection name cannot be empty");
    }

    OsuCollection cleanCol;
    cleanCol.name = exportedCollection.name;
    std::unordered_set<std::string> seenHashes;
    seenHashes.reserve(exportedCollection.beatmaps.size());
    for (const std::string& raw : exportedCollection.beatmaps) {
        const std::string lower = text::toLowerAscii(raw);
        if (!lower.empty() && seenHashes.insert(lower).second) {
            cleanCol.beatmaps.push_back(lower);
        }
    }

    OsuCollectionExportReport report;
    report.exportedBeatmaps = static_cast<int>(cleanCol.beatmaps.size());

    OsuCollections target;
    target.version = kDefaultOsuDbVersion;

    std::error_code ec;
    const bool fileExists = std::filesystem::exists(dbPath, ec);
    if (ec) {
        return makeError(ErrorCode::IoError, "cannot inspect collection.db destination");
    }

    if (fileExists) {
        // Validate existing collection.db first — never clobber an unreadable or corrupt user file.
        auto existing = readOsuCollections(dbPath);
        if (!existing) {
            return tl::unexpected(existing.error());
        }
        // Mandatory backup before modifying any existing user collection.db.
        const std::filesystem::path backup = chooseUniqueBackupPath(dbPath);
        std::filesystem::copy_file(dbPath, backup, std::filesystem::copy_options::none, ec);
        if (ec) {
            return makeError(ErrorCode::IoError, "failed to create backup before writing collection.db");
        }
        report.backupPath = backup;
        target = std::move(*existing);
        if (target.version <= 0) {
            target.version = kDefaultOsuDbVersion;
        }
    }

    bool replaced = false;
    for (OsuCollection& col : target.collections) {
        if (col.name == cleanCol.name) {
            col.beatmaps = cleanCol.beatmaps;
            replaced = true;
            break;
        }
    }
    if (!replaced) {
        target.collections.push_back(std::move(cleanCol));
    }
    report.replacedExisting = replaced;
    report.totalCollections = static_cast<int>(target.collections.size());

    const std::vector<std::uint8_t> bytes = serializeOsuCollections(target);

    if (const auto parent = dbPath.parent_path(); !parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            return makeError(ErrorCode::IoError, "cannot create destination directory for collection.db");
        }
    }

    std::filesystem::path tmpPath = dbPath;
    tmpPath += ".opus.tmp";
    {
        std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
        if (!out) {
            return makeError(ErrorCode::IoError, "cannot open temporary file for collection.db export");
        }
        if (!bytes.empty()) {
            out.write(reinterpret_cast<const char*>(bytes.data()),
                      static_cast<std::streamsize>(bytes.size()));
        }
        out.flush();
        if (!out) {
            out.close();
            std::filesystem::remove(tmpPath, ec);
            return makeError(ErrorCode::IoError, "failed writing temporary collection.db");
        }
    }

    std::filesystem::rename(tmpPath, dbPath, ec);
    if (ec) {
        std::filesystem::remove(tmpPath, ec);
        return makeError(ErrorCode::IoError, "failed to replace collection.db atomically");
    }

    return report;
}

} // namespace opus::sources
