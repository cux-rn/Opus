// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/sources/OsuCollectionParser.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace opus::sources {
namespace {

void pushInt32(std::vector<std::uint8_t>& out, std::int32_t v) {
    const auto u = static_cast<std::uint32_t>(v);
    out.push_back(static_cast<std::uint8_t>(u & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((u >> 8) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((u >> 16) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((u >> 24) & 0xFFu));
}

void pushOsuString(std::vector<std::uint8_t>& out, const std::string& s) {
    if (s.empty()) {
        out.push_back(0x00);
        return;
    }
    out.push_back(0x0B);
    std::size_t len = s.size();
    do {
        std::uint8_t byte = static_cast<std::uint8_t>(len & 0x7Fu);
        len >>= 7;
        if (len > 0) {
            byte |= 0x80u;
        }
        out.push_back(byte);
    } while (len > 0);
    out.insert(out.end(), s.begin(), s.end());
}

TEST(OsuCollectionParser, Md5MatchesRfc1321TestVectors) {
    EXPECT_EQ(md5Hex(""), "d41d8cd98f00b204e9800998ecf8427e");
    EXPECT_EQ(md5Hex("a"), "0cc175b9c0f1b6a831c399e269772661");
    EXPECT_EQ(md5Hex("abc"), "900150983cd24fb0d6963f7d28e17f72");
    EXPECT_EQ(md5Hex("message digest"), "f96b697d7cb7938d525a2f31aaf161d0");
    EXPECT_EQ(md5Hex("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789"),
              "d174ab98d277d9f5a5611c2c9f419d9f");
}

TEST(OsuCollectionParser, ParsesValidBinaryCollections) {
    std::vector<std::uint8_t> buf;
    pushInt32(buf, 20260101);
    pushInt32(buf, 2);

    pushOsuString(buf, "Favorites");
    pushInt32(buf, 2);
    pushOsuString(buf, "AABBCCDDEEFF00112233445566778899");
    pushOsuString(buf, "0123456789abcdef0123456789abcdef");

    pushOsuString(buf, "日本語コレクション");
    pushInt32(buf, 1);
    pushOsuString(buf, "deadbeefdeadbeefdeadbeefdeadbeef");

    const auto parsed = parseOsuCollectionBytes(buf);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->version, 20260101);
    ASSERT_EQ(parsed->collections.size(), 2u);
    EXPECT_EQ(parsed->collections[0].name, "Favorites");
    ASSERT_EQ(parsed->collections[0].beatmaps.size(), 2u);
    EXPECT_EQ(parsed->collections[0].beatmaps[0], "aabbccddeeff00112233445566778899");
    EXPECT_EQ(parsed->collections[1].name, "日本語コレクション");
    EXPECT_EQ(parsed->collections[1].beatmaps[0], "deadbeefdeadbeefdeadbeefdeadbeef");
}

TEST(OsuCollectionParser, RejectsTruncatedData) {
    const std::vector<std::uint8_t> truncated{0x01, 0x02, 0x03};
    const auto parsed = parseOsuCollectionBytes(truncated);
    ASSERT_FALSE(parsed.has_value());
    EXPECT_EQ(parsed.error().code, ErrorCode::Corrupt);
}

TEST(OsuCollectionParser, SerializesAndRoundTripsUnicodeAndLongStrings) {
    OsuCollections orig;
    orig.version = 20261118;
    OsuCollection c1;
    c1.name = std::string(140, 'A') + " 日本語"; // Exercises multi-byte ULEB128 (> 127 bytes)
    c1.beatmaps = {"AABBCCDDEEFF00112233445566778899", "0123456789abcdef0123456789abcdef"};
    OsuCollection c2;
    c2.name = "Speed Training";
    c2.beatmaps = {"deadbeefdeadbeefdeadbeefdeadbeef"};
    orig.collections = {c1, c2};

    const auto bytes = serializeOsuCollections(orig);
    const auto reparsed = parseOsuCollectionBytes(bytes);
    ASSERT_TRUE(reparsed.has_value());
    EXPECT_EQ(reparsed->version, 20261118);
    ASSERT_EQ(reparsed->collections.size(), 2u);
    EXPECT_EQ(reparsed->collections[0].name, c1.name);
    ASSERT_EQ(reparsed->collections[0].beatmaps.size(), 2u);
    EXPECT_EQ(reparsed->collections[0].beatmaps[0], "aabbccddeeff00112233445566778899");
    EXPECT_EQ(reparsed->collections[1].name, "Speed Training");
    EXPECT_EQ(reparsed->collections[1].beatmaps[0], "deadbeefdeadbeefdeadbeefdeadbeef");
}

TEST(OsuCollectionParser, ExportCreatesMandatoryBackupMergesAndRefusesCorruptFile) {
    namespace fs = std::filesystem;
    const fs::path tempDir = fs::temp_directory_path() / "opus_osu_col_export_test";
    std::error_code ec;
    fs::remove_all(tempDir, ec);
    fs::create_directories(tempDir, ec);
    const fs::path dbPath = tempDir / "collection.db";

    // 1. Exporting to a fresh path creates a valid collection.db with no backup needed.
    OsuCollection initial;
    initial.name = "Existing Favorites";
    initial.beatmaps = {"11111111111111111111111111111111"};
    const auto first = exportOsuCollectionDb(dbPath, initial);
    ASSERT_TRUE(first.has_value()) << first.error().message;
    EXPECT_TRUE(first->backupPath.empty());
    EXPECT_EQ(first->exportedBeatmaps, 1);
    EXPECT_EQ(first->totalCollections, 1);
    EXPECT_FALSE(first->replacedExisting);

    // Capture exact original bytes to prove backup is bit-identical.
    std::vector<std::uint8_t> origBytes;
    {
        std::ifstream in(dbPath, std::ios::binary);
        origBytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    // 2. Exporting a new collection merges with existing and MUST create a timestamped .bak copy first.
    OsuCollection added;
    added.name = "Opus Playlist";
    added.beatmaps = {"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
                      "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"};
    const auto second = exportOsuCollectionDb(dbPath, added);
    ASSERT_TRUE(second.has_value()) << second.error().message;
    EXPECT_FALSE(second->backupPath.empty());
    ASSERT_TRUE(fs::exists(second->backupPath));
    EXPECT_EQ(second->exportedBeatmaps, 2); // Deduplicated case-insensitively
    EXPECT_EQ(second->totalCollections, 2);
    EXPECT_FALSE(second->replacedExisting);

    std::vector<std::uint8_t> backupBytes;
    {
        std::ifstream in(second->backupPath, std::ios::binary);
        backupBytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    EXPECT_EQ(backupBytes, origBytes);

    const auto merged = readOsuCollections(dbPath);
    ASSERT_TRUE(merged.has_value());
    ASSERT_EQ(merged->collections.size(), 2u);
    EXPECT_EQ(merged->collections[0].name, "Existing Favorites");
    EXPECT_EQ(merged->collections[1].name, "Opus Playlist");
    ASSERT_EQ(merged->collections[1].beatmaps.size(), 2u);

    // 3. Re-exporting the same collection name updates it in-place without duplicating.
    OsuCollection updated;
    updated.name = "Opus Playlist";
    updated.beatmaps = {"cccccccccccccccccccccccccccccccc"};
    const auto third = exportOsuCollectionDb(dbPath, updated);
    ASSERT_TRUE(third.has_value()) << third.error().message;
    EXPECT_TRUE(third->replacedExisting);
    EXPECT_EQ(third->totalCollections, 2);
    EXPECT_FALSE(third->backupPath.empty());
    EXPECT_NE(third->backupPath, second->backupPath);

    // 4. Corrupt existing collection.db is refused — never clobbered.
    const fs::path corruptPath = tempDir / "corrupt_collection.db";
    {
        std::ofstream out(corruptPath, std::ios::binary | std::ios::trunc);
        out.write("\x01\x02\x03", 3);
    }
    const auto refused = exportOsuCollectionDb(corruptPath, added);
    ASSERT_FALSE(refused.has_value());
    EXPECT_EQ(refused.error().code, ErrorCode::Corrupt);

    fs::remove_all(tempDir, ec);
}

} // namespace
} // namespace opus::sources
