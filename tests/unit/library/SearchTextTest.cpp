// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/library/SearchText.h"

#include <gtest/gtest.h>

namespace opus::library {
namespace {

TEST(SearchText, ConvertsHiraganaAndKatakanaToHepburnRomaji) {
    EXPECT_EQ(toPhoneticTokens("せんぼんざくら"), "senbonzakura");
    EXPECT_EQ(toPhoneticTokens("しゃくねつ"), "shakunetsu");
    EXPECT_EQ(toPhoneticTokens("マッチ"), "matchi");
    EXPECT_EQ(toPhoneticTokens("ファイナル"), "fainaru");
}

TEST(SearchText, ConvertsHanziToFullPinyinAndInitials) {
    const std::string py = toPhoneticTokens("青花瓷");
    EXPECT_NE(py.find("qinghuaci"), std::string::npos);
    EXPECT_NE(py.find("qhc"), std::string::npos);

    const std::string artist = toPhoneticTokens("周杰伦");
    EXPECT_NE(artist.find("zhoujielun"), std::string::npos);
    EXPECT_NE(artist.find("zjl"), std::string::npos);
}

TEST(SearchText, NormalizesFullWidthAndLatinDiacritics) {
    EXPECT_EQ(normalizeSearchText("ＡＢＣ　Café Über"), "abc cafe uber");
}

TEST(SearchText, BuildSearchKeyMatchesOriginalPinyinAndRomaji) {
    const std::string key =
        buildSearchKey("千本桜 / せんぼんざくら", "黒うさP", "", "Mapper", "Senbonzakura");
    EXPECT_NE(key.find("qianbenying"), std::string::npos);
    EXPECT_NE(key.find("qby"), std::string::npos);
    EXPECT_NE(key.find("senbonzakura"), std::string::npos);
    EXPECT_NE(key.find("mapper"), std::string::npos);
}

} // namespace
} // namespace opus::library
