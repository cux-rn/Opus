// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/sources/OsuLazerScanner.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace opus::sources {
namespace {

namespace fs = std::filesystem;

/// Minimal Realm Core v24 binary builder for synthetic unit-test fixtures (zero copyrighted files).
class SyntheticRealmBuilder {
public:
    SyntheticRealmBuilder() {
        // Reserve 24-byte header (filled in finalize()).
        m_buf.resize(24, 0);
    }

    std::uint64_t writeUint64Array(const std::vector<std::uint64_t>& vals, bool hasRefs = false,
                                   bool isInner = false) {
        align8();
        const std::uint64_t ref = m_buf.size();
        const std::uint8_t flags = static_cast<std::uint8_t>((isInner ? 0x80u : 0u) | (hasRefs ? 0x40u : 0u) |
                                                             7u); // wscheme=0, wndx=7 (64-bit)
        writeHeader(flags, static_cast<std::uint32_t>(vals.size()));
        for (const std::uint64_t v : vals) {
            appendU64(v);
        }
        return ref;
    }

    std::uint64_t writeStringShortArray(const std::vector<std::string>& strs) {
        std::size_t maxLen = 0;
        for (const auto& s : strs) {
            maxLen = std::max(maxLen, s.size());
        }
        // Pick smallest power-of-two width strictly greater than maxLen (need 1 byte for padding).
        std::uint8_t wndx = 1;
        std::size_t width = 1;
        while (width <= maxLen && wndx < 7) {
            ++wndx;
            width = static_cast<std::size_t>(1u) << (wndx - 1u);
        }
        align8();
        const std::uint64_t ref = m_buf.size();
        const std::uint8_t flags =
            static_cast<std::uint8_t>((1u << 3u) | wndx); // wscheme=1 (ArrayStringShort)
        writeHeader(flags, static_cast<std::uint32_t>(strs.size()));
        for (const auto& s : strs) {
            const std::size_t len = std::min(s.size(), width - 1u);
            const std::size_t start = m_buf.size();
            m_buf.resize(start + width, 0);
            if (len > 0) {
                std::memcpy(m_buf.data() + start, s.data(), len);
            }
            m_buf[start + width - 1u] = static_cast<std::uint8_t>(width - 1u - len);
        }
        return ref;
    }

    std::uint64_t writeStringLongArray(const std::vector<std::string>& strs) {
        std::vector<std::uint64_t> offsets;
        std::vector<std::uint8_t> blob;
        for (const auto& s : strs) {
            blob.insert(blob.end(), s.begin(), s.end());
            blob.push_back(0u);
            offsets.push_back(blob.size());
        }
        const std::uint64_t offsetsRef = writeUint64Array(offsets, false);
        align8();
        const std::uint64_t blobRef = m_buf.size();
        // ArrayBlob: has_refs=false, wscheme=2 (0x10), wndx=1 -> 0x11
        writeHeader(0x11u, static_cast<std::uint32_t>(blob.size()));
        m_buf.insert(m_buf.end(), blob.begin(), blob.end());
        return writeUint64Array({offsetsRef, blobRef}, true);
    }

    std::uint64_t writeTable(const std::vector<std::string>& colNames,
                             const std::vector<std::uint64_t>& colKeys, std::uint64_t clusterRef) {
        const std::uint64_t namesRef = writeStringShortArray(colNames);
        const std::uint64_t keysRef = writeUint64Array(colKeys, false);
        // spec: [0]=types(0), [1]=col_names, [2]=attrs(0), [3]=subspecs(0), [4]=enum(0), [5]=col_keys
        const std::uint64_t specRef = writeUint64Array({0u, namesRef, 0u, 0u, 0u, keysRef}, true);
        // table: [0]=spec, [1]=meta(0), [2]=m_clusters
        return writeUint64Array({specRef, 0u, clusterRef}, true);
    }

    std::vector<std::uint8_t> finalize(const std::vector<std::string>& tableNames,
                                       const std::vector<std::uint64_t>& tableRefs) {
        const std::uint64_t namesRef = writeStringShortArray(tableNames);
        const std::uint64_t refsRef = writeUint64Array(tableRefs, true);
        const std::uint64_t topRef = writeUint64Array({namesRef, refsRef}, true);
        // Write Realm v24 header: top0 = topRef, top1 = 0, magic = "T-DB", fmt = 24/24, flags = 0.
        writeU64At(0, topRef);
        writeU64At(8, 0u);
        std::memcpy(m_buf.data() + 16, "T-DB", 4);
        m_buf[20] = 24;
        m_buf[21] = 24;
        m_buf[22] = 0;
        m_buf[23] = 0;
        return m_buf;
    }

private:
    void align8() {
        while ((m_buf.size() & 7u) != 0u) {
            m_buf.push_back(0u);
        }
    }

    void writeHeader(std::uint8_t flags, std::uint32_t size) {
        m_buf.push_back('A');
        m_buf.push_back('A');
        m_buf.push_back('A');
        m_buf.push_back('A');
        m_buf.push_back(flags);
        m_buf.push_back(static_cast<std::uint8_t>((size >> 16u) & 0xFFu));
        m_buf.push_back(static_cast<std::uint8_t>((size >> 8u) & 0xFFu));
        m_buf.push_back(static_cast<std::uint8_t>(size & 0xFFu));
    }

    void appendU64(std::uint64_t v) {
        for (int i = 0; i < 8; ++i) {
            m_buf.push_back(static_cast<std::uint8_t>((v >> (i * 8)) & 0xFFu));
        }
    }

    void writeU64At(std::size_t offset, std::uint64_t v) {
        for (int i = 0; i < 8; ++i) {
            m_buf[offset + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>((v >> (i * 8)) & 0xFFu);
        }
    }

    std::vector<std::uint8_t> m_buf;
};

struct TempDir {
    fs::path path;
    explicit TempDir(const char* name)
        : path(fs::temp_directory_path() / name) {
        std::error_code ec;
        fs::remove_all(path, ec);
        fs::create_directories(path, ec);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

void writeTextFile(const fs::path& p, const std::string& content) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::binary);
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
}

void writeBytesFile(const fs::path& p, const std::vector<std::uint8_t>& bytes) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

TEST(OsuLazerScannerTest, ParsesSyntheticRealmBeatmapSetsCollectionsAndStorageIni) {
    const std::string hOsu = "1111111111111111111111111111111111111111111111111111111111111111";
    const std::string hAud = "2222222222222222222222222222222222222222222222222222222222222222";
    const std::string hBg = "3333333333333333333333333333333333333333333333333333333333333333";
    const std::string hDel = "4444444444444444444444444444444444444444444444444444444444444444";

    SyntheticRealmBuilder b;

    // 1. class_File: keys 0..3 -> hashes (ArrayStringLong so 64-byte hashes fit cleanly)
    const std::uint64_t fileHashesRef = b.writeStringLongArray({hOsu, hAud, hBg, hDel});
    const std::uint64_t fileClusterRef = b.writeUint64Array({(4ull << 1u) | 1u, fileHashesRef}, true);
    const std::uint64_t fileTableRef = b.writeTable({"Hash"}, {0u}, fileClusterRef);

    // 2. class_RealmNamedFileUsage: keys 0..3 -> (ArrayKey = FileKey + 1, Filename; 0 = null link)
    const std::uint64_t nfuFileRef = b.writeUint64Array({1u, 2u, 3u, 4u}, false);
    const std::uint64_t nfuNameRef =
        b.writeStringLongArray({"Artist - Song (Mapper) [Hard].osu", "audio.ogg", "bg.jpg", "deleted.osu"});
    const std::uint64_t nfuClusterRef = b.writeUint64Array({(4ull << 1u) | 1u, nfuFileRef, nfuNameRef}, true);
    const std::uint64_t nfuTableRef = b.writeTable({"File", "Filename"}, {0u, 1u}, nfuClusterRef);

    // 3. class_BeatmapSet: row 0 active (files 0,1,2), row 1 DeletePending=1 (file 3)
    const std::uint64_t set0ListRef = b.writeUint64Array({0u, 1u, 2u}, false);
    const std::uint64_t set1ListRef = b.writeUint64Array({3u}, false);
    const std::uint64_t bsFilesRef = b.writeUint64Array({set0ListRef, set1ListRef}, true);
    const std::uint64_t bsDelRef = b.writeUint64Array({0u, 1u}, false);
    const std::uint64_t bsClusterRef = b.writeUint64Array({(2ull << 1u) | 1u, bsFilesRef, bsDelRef}, true);
    const std::uint64_t bsTableRef = b.writeTable({"Files", "DeletePending"}, {0u, 1u}, bsClusterRef);

    // 4. class_BeatmapCollection: "Favorites" -> 2 MD5 hashes
    const std::uint64_t colNameRef = b.writeStringShortArray({"Favorites"});
    const std::uint64_t colMd5ListRef =
        b.writeStringLongArray({"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA", "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"});
    const std::uint64_t colHashesRef = b.writeUint64Array({colMd5ListRef}, true);
    const std::uint64_t colClusterRef =
        b.writeUint64Array({(1ull << 1u) | 1u, colNameRef, colHashesRef}, true);
    const std::uint64_t colTableRef = b.writeTable({"Name", "BeatmapMD5Hashes"}, {0u, 1u}, colClusterRef);

    const std::vector<std::uint8_t> realmBytes =
        b.finalize({"class_File", "class_RealmNamedFileUsage", "class_BeatmapSet", "class_BeatmapCollection"},
                   {fileTableRef, nfuTableRef, bsTableRef, colTableRef});

    // Pure in-memory BeatmapSet extraction (DeletePending row must be excluded).
    const auto parsedSets = parseOsuLazerRealmBytes(realmBytes);
    ASSERT_TRUE(parsedSets.has_value()) << parsedSets.error().message;
    ASSERT_EQ(parsedSets->size(), 1u);
    ASSERT_EQ(parsedSets->front().files.size(), 3u);
    EXPECT_EQ(parsedSets->front().files[0].first, "Artist - Song (Mapper) [Hard].osu");
    EXPECT_EQ(parsedSets->front().files[0].second, hOsu);

    // Pure in-memory BeatmapCollection extraction (MD5 normalized to lowercase).
    const auto parsedCols = parseOsuLazerCollectionsBytes(realmBytes);
    ASSERT_TRUE(parsedCols.has_value()) << parsedCols.error().message;
    ASSERT_EQ(parsedCols->collections.size(), 1u);
    EXPECT_EQ(parsedCols->collections[0].name, "Favorites");
    ASSERT_EQ(parsedCols->collections[0].beatmaps.size(), 2u);
    EXPECT_EQ(parsedCols->collections[0].beatmaps[0], "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
    EXPECT_EQ(parsedCols->collections[0].beatmaps[1], "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");

    // End-to-end scanOsuLazerFolder + storage.ini redirect resolution on temp disk.
    TempDir dataDir("opus_lazer_data_test");
    TempDir appDataDir("opus_lazer_appdata_test");
    writeBytesFile(dataDir.path / "client.realm", realmBytes);
    const std::string osuText = "osu file format v14\n\n"
                                "[General]\n"
                                "AudioFilename: audio.ogg\n"
                                "Mode: 3\n\n"
                                "[Metadata]\n"
                                "Title: Synthetic Lazer Track\n"
                                "Artist: Opus Test\n"
                                "Creator: Tester\n"
                                "Version: 4K Hard\n\n"
                                "[Events]\n"
                                "0,0,\"bg.jpg\",0,0\n\n"
                                "[TimingPoints]\n"
                                "0,333.333,4,1,0,100,1,0\n";
    writeTextFile(dataDir.path / "files" / hOsu.substr(0, 1) / hOsu.substr(0, 2) / hOsu, osuText);
    writeTextFile(dataDir.path / "files" / hAud.substr(0, 1) / hAud.substr(0, 2) / hAud, "OggS");
    writeTextFile(dataDir.path / "files" / hBg.substr(0, 1) / hBg.substr(0, 2) / hBg, "JFIF");

    const std::u8string dataU8 = dataDir.path.u8string();
    writeTextFile(appDataDir.path / "storage.ini",
                  "FullPath = " + std::string(dataU8.begin(), dataU8.end()) + "\n");

    EXPECT_TRUE(isOsuLazerRoot(dataDir.path));
    EXPECT_FALSE(isOsuLazerRoot(appDataDir.path));
    const auto resolved = resolveOsuLazerRoot(appDataDir.path);
    ASSERT_TRUE(resolved.has_value());
    EXPECT_EQ(*resolved, dataDir.path);

    ScanStats stats;
    const auto chartSets = scanOsuLazerFolder(appDataDir.path, {}, &stats);
    ASSERT_EQ(chartSets.size(), 1u);
    EXPECT_EQ(stats.chartSets, 1u);
    EXPECT_EQ(stats.osuCharts, 1u);
    ASSERT_EQ(chartSets[0].charts.size(), 1u);
    EXPECT_EQ(chartSets[0].charts[0].title, "Synthetic Lazer Track");
    EXPECT_EQ(chartSets[0].charts[0].audioFile, "audio.ogg");
    EXPECT_EQ(chartSets[0].charts[0].background, "bg.jpg");
    EXPECT_EQ(chartSets[0].fileOverrides.count("audio.ogg"), 1u);
    EXPECT_EQ(chartSets[0].fileOverrides.count("bg.jpg"), 1u);

    const auto colsFromDisk = readOsuLazerCollections(appDataDir.path);
    ASSERT_TRUE(colsFromDisk.has_value());
    ASSERT_EQ(colsFromDisk->collections.size(), 1u);
    EXPECT_EQ(colsFromDisk->collections[0].name, "Favorites");
}

TEST(OsuLazerScannerTest, RejectsMalformedRealmSafely) {
    const std::vector<std::uint8_t> tooShort{1, 2, 3};
    EXPECT_FALSE(parseOsuLazerRealmBytes(tooShort).has_value());

    std::vector<std::uint8_t> badMagic(64, 0);
    std::memcpy(badMagic.data() + 16, "NOPE", 4);
    EXPECT_FALSE(parseOsuLazerRealmBytes(badMagic).has_value());

    std::vector<std::uint8_t> badTopRef(64, 0);
    std::memcpy(badTopRef.data() + 16, "T-DB", 4);
    badTopRef[20] = 24;
    badTopRef[21] = 24;
    badTopRef[0] = 0x80; // points past EOF
    EXPECT_FALSE(parseOsuLazerRealmBytes(badTopRef).has_value());
}

} // namespace
} // namespace opus::sources
