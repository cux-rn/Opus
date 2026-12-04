// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/sources/OsuDbParser.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace opus::sources {
namespace {

class OsuDbBuilder {
public:
    void u8(std::uint8_t v) { buf.push_back(v); }
    void u16(std::uint16_t v) {
        buf.push_back(static_cast<std::uint8_t>(v & 0xFFu));
        buf.push_back(static_cast<std::uint8_t>((v >> 8u) & 0xFFu));
    }
    void u32(std::uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            buf.push_back(static_cast<std::uint8_t>((v >> (i * 8)) & 0xFFu));
        }
    }
    void u64(std::uint64_t v) {
        u32(static_cast<std::uint32_t>(v & 0xFFFFFFFFu));
        u32(static_cast<std::uint32_t>(v >> 32u));
    }
    void f32(float v) {
        std::uint32_t bits = 0;
        std::memcpy(&bits, &v, sizeof(float));
        u32(bits);
    }
    void f64(double v) {
        std::uint64_t bits = 0;
        std::memcpy(&bits, &v, sizeof(double));
        u64(bits);
    }
    void str(const std::string& s) {
        if (s.empty()) {
            u8(0x00u);
            return;
        }
        u8(0x0Bu);
        std::size_t n = s.size();
        do {
            std::uint8_t b = static_cast<std::uint8_t>(n & 0x7Fu);
            n >>= 7u;
            if (n != 0u) {
                b |= 0x80u;
            }
            u8(b);
        } while (n != 0u);
        buf.insert(buf.end(), s.begin(), s.end());
    }

    std::vector<std::uint8_t> buf;
};

std::vector<std::uint8_t> buildSyntheticOsuDb(std::uint32_t version, const std::string& md5,
                                              std::uint8_t mode, float cs, double sr) {
    OsuDbBuilder b;
    b.u32(version);
    b.u32(1); // folders
    b.u8(1);  // unlocked
    b.u64(0); // unlock date
    b.str("Tester");
    b.u32(1); // beatmap count

    b.str("Artist");
    b.str("");
    b.str("Song");
    b.str("");
    b.str("Mapper");
    b.str("Insane");
    b.str("audio.mp3");
    b.str(md5);
    b.str("map.osu");
    b.u8(4); // ranked
    b.u16(100);
    b.u16(50);
    b.u16(1);
    b.u64(0); // last modified
    b.f32(9.0f);
    b.f32(cs);
    b.f32(6.0f);
    b.f32(8.0f);
    b.f64(1.4); // slider velocity

    for (int m = 0; m < 4; ++m) {
        if (m == mode) {
            b.u32(1); // 1 mod pair (NoMod)
            b.u8(0x08u);
            b.u32(0u); // NoMod
            b.u8(version >= 20250107u ? 0x0Cu : 0x0Du);
            if (version >= 20250107u) {
                b.f32(static_cast<float>(sr));
            } else {
                b.f64(sr);
            }
        } else {
            b.u32(0);
        }
    }

    b.u32(120); // drain
    b.u32(130000);
    b.u32(45000); // preview
    b.u32(0);     // timing points
    b.u32(101);
    b.u32(202);
    b.u32(0);
    b.u8(9);
    b.u8(9);
    b.u8(9);
    b.u8(9);
    b.u16(0);
    b.f32(0.7f);
    b.u8(mode);
    b.str("Anime");
    b.str("tag1 tag2");
    b.u16(0);
    b.str("");
    b.u8(0);
    b.u64(0);
    b.u8(0);
    b.str("202 Artist - Song");
    b.u64(0);
    b.u8(0);
    b.u8(0);
    b.u8(0);
    b.u8(0);
    b.u8(0);
    b.u32(0);
    b.u8(0);
    b.u32(4); // permissions footer
    return b.buf;
}

TEST(OsuDbParserTest, ParsesFloat64LegacyAndFloat32ModernOsuDbStarRatings) {
    const auto oldBytes = buildSyntheticOsuDb(20240601u, "ABCDEF0123456789ABCDEF0123456789", 0u, 4.2f, 5.84);
    const auto oldRes = parseOsuDbBytes(oldBytes);
    ASSERT_TRUE(oldRes.has_value()) << oldRes.error().message;
    ASSERT_EQ(oldRes->size(), 1u);
    const auto& e0 = oldRes->at("abcdef0123456789abcdef0123456789");
    EXPECT_EQ(e0.mode, 0);
    EXPECT_NEAR(e0.starRating, 5.84, 1e-3);
    EXPECT_NEAR(e0.circleSize, 4.2, 1e-3);

    const auto newBytes = buildSyntheticOsuDb(20261118u, "11112222333344445555666677778888", 3u, 4.0f, 7.56);
    const auto newRes = parseOsuDbBytes(newBytes);
    ASSERT_TRUE(newRes.has_value()) << newRes.error().message;
    ASSERT_EQ(newRes->size(), 1u);
    const auto& e1 = newRes->at("11112222333344445555666677778888");
    EXPECT_EQ(e1.mode, 3);
    EXPECT_NEAR(e1.starRating, 7.56, 1e-2);
    EXPECT_NEAR(e1.circleSize, 4.0, 1e-3);
}

TEST(OsuDbParserTest, RejectsMalformedOsuDbSafely) {
    const std::vector<std::uint8_t> shortBuf{1, 2, 3, 4};
    EXPECT_FALSE(parseOsuDbBytes(shortBuf).has_value());
    const std::vector<std::uint8_t> badVer(64, 0);
    EXPECT_FALSE(parseOsuDbBytes(badVer).has_value());
}

} // namespace
} // namespace opus::sources
