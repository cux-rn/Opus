// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/sources/OsuLazerScanner.h"

#include "opus/sources/OsuFileParser.h"
#include "opus/sources/Text.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <string_view>
#include <system_error>
#include <unordered_map>

namespace opus::sources {

namespace fs = std::filesystem;

namespace {

constexpr std::uintmax_t kMaxRealmBytes = 512ull * 1024 * 1024;
constexpr int kMaxTreeDepth = 32;
constexpr std::uint32_t kMaxArrayElements = 4'000'000u;

struct RealmNode {
    std::uint64_t ref = 0;
    bool isInner = false;
    bool hasRefs = false;
    bool contextFlag = false;
    std::uint8_t wscheme = 0;
    std::uint8_t wndx = 0;
    std::uint32_t size = 0;
    std::uint64_t payload = 0;
};

std::uint16_t readU16Le(const std::uint8_t* p) {
    return static_cast<std::uint16_t>(p[0]) | (static_cast<std::uint16_t>(p[1]) << 8u);
}

std::uint32_t readU32Le(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8u) |
           (static_cast<std::uint32_t>(p[2]) << 16u) | (static_cast<std::uint32_t>(p[3]) << 24u);
}

std::uint64_t readU64Le(const std::uint8_t* p) {
    return static_cast<std::uint64_t>(readU32Le(p)) | (static_cast<std::uint64_t>(readU32Le(p + 4)) << 32u);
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

bool isValidSha256Hex(std::string_view hash) {
    if (hash.size() < 4 || hash.size() > 128) {
        return false;
    }
    for (const char c : hash) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
            return false;
        }
    }
    return true;
}

std::string lowerAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

std::string trimAscii(std::string_view s) {
    const auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) {
        return {};
    }
    const auto last = s.find_last_not_of(" \t\r\n");
    return std::string(s.substr(first, last - first + 1));
}

Result<std::vector<std::uint8_t>> readFileBytes(const fs::path& path) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) {
        return makeError(ErrorCode::NotFound, "realm file not found");
    }
    const std::uintmax_t sz = fs::file_size(path, ec);
    if (ec || sz < 24 || sz > kMaxRealmBytes) {
        return makeError(ErrorCode::Unsupported, "realm file has invalid size");
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return makeError(ErrorCode::IoError, "failed to open realm file");
    }
    std::vector<std::uint8_t> buf(static_cast<std::size_t>(sz));
    if (!in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()))) {
        return makeError(ErrorCode::IoError, "failed to read realm file");
    }
    return buf;
}

/// Strictly read-only, bounds-checked reader for Realm Core v24 (`T-DB`) binary database files.
class RealmReader {
public:
    explicit RealmReader(std::span<const std::uint8_t> bytes)
        : m_bytes(bytes) {}

    struct TableInfo {
        std::unordered_map<std::string, std::size_t> colSlot;
        std::uint64_t clusterRef = 0;
    };

    struct ClusterLeaf {
        std::int64_t keyOffset = 0;
        std::vector<std::uint64_t> refs;
    };

    Result<std::unordered_map<std::string, TableInfo>> openTables() const {
        if (m_bytes.size() < 24) {
            return makeError(ErrorCode::Corrupt, "realm header truncated");
        }
        if (std::memcmp(m_bytes.data() + 16, "T-DB", 4) != 0) {
            return makeError(ErrorCode::Corrupt, "invalid realm magic");
        }
        const std::uint8_t fmt0 = m_bytes[20];
        const std::uint8_t fmt1 = m_bytes[21];
        const std::uint8_t flags = m_bytes[22];
        const std::uint8_t activeFmt = (flags & 1u) != 0u ? fmt1 : fmt0;
        if (activeFmt < 20u || activeFmt > 32u) {
            return makeError(ErrorCode::Unsupported, "unsupported realm format version");
        }
        const std::uint64_t top0 = readU64Le(m_bytes.data());
        const std::uint64_t top1 = readU64Le(m_bytes.data() + 8);
        const std::uint64_t topRef = (flags & 1u) != 0u ? top1 : top0;
        if (topRef == 0u) {
            return std::unordered_map<std::string, TableInfo>{};
        }

        const auto groupRefs = readUintArray(topRef);
        if (groupRefs.size() < 2) {
            return makeError(ErrorCode::Corrupt, "realm group node invalid");
        }
        const auto tableNames = readStringColumn(groupRefs[0]);
        const auto tableRefs = readUintArray(groupRefs[1]);
        const std::size_t count = std::min(tableNames.size(), tableRefs.size());

        std::unordered_map<std::string, TableInfo> tables;
        for (std::size_t i = 0; i < count; ++i) {
            if (tableRefs[i] == 0u || (tableRefs[i] & 1u) != 0u) {
                continue;
            }
            const auto tableNodes = readUintArray(tableRefs[i]);
            if (tableNodes.size() < 3) {
                continue;
            }
            const auto specNodes = readUintArray(tableNodes[0]);
            if (specNodes.size() < 6) {
                continue;
            }
            const auto colNames = readStringColumn(specNodes[1]);
            const auto colKeys = readUintArray(specNodes[5]);
            const std::size_t colCount = std::min(colNames.size(), colKeys.size());
            TableInfo info;
            info.clusterRef = tableNodes[2];
            for (std::size_t c = 0; c < colCount; ++c) {
                const std::size_t slot = 1u + static_cast<std::size_t>(colKeys[c] & 0xFFFFu);
                info.colSlot.emplace(colNames[c], slot);
            }
            tables.emplace(tableNames[i], std::move(info));
        }
        return tables;
    }

    bool parseNode(std::uint64_t ref, RealmNode& out) const {
        if (ref == 0u || (ref & 1u) != 0u || ref + 8u > m_bytes.size()) {
            return false;
        }
        const std::uint8_t* p = m_bytes.data() + ref;
        if (p[0] != 'A' || p[1] != 'A' || p[2] != 'A' || p[3] != 'A') {
            return false;
        }
        const std::uint8_t fl = p[4];
        out.ref = ref;
        out.isInner = (fl & 0x80u) != 0u;
        out.hasRefs = (fl & 0x40u) != 0u;
        out.contextFlag = (fl & 0x20u) != 0u;
        out.wscheme = static_cast<std::uint8_t>((fl >> 3u) & 0x03u);
        out.wndx = static_cast<std::uint8_t>(fl & 0x07u);
        out.size = (static_cast<std::uint32_t>(p[5]) << 16u) | (static_cast<std::uint32_t>(p[6]) << 8u) |
                   static_cast<std::uint32_t>(p[7]);
        out.payload = ref + 8u;
        return out.size <= kMaxArrayElements;
    }

    std::vector<std::uint64_t> readUintArray(std::uint64_t ref) const {
        RealmNode n;
        if (!parseNode(ref, n)) {
            return {};
        }
        if (n.wscheme == 2u || (n.wscheme == 0u && n.wndx == 0u)) {
            return std::vector<std::uint64_t>(n.size, 0u);
        }
        if (n.wscheme != 0u || n.wndx > 7u) {
            return {};
        }
        const std::uint32_t bits = 1u << (n.wndx - 1u);
        const std::uint64_t totalBits = static_cast<std::uint64_t>(n.size) * bits;
        const std::uint64_t byteLen = (totalBits + 7u) / 8u;
        if (n.payload + byteLen > m_bytes.size()) {
            return {};
        }
        const std::uint8_t* p = m_bytes.data() + n.payload;
        std::vector<std::uint64_t> out(n.size, 0u);
        if (bits == 64u) {
            for (std::uint32_t i = 0; i < n.size; ++i) {
                out[i] = readU64Le(p + static_cast<std::size_t>(i) * 8u);
            }
        } else if (bits == 32u) {
            for (std::uint32_t i = 0; i < n.size; ++i) {
                out[i] = readU32Le(p + static_cast<std::size_t>(i) * 4u);
            }
        } else if (bits == 16u) {
            for (std::uint32_t i = 0; i < n.size; ++i) {
                out[i] = readU16Le(p + static_cast<std::size_t>(i) * 2u);
            }
        } else if (bits == 8u) {
            for (std::uint32_t i = 0; i < n.size; ++i) {
                out[i] = p[i];
            }
        } else {
            const std::uint64_t mask = (1ull << bits) - 1u;
            const std::uint32_t perByte = 8u / bits;
            for (std::uint32_t i = 0; i < n.size; ++i) {
                const std::uint8_t byteVal = p[i / perByte];
                out[i] = (static_cast<std::uint64_t>(byteVal) >> ((i % perByte) * bits)) & mask;
            }
        }
        return out;
    }

    std::vector<std::int64_t> readIntArraySigned(std::uint64_t ref) const {
        RealmNode n;
        if (!parseNode(ref, n)) {
            return {};
        }
        if (n.wscheme == 2u || (n.wscheme == 0u && n.wndx == 0u)) {
            return std::vector<std::int64_t>(n.size, 0);
        }
        if (n.wscheme != 0u || n.wndx > 7u) {
            return {};
        }
        const std::uint32_t bits = 1u << (n.wndx - 1u);
        const std::uint64_t byteLen = (static_cast<std::uint64_t>(n.size) * bits + 7u) / 8u;
        if (n.payload + byteLen > m_bytes.size()) {
            return {};
        }
        const std::uint8_t* p = m_bytes.data() + n.payload;
        std::vector<std::int64_t> out(n.size, 0);
        if (bits == 64u) {
            for (std::uint32_t i = 0; i < n.size; ++i) {
                out[i] = static_cast<std::int64_t>(readU64Le(p + static_cast<std::size_t>(i) * 8u));
            }
        } else if (bits == 32u) {
            for (std::uint32_t i = 0; i < n.size; ++i) {
                out[i] = static_cast<std::int32_t>(readU32Le(p + static_cast<std::size_t>(i) * 4u));
            }
        } else if (bits == 16u) {
            for (std::uint32_t i = 0; i < n.size; ++i) {
                out[i] = static_cast<std::int16_t>(readU16Le(p + static_cast<std::size_t>(i) * 2u));
            }
        } else if (bits == 8u) {
            for (std::uint32_t i = 0; i < n.size; ++i) {
                out[i] = static_cast<std::int8_t>(p[i]);
            }
        } else {
            const std::uint64_t mask = (1ull << bits) - 1u;
            const std::uint32_t perByte = 8u / bits;
            for (std::uint32_t i = 0; i < n.size; ++i) {
                const std::uint64_t v =
                    (static_cast<std::uint64_t>(p[i / perByte]) >> ((i % perByte) * bits)) & mask;
                out[i] = static_cast<std::int64_t>(v);
            }
        }
        return out;
    }

    std::vector<double> readDoubleArray(std::uint64_t ref) const {
        RealmNode n;
        if (!parseNode(ref, n)) {
            return {};
        }
        const std::uint64_t byteLen = static_cast<std::uint64_t>(n.size) * 8u;
        if (n.payload + byteLen > m_bytes.size()) {
            return {};
        }
        const std::uint8_t* p = m_bytes.data() + n.payload;
        std::vector<double> out(n.size, 0.0);
        for (std::uint32_t i = 0; i < n.size; ++i) {
            const std::uint64_t bits = readU64Le(p + static_cast<std::size_t>(i) * 8u);
            double v = 0.0;
            std::memcpy(&v, &bits, sizeof(double));
            out[i] = std::isfinite(v) ? v : 0.0;
        }
        return out;
    }

    std::vector<std::string> readStringColumn(std::uint64_t ref) const {
        RealmNode n;
        if (!parseNode(ref, n)) {
            return {};
        }
        if (n.hasRefs) {
            const auto refs = readUintArray(ref);
            // Realm ArrayStringLong: 2 (non-null) or 3 (nullable) refs:
            //   refs[0] = ArrayInt end-offsets (non-ref, wscheme 0)
            //   refs[1] = ArrayBlob packed NUL-terminated bytes (non-ref, wscheme 2)
            //   refs[2] = optional ArrayInt null flags
            if ((refs.size() == 2u || refs.size() == 3u) && refs[0] != 0u && (refs[0] & 1u) == 0u &&
                refs[1] != 0u && (refs[1] & 1u) == 0u) {
                RealmNode n0;
                RealmNode n1;
                if (parseNode(refs[0], n0) && parseNode(refs[1], n1) && !n0.hasRefs &&
                    (n0.wscheme == 0u || n0.wscheme == 2u) && !n1.hasRefs && n1.wscheme == 2u) {
                    if (n1.payload + n1.size > m_bytes.size()) {
                        return {};
                    }
                    const auto offsets = readUintArray(refs[0]);
                    std::vector<std::uint64_t> nulls;
                    if (refs.size() == 3u && refs[2] != 0u && (refs[2] & 1u) == 0u) {
                        nulls = readUintArray(refs[2]);
                    }
                    const std::uint8_t* blob = m_bytes.data() + n1.payload;
                    std::vector<std::string> out;
                    out.reserve(offsets.size());
                    std::uint64_t prev = 0;
                    for (std::size_t i = 0; i < offsets.size(); ++i) {
                        const std::uint64_t off = offsets[i];
                        const bool isNull = i < nulls.size() && nulls[i] != 0u;
                        if (isNull || off <= prev || off > n1.size) {
                            out.emplace_back();
                        } else {
                            std::uint64_t len = off - prev;
                            if (len > 0u && blob[prev + len - 1u] == 0u) {
                                --len;
                            }
                            out.emplace_back(reinterpret_cast<const char*>(blob + prev),
                                             static_cast<std::size_t>(len));
                        }
                        if (off <= n1.size) {
                            prev = off;
                        }
                    }
                    return out;
                }
            }
            // Fallback: ArrayBigBlobs (one blob node ref per row).
            std::vector<std::string> out;
            out.reserve(refs.size());
            for (const std::uint64_t r : refs) {
                RealmNode bn;
                if (r == 0u || (r & 1u) != 0u || !parseNode(r, bn) || bn.payload + bn.size > m_bytes.size()) {
                    out.emplace_back();
                    continue;
                }
                const std::uint8_t* blob = m_bytes.data() + bn.payload;
                std::size_t len = bn.size;
                if (len > 0u && blob[len - 1u] == 0u) {
                    --len;
                }
                out.emplace_back(reinterpret_cast<const char*>(blob), len);
            }
            return out;
        }
        // ArrayStringShort: fixed-width slots where the last byte stores padding count.
        if (n.wscheme == 1u) {
            if (n.wndx == 0u) {
                return std::vector<std::string>(n.size);
            }
            if (n.wndx > 7u) {
                return {};
            }
            const std::size_t width = static_cast<std::size_t>(1u) << (n.wndx - 1u);
            const std::uint64_t byteLen = static_cast<std::uint64_t>(n.size) * width;
            if (n.payload + byteLen > m_bytes.size()) {
                return {};
            }
            const std::uint8_t* p = m_bytes.data() + n.payload;
            std::vector<std::string> out;
            out.reserve(n.size);
            for (std::uint32_t i = 0; i < n.size; ++i) {
                const std::uint8_t* slot = p + static_cast<std::size_t>(i) * width;
                const std::uint8_t pad = slot[width - 1u];
                if (pad >= width) {
                    out.emplace_back();
                } else {
                    const std::size_t len = width - 1u - pad;
                    out.emplace_back(reinterpret_cast<const char*>(slot), len);
                }
            }
            return out;
        }
        if (n.wscheme == 2u) {
            return std::vector<std::string>(n.size);
        }
        return {};
    }

    void walkClusters(std::uint64_t clusterRef, std::int64_t keyOffset, std::vector<ClusterLeaf>& out,
                      int depth = 0) const {
        if (depth > kMaxTreeDepth || clusterRef == 0u || (clusterRef & 1u) != 0u) {
            return;
        }
        RealmNode n;
        if (!parseNode(clusterRef, n)) {
            return;
        }
        auto refs = readUintArray(clusterRef);
        if (n.isInner) {
            if (refs.size() < 3u) {
                return;
            }
            std::vector<std::uint64_t> childKeys;
            if (refs[0] != 0u && (refs[0] & 1u) == 0u) {
                childKeys = readUintArray(refs[0]);
            }
            for (std::size_t idx = 3u; idx < refs.size(); ++idx) {
                const std::size_t childIndex = idx - 3u;
                const std::int64_t delta =
                    childIndex < childKeys.size() ? static_cast<std::int64_t>(childKeys[childIndex]) : 0;
                walkClusters(refs[idx], keyOffset + delta, out, depth + 1);
            }
        } else {
            out.push_back(ClusterLeaf{keyOffset, std::move(refs)});
        }
    }

    std::vector<std::int64_t> readClusterKeys(std::int64_t keyOffset, std::uint64_t keysRef,
                                              std::size_t rowCount) const {
        std::vector<std::int64_t> keys;
        if (keysRef == 0u || (keysRef & 1u) != 0u) {
            keys.reserve(rowCount);
            for (std::size_t i = 0; i < rowCount; ++i) {
                keys.push_back(keyOffset + static_cast<std::int64_t>(i));
            }
            return keys;
        }
        const auto rel = readUintArray(keysRef);
        keys.reserve(rel.size());
        for (const std::uint64_t k : rel) {
            keys.push_back(keyOffset + static_cast<std::int64_t>(k));
        }
        return keys;
    }

private:
    std::span<const std::uint8_t> m_bytes;
};

} // namespace

bool isOsuLazerRoot(const fs::path& path) {
    if (path.empty()) {
        return false;
    }
    std::error_code ec;
    return fs::is_regular_file(path / "client.realm", ec) && !ec && fs::is_directory(path / "files", ec) &&
           !ec;
}

std::optional<fs::path> resolveOsuLazerRoot(const fs::path& path) {
    if (path.empty()) {
        return std::nullopt;
    }
    if (isOsuLazerRoot(path)) {
        return path;
    }
    std::error_code ec;
    const fs::path storageIni = path / "storage.ini";
    if (!fs::is_regular_file(storageIni, ec) || ec) {
        return std::nullopt;
    }
    std::ifstream in(storageIni);
    if (!in) {
        return std::nullopt;
    }
    std::string line;
    while (std::getline(in, line)) {
        const std::string trimmed = trimAscii(line);
        if (trimmed.empty() || trimmed[0] == '#' || trimmed[0] == ';') {
            continue;
        }
        const std::size_t eq = trimmed.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        const std::string key = lowerAscii(trimAscii(std::string_view(trimmed).substr(0, eq)));
        if (key != "fullpath") {
            continue;
        }
        std::string value = trimAscii(std::string_view(trimmed).substr(eq + 1));
        if (value.size() >= 2 && ((value.front() == '"' && value.back() == '"') ||
                                  (value.front() == '\'' && value.back() == '\''))) {
            value = value.substr(1, value.size() - 2);
        }
        if (value.empty()) {
            continue;
        }
        const fs::path candidate(std::u8string(value.begin(), value.end()));
        if (isOsuLazerRoot(candidate)) {
            return candidate;
        }
    }
    return std::nullopt;
}

Result<std::vector<OsuLazerBeatmapSetFiles>> parseOsuLazerRealmBytes(std::span<const std::uint8_t> bytes) {
    RealmReader reader(bytes);
    auto tablesRes = reader.openTables();
    if (!tablesRes) {
        return tl::make_unexpected(tablesRes.error());
    }
    const auto& tables = *tablesRes;
    const auto fileIt = tables.find("class_File");
    const auto nfuIt = tables.find("class_RealmNamedFileUsage");
    const auto bsIt = tables.find("class_BeatmapSet");
    if (fileIt == tables.end() || nfuIt == tables.end() || bsIt == tables.end()) {
        return makeError(ErrorCode::Corrupt, "realm database is missing osu! lazer beatmap tables");
    }

    const auto hashSlotIt = fileIt->second.colSlot.find("Hash");
    const auto nfuFileSlotIt = nfuIt->second.colSlot.find("File");
    const auto nfuNameSlotIt = nfuIt->second.colSlot.find("Filename");
    const auto bsFilesSlotIt = bsIt->second.colSlot.find("Files");
    const auto bsDelSlotIt = bsIt->second.colSlot.find("DeletePending");
    if (hashSlotIt == fileIt->second.colSlot.end() || nfuFileSlotIt == nfuIt->second.colSlot.end() ||
        nfuNameSlotIt == nfuIt->second.colSlot.end() || bsFilesSlotIt == bsIt->second.colSlot.end()) {
        return makeError(ErrorCode::Corrupt, "realm database is missing expected osu! lazer columns");
    }

    // 1. class_File: ObjKey -> SHA-256 hash
    std::vector<RealmReader::ClusterLeaf> fileClusters;
    reader.walkClusters(fileIt->second.clusterRef, 0, fileClusters);
    std::unordered_map<std::int64_t, std::string> fileKeyToHash;
    for (const auto& cl : fileClusters) {
        if (hashSlotIt->second >= cl.refs.size()) {
            continue;
        }
        const auto hashes = reader.readStringColumn(cl.refs[hashSlotIt->second]);
        const auto keys =
            reader.readClusterKeys(cl.keyOffset, cl.refs.empty() ? 0u : cl.refs[0], hashes.size());
        const std::size_t n = std::min(hashes.size(), keys.size());
        for (std::size_t i = 0; i < n; ++i) {
            if (isValidSha256Hex(hashes[i])) {
                fileKeyToHash.emplace(keys[i], lowerAscii(hashes[i]));
            }
        }
    }

    // 2. class_RealmNamedFileUsage: ObjKey -> (FileKey, Filename)
    std::vector<RealmReader::ClusterLeaf> nfuClusters;
    reader.walkClusters(nfuIt->second.clusterRef, 0, nfuClusters);
    std::unordered_map<std::int64_t, std::pair<std::int64_t, std::string>> nfuByKey;
    for (const auto& cl : nfuClusters) {
        if (nfuFileSlotIt->second >= cl.refs.size() || nfuNameSlotIt->second >= cl.refs.size()) {
            continue;
        }
        const auto fileLinks = reader.readIntArraySigned(cl.refs[nfuFileSlotIt->second]);
        const auto filenames = reader.readStringColumn(cl.refs[nfuNameSlotIt->second]);
        const std::size_t rowCount = std::min(fileLinks.size(), filenames.size());
        const auto keys = reader.readClusterKeys(cl.keyOffset, cl.refs.empty() ? 0u : cl.refs[0], rowCount);
        const std::size_t n = std::min(rowCount, keys.size());
        for (std::size_t i = 0; i < n; ++i) {
            // Realm Core single-object link columns (ArrayKey) encode null as 0 and ObjKey(k) as k + 1.
            if (fileLinks[i] > 0 && !filenames[i].empty()) {
                nfuByKey.emplace(keys[i], std::make_pair(fileLinks[i] - 1, filenames[i]));
            }
        }
    }

    // 3. class_BeatmapSet: Files (LinkList of RealmNamedFileUsage ObjKeys) + DeletePending
    std::vector<RealmReader::ClusterLeaf> bsClusters;
    reader.walkClusters(bsIt->second.clusterRef, 0, bsClusters);
    std::vector<OsuLazerBeatmapSetFiles> sets;
    for (const auto& cl : bsClusters) {
        if (bsFilesSlotIt->second >= cl.refs.size()) {
            continue;
        }
        const auto filesCol = reader.readUintArray(cl.refs[bsFilesSlotIt->second]);
        std::vector<std::uint64_t> delCol;
        if (bsDelSlotIt != bsIt->second.colSlot.end() && bsDelSlotIt->second < cl.refs.size()) {
            delCol = reader.readUintArray(cl.refs[bsDelSlotIt->second]);
        }
        for (std::size_t i = 0; i < filesCol.size(); ++i) {
            if (i < delCol.size() && delCol[i] != 0u) {
                continue; // DeletePending == true
            }
            const std::uint64_t listRef = filesCol[i];
            if (listRef == 0u || (listRef & 1u) != 0u) {
                continue;
            }
            const auto usageKeys = reader.readIntArraySigned(listRef);
            OsuLazerBeatmapSetFiles setFiles;
            setFiles.files.reserve(usageKeys.size());
            for (const std::int64_t uk : usageKeys) {
                const auto uIt = nfuByKey.find(uk);
                if (uIt == nfuByKey.end()) {
                    continue;
                }
                const auto hIt = fileKeyToHash.find(uIt->second.first);
                if (hIt == fileKeyToHash.end()) {
                    continue;
                }
                setFiles.files.emplace_back(uIt->second.second, hIt->second);
            }
            if (!setFiles.files.empty()) {
                sets.push_back(std::move(setFiles));
            }
        }
    }
    return sets;
}

Result<OsuCollections> parseOsuLazerCollectionsBytes(std::span<const std::uint8_t> bytes) {
    RealmReader reader(bytes);
    auto tablesRes = reader.openTables();
    if (!tablesRes) {
        return tl::make_unexpected(tablesRes.error());
    }
    OsuCollections result;
    const auto& tables = *tablesRes;
    const auto colIt = tables.find("class_BeatmapCollection");
    if (colIt == tables.end()) {
        return result;
    }
    const auto nameSlotIt = colIt->second.colSlot.find("Name");
    const auto hashesSlotIt = colIt->second.colSlot.find("BeatmapMD5Hashes");
    if (nameSlotIt == colIt->second.colSlot.end() || hashesSlotIt == colIt->second.colSlot.end()) {
        return result;
    }

    std::vector<RealmReader::ClusterLeaf> clusters;
    reader.walkClusters(colIt->second.clusterRef, 0, clusters);
    for (const auto& cl : clusters) {
        if (nameSlotIt->second >= cl.refs.size() || hashesSlotIt->second >= cl.refs.size()) {
            continue;
        }
        const auto names = reader.readStringColumn(cl.refs[nameSlotIt->second]);
        const auto listRefs = reader.readUintArray(cl.refs[hashesSlotIt->second]);
        const std::size_t n = std::min(names.size(), listRefs.size());
        for (std::size_t i = 0; i < n; ++i) {
            const std::string name = trimAscii(names[i]);
            if (name.empty() || listRefs[i] == 0u || (listRefs[i] & 1u) != 0u) {
                continue;
            }
            const auto md5s = reader.readStringColumn(listRefs[i]);
            OsuCollection col;
            col.name = name;
            col.beatmaps.reserve(md5s.size());
            for (const std::string& raw : md5s) {
                const std::string norm = lowerAscii(trimAscii(raw));
                if (!norm.empty()) {
                    col.beatmaps.push_back(norm);
                }
            }
            if (!col.beatmaps.empty()) {
                result.collections.push_back(std::move(col));
            }
        }
    }
    return result;
}

std::vector<ChartSet> scanOsuLazerFolder(const fs::path& root, const ScanOptions& options, ScanStats* stats) {
    ScanStats local;
    const auto resolved = resolveOsuLazerRoot(root);
    if (!resolved) {
        if (stats != nullptr) {
            *stats = local;
        }
        return {};
    }
    const fs::path lazerRoot = *resolved;
    const fs::path filesDir = lazerRoot / "files";
    auto bytesRes = readFileBytes(lazerRoot / "client.realm");
    if (!bytesRes) {
        if (stats != nullptr) {
            *stats = local;
        }
        return {};
    }
    auto setsRes = parseOsuLazerRealmBytes(*bytesRes);
    if (!setsRes) {
        if (stats != nullptr) {
            *stats = local;
        }
        return {};
    }

    std::vector<ChartSet> result;
    result.reserve(setsRes->size());

    for (const OsuLazerBeatmapSetFiles& rawSet : *setsRes) {
        if (options.cancel != nullptr && options.cancel->load(std::memory_order_relaxed)) {
            break;
        }
        ChartSet set;
        set.folder = filesDir;
        std::vector<fs::path> osuFiles;
        for (const auto& [relName, hash] : rawSet.files) {
            if (hash.size() < 2) {
                continue;
            }
            const fs::path hashedPath = filesDir / hash.substr(0, 1) / hash.substr(0, 2) / hash;
            std::error_code ec;
            if (!fs::is_regular_file(hashedPath, ec) || ec) {
                continue;
            }
            const std::string normKey = normalizeRelKey(relName);
            set.fileOverrides.emplace(normKey, hashedPath);
            if (normKey.size() >= 4 && normKey.compare(normKey.size() - 4, 4, ".osu") == 0) {
                osuFiles.push_back(hashedPath);
            } else if (normKey.size() >= 4 && normKey.compare(normKey.size() - 4, 4, ".osb") == 0) {
                const OsbInspection osb = inspectOsbFile(hashedPath);
                if (osb.hasVisualSprites) {
                    set.hasOsbFile = true;
                }
                if (set.osbVideo.empty() && !osb.video.empty()) {
                    set.osbVideo = osb.video;
                    set.osbVideoOffsetMs = osb.videoOffsetMs;
                }
                ++local.osbFiles;
            }
        }
        if (osuFiles.empty()) {
            continue;
        }
        for (const fs::path& osuPath : osuFiles) {
            if (options.cancel != nullptr && options.cancel->load(std::memory_order_relaxed)) {
                break;
            }
            if (auto chart = parseOsuFile(osuPath)) {
                set.charts.push_back(std::move(*chart));
                ++local.osuCharts;
            } else {
                ++local.failedCharts;
            }
        }
        if (!set.charts.empty()) {
            result.push_back(std::move(set));
        }
    }

    local.chartSets = result.size();
    if (stats != nullptr) {
        *stats = local;
    }
    return result;
}

Result<OsuCollections> readOsuLazerCollections(const fs::path& root) {
    const auto resolved = resolveOsuLazerRoot(root);
    if (!resolved) {
        return makeError(ErrorCode::NotFound, "not an osu! lazer data folder");
    }
    auto bytesRes = readFileBytes(*resolved / "client.realm");
    if (!bytesRes) {
        return tl::make_unexpected(bytesRes.error());
    }
    return parseOsuLazerCollectionsBytes(*bytesRes);
}

Result<std::unordered_map<std::string, double>>
parseOsuLazerStarRatingsBytes(std::span<const std::uint8_t> bytes) {
    RealmReader reader(bytes);
    auto tablesRes = reader.openTables();
    if (!tablesRes) {
        return tl::make_unexpected(tablesRes.error());
    }
    std::unordered_map<std::string, double> out;
    const auto& tables = *tablesRes;
    const auto bmIt = tables.find("class_Beatmap");
    if (bmIt == tables.end()) {
        return out;
    }
    const auto md5SlotIt = bmIt->second.colSlot.find("MD5Hash");
    const auto srSlotIt = bmIt->second.colSlot.find("StarRating");
    if (md5SlotIt == bmIt->second.colSlot.end() || srSlotIt == bmIt->second.colSlot.end()) {
        return out;
    }

    std::vector<RealmReader::ClusterLeaf> clusters;
    reader.walkClusters(bmIt->second.clusterRef, 0, clusters);
    for (const auto& cl : clusters) {
        if (md5SlotIt->second >= cl.refs.size() || srSlotIt->second >= cl.refs.size()) {
            continue;
        }
        const auto md5s = reader.readStringColumn(cl.refs[md5SlotIt->second]);
        const auto srs = reader.readDoubleArray(cl.refs[srSlotIt->second]);
        const std::size_t n = std::min(md5s.size(), srs.size());
        for (std::size_t i = 0; i < n; ++i) {
            const std::string key = lowerAscii(trimAscii(md5s[i]));
            if (!key.empty() && srs[i] > 0.0 && srs[i] < 100.0) {
                out.emplace(key, srs[i]);
            }
        }
    }
    return out;
}

Result<std::unordered_map<std::string, double>> readOsuLazerStarRatings(const fs::path& root) {
    const auto resolved = resolveOsuLazerRoot(root);
    if (!resolved) {
        return makeError(ErrorCode::NotFound, "not an osu! lazer data folder");
    }
    auto bytesRes = readFileBytes(*resolved / "client.realm");
    if (!bytesRes) {
        return tl::make_unexpected(bytesRes.error());
    }
    return parseOsuLazerStarRatingsBytes(*bytesRes);
}

} // namespace opus::sources
