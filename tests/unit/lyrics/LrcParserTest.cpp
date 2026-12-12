// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/lyrics/LrcParser.h"

#include "opus/lyrics/JapaneseRomaji.h"
#include "opus/lyrics/LrcFormatter.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

namespace opus::lyrics {
namespace {

TEST(LrcParser, ParsesStandardTimestampsAndSortsMultiTagLines) {
    const Lyrics lrc = parseLrc("[ti:Test]\n"
                                "[ar:Artist]\n"
                                "[00:05.00][00:15.50]Chorus line\n"
                                "[00:10.250]Verse line\n");
    ASSERT_TRUE(lrc.synced);
    ASSERT_FALSE(lrc.wordSynced);
    // 0..5000 ms is >= 4000 ms -> leading interlude + 3 spoken lines.
    ASSERT_EQ(lrc.lines.size(), 4u);
    EXPECT_TRUE(lrc.lines[0].isInterlude);
    EXPECT_EQ(lrc.lines[0].startMs, 0);
    EXPECT_EQ(lrc.lines[0].endMs, 5000);

    EXPECT_FALSE(lrc.lines[1].isInterlude);
    EXPECT_EQ(lrc.lines[1].startMs, 5000);
    EXPECT_EQ(lrc.lines[1].text, "Chorus line");

    EXPECT_EQ(lrc.lines[2].startMs, 10250);
    EXPECT_EQ(lrc.lines[2].text, "Verse line");

    EXPECT_EQ(lrc.lines[3].startMs, 15500);
    EXPECT_EQ(lrc.lines[3].text, "Chorus line");
}

TEST(LrcParser, PairsSameTimestampLinesAsTranslation) {
    const Lyrics lrc = parseLrc("[00:01.00]夜に駆ける\n"
                                "[00:01.00]Racing into the Night\n"
                                "[00:03.50]沈むように\n");
    ASSERT_TRUE(lrc.synced);
    ASSERT_EQ(lrc.lines.size(), 2u);
    EXPECT_EQ(lrc.lines[0].text, "夜に駆ける");
    EXPECT_EQ(lrc.lines[0].translation, "Racing into the Night");
    EXPECT_EQ(lrc.lines[1].text, "沈むように");
    EXPECT_TRUE(lrc.lines[1].translation.empty());
}

TEST(LrcParser, AppliesOffsetAndRespectsLeadInLineLookup) {
    const Lyrics lrc = parseLrc("[offset:+500]\n"
                                "[00:02.00]First\n"
                                "[00:05.00]Second\n");
    ASSERT_TRUE(lrc.synced);
    EXPECT_EQ(lrc.offsetMs, 500);
    ASSERT_EQ(lrc.lines.size(), 2u);
    EXPECT_EQ(lrc.lines[0].startMs, 1500);
    EXPECT_EQ(lrc.lines[1].startMs, 4500);

    EXPECT_EQ(lrc.lineIndexAt(1.0, 0.0), -1);
    EXPECT_EQ(lrc.lineIndexAt(1.4, 0.12), 0); // 1.52 s >= 1.50 s with 120 ms lead
    EXPECT_EQ(lrc.lineIndexAt(4.4, 0.12), 1);
}

TEST(LrcParser, ParsesEnhancedWordByWordTimestamps) {
    const Lyrics lrc = parseLrc("[00:01.00]<00:01.00>Hel<00:01.40>lo <00:01.80>world<00:02.40>\n");
    ASSERT_TRUE(lrc.synced);
    ASSERT_TRUE(lrc.wordSynced);
    ASSERT_EQ(lrc.lines.size(), 1u);
    EXPECT_EQ(lrc.lines[0].text, "Hello world");
    ASSERT_EQ(lrc.lines[0].words.size(), 3u);
    EXPECT_EQ(lrc.lines[0].words[0].text, "Hel");
    EXPECT_EQ(lrc.lines[0].words[0].startMs, 1000);
    EXPECT_EQ(lrc.lines[0].words[0].endMs, 1400);
    EXPECT_EQ(lrc.lines[0].words[2].text, "world");
    EXPECT_EQ(lrc.lines[0].words[2].startMs, 1800);
    EXPECT_EQ(lrc.lines[0].words[2].endMs, 2400);
}

TEST(LrcParser, InsertsInterludeForLongSilenceGap) {
    const Lyrics lrc = parseLrc("[00:01.00]Line A\n"
                                "[00:03.00]\n"
                                "[00:09.00]Line B\n");
    ASSERT_TRUE(lrc.synced);
    ASSERT_EQ(lrc.lines.size(), 3u);
    EXPECT_EQ(lrc.lines[0].text, "Line A");
    EXPECT_EQ(lrc.lines[0].endMs, 3000);
    EXPECT_TRUE(lrc.lines[1].isInterlude);
    EXPECT_EQ(lrc.lines[1].startMs, 3000);
    EXPECT_EQ(lrc.lines[1].endMs, 9000);
    EXPECT_EQ(lrc.lines[2].text, "Line B");
}

TEST(LrcParser, FallsBackToUnsyncedPlainText) {
    const Lyrics lrc = parseLrc("First line\n\nSecond line\r\n");
    EXPECT_FALSE(lrc.synced);
    ASSERT_EQ(lrc.lines.size(), 2u);
    EXPECT_EQ(lrc.lines[0].text, "First line");
    EXPECT_EQ(lrc.lines[1].text, "Second line");
    EXPECT_EQ(lrc.lineIndexAt(1.0), -1);
}

TEST(LrcParser, LoadsUtf8BomSidecarFile) {
    const auto dir = std::filesystem::temp_directory_path() / "opus_lrc_test";
    std::filesystem::create_directories(dir);
    const auto audio = dir / "track.flac";
    const auto lrcFile = dir / "track.lrc";
    {
        std::ofstream out(lrcFile, std::ios::binary);
        out << "\xEF\xBB\xBF[00:01.00]余晖序曲\n";
    }
    const auto loaded = loadSidecarLyrics(audio);
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);

    ASSERT_TRUE(loaded.has_value());
    ASSERT_TRUE(loaded->synced);
    ASSERT_EQ(loaded->lines.size(), 1u);
    EXPECT_EQ(loaded->lines[0].text, "余晖序曲");
}

TEST(LrcParser, TtmlParsesWordSyncEntitiesAndTranslation) {
    constexpr std::string_view kTtml = R"xml(<?xml version="1.0" encoding="UTF-8"?>
<tt xmlns="http://www.w3.org/ns/ttml" xmlns:ttm="http://www.w3.org/ns/ttml#metadata">
  <body>
    <div>
      <p begin="00:05.000" end="00:08.500">
        <span begin="00:05.000" end="00:06.200">Rock</span> <span begin="00:06.200" end="00:07.000">&amp;</span> <span begin="00:07.000" end="00:08.500">Roll&#39;s</span>
        <span ttm:role="x-translation">摇滚乐</span>
      </p>
      <p begin="10.5s" dur="2.0s">Plain timed line</p>
    </div>
  </body>
</tt>)xml";

    const Lyrics parsed = parseLyrics(kTtml);
    ASSERT_TRUE(parsed.synced);
    ASSERT_TRUE(parsed.wordSynced);
    // 0 -> 5000 ms gap inserts an interlude item before line 1.
    ASSERT_EQ(parsed.lines.size(), 3u);
    EXPECT_TRUE(parsed.lines[0].isInterlude);
    EXPECT_EQ(parsed.lines[1].startMs, 5000);
    EXPECT_EQ(parsed.lines[1].endMs, 8500);
    EXPECT_EQ(parsed.lines[1].text, "Rock & Roll's");
    EXPECT_EQ(parsed.lines[1].translation, "摇滚乐");
    ASSERT_EQ(parsed.lines[1].words.size(), 3u);
    EXPECT_EQ(parsed.lines[1].words[0].text, "Rock ");
    EXPECT_EQ(parsed.lines[1].words[1].text, "& ");
    EXPECT_EQ(parsed.lines[1].words[2].text, "Roll's");
    EXPECT_EQ(parsed.lines[2].startMs, 10500);
    EXPECT_EQ(parsed.lines[2].endMs, 12500);
    EXPECT_EQ(parsed.lines[2].text, "Plain timed line");
}

TEST(LrcParser, YrcParsesWordSyncAndSkipsJsonCredits) {
    constexpr std::string_view kYrc = "{\"t\":0,\"c\":[{\"tx\":\"作词: Opus\"}]}\n"
                                      "[1000,2500](1000,600,0)Hello (1600,900,0)world\n"
                                      "[8000,1500](8000,500,0)星(8500,1000,0)空\n";

    const Lyrics parsed = parseLyrics(kYrc);
    ASSERT_TRUE(parsed.synced);
    ASSERT_TRUE(parsed.wordSynced);
    // Line 1 ends at 3500, line 2 starts at 8000 -> 4500 ms interlude inserted.
    ASSERT_EQ(parsed.lines.size(), 3u);
    EXPECT_EQ(parsed.lines[0].text, "Hello world");
    ASSERT_EQ(parsed.lines[0].words.size(), 2u);
    EXPECT_EQ(parsed.lines[0].words[0].startMs, 1000);
    EXPECT_EQ(parsed.lines[0].words[0].endMs, 1600);
    EXPECT_EQ(parsed.lines[0].words[0].text, "Hello ");
    EXPECT_EQ(parsed.lines[0].words[1].text, "world");
    EXPECT_TRUE(parsed.lines[1].isInterlude);
    EXPECT_EQ(parsed.lines[2].text, "星空");
    ASSERT_EQ(parsed.lines[2].words.size(), 2u);
}

TEST(LrcParser, SidecarPrefersTtmlOverLrc) {
    const auto dir = std::filesystem::temp_directory_path() / "opus_ttml_sidecar_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir);
    const auto audio = dir / "song.flac";
    {
        std::ofstream lrcOut(dir / "song.lrc", std::ios::binary);
        lrcOut << "[00:01.00]Plain LRC\n";
        std::ofstream ttmlOut(dir / "song.ttml", std::ios::binary);
        ttmlOut
            << R"(<tt><body><div><p begin="00:01.000" end="00:03.000"><span begin="00:01.000" end="00:02.000">Word</span></p></div></body></tt>)";
    }
    const auto loaded = loadSidecarLyrics(audio);
    std::filesystem::remove_all(dir, ec);

    ASSERT_TRUE(loaded.has_value());
    EXPECT_TRUE(loaded->wordSynced);
    ASSERT_EQ(loaded->lines.size(), 1u);
    EXPECT_EQ(loaded->lines[0].text, "Word");
}

TEST(LrcFormatter, FormatsTimestampsSerializesAndRoundTripsStudioDrafts) {
    EXPECT_EQ(formatLrcTimestamp(0), "[00:00.00]");
    EXPECT_EQ(formatLrcTimestamp(65432), "[01:05.43]");

    const Lyrics parsed = parseLyrics("[00:12.50]First line\n[00:12.50]第一行\n[00:18.00]Second line\n");
    const std::string exported = serializeLrc(parsed);
    EXPECT_NE(exported.find("[00:12.50]First line"), std::string::npos);
    EXPECT_NE(exported.find("[00:12.50]第一行"), std::string::npos);
    EXPECT_NE(exported.find("[00:18.00]Second line"), std::string::npos);

    auto draft = parseDraftLines("[ti:Demo]\n[00:02.50]Timed line\nPlain unstamped line\n");
    ASSERT_EQ(draft.size(), 2u);
    EXPECT_EQ(draft[0].timeMs, 2500);
    EXPECT_EQ(draft[0].text, "Timed line");
    EXPECT_EQ(draft[1].timeMs, -1);
    EXPECT_EQ(draft[1].text, "Plain unstamped line");

    draft[1].timeMs = 5750;
    const std::string built = formatDraftLines(draft);
    EXPECT_EQ(built, "[00:02.50]Timed line\n[00:05.75]Plain unstamped line\n");
}

TEST(LrcParser, RejectsBinaryFilesWithNullBytes) {
    const std::filesystem::path tmp = std::filesystem::temp_directory_path() / "opus_binary_fake.lrc";
    {
        std::ofstream out(tmp, std::ios::binary);
        const char garbage[] = {'\x89', 'P', 'N', 'G', '\0', '\x1A', 'x', 'y', 'z'};
        out.write(garbage, sizeof(garbage));
    }
    const auto res = loadLyricsFile(tmp);
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    EXPECT_FALSE(res.has_value());
}

TEST(LrcParser, MergesBilingualLinesWithinSmallTimestampJitterAndGeneratesJapaneseRomaji) {
    // 20 ms jitter between Japanese original and Chinese translation must still collapse into one line.
    const Lyrics parsed =
        parseLyrics("[00:10.00]さくらのはなびら\n[00:10.02]樱花的花瓣\n[00:15.00]纯中文歌词\n");
    ASSERT_EQ(parsed.lines.size(), 3u); // interlude + 2 vocal lines
    EXPECT_EQ(parsed.lines[1].text, "さくらのはなびら");
    EXPECT_EQ(parsed.lines[1].translation, "樱花的花瓣");

    Lyrics copy = parsed;
    populateJapaneseRomaji(copy);
    EXPECT_FALSE(copy.lines[1].romaji.empty());
    EXPECT_NE(copy.lines[1].romaji.find("sakura"), std::string::npos);
    ASSERT_FALSE(copy.lines[1].romajiSegments.empty());
    std::string rebuilt;
    bool hasNonEmptyRuby = false;
    for (const RubySegment& seg : copy.lines[1].romajiSegments) {
        rebuilt += seg.text;
        if (!seg.romaji.empty()) {
            hasNonEmptyRuby = true;
        }
    }
    EXPECT_EQ(rebuilt, copy.lines[1].text);
    EXPECT_TRUE(hasNonEmptyRuby);
    // Pure Chinese line (no Kana) must NOT be converted as Japanese.
    EXPECT_TRUE(copy.lines[2].romaji.empty());
    EXPECT_TRUE(copy.lines[2].romajiSegments.empty());

    // Explicit [roma] track (e.g. curated romalrc) takes precedence over machine Romaji, and credit headers
    // are skipped.
    Lyrics curated = parseLyrics("[00:00.84]编曲 : 井ノ原智\n[03:19.44]故 刀となり花と生きて\n"
                                 "[03:19.44]故化作刀刃与花共生\n"
                                 "[03:19.44][roma]yu e ka ta na to na ri ha na to i ki te\n");
    populateJapaneseRomaji(curated);
    ASSERT_EQ(curated.lines.size(), 2u);
    EXPECT_TRUE(curated.lines[0].romaji.empty());
    EXPECT_EQ(curated.lines[1].translation, "故化作刀刃与花共生");
    EXPECT_EQ(curated.lines[1].romaji, "yu e ka ta na to na ri ha na to i ki te");

    EXPECT_TRUE(containsJapaneseKana("青い空の向こうへ"));
    EXPECT_FALSE(containsJapaneseKana("纯中文歌词"));
    EXPECT_EQ(kanaToRomaji("せんぼんざくら"), "senbonzakura");
    EXPECT_EQ(kanaToRomaji("ずっと"), "zutto");
}

TEST(LrcParser, NormalizesSimplifiedChineseKanjiInJapaneseLyricsWithoutLeakingRawKanji) {
    // Real-world NetEase/QQ Japanese lyrics (Euthanasia — Himawari) often mix Simplified Chinese
    // characters (纹, 伤, 闭, 饮, 终, 优, 绽, 时, 间, 离, 还, 连, 许, 鸣) into Japanese lines.
    const Lyrics parsed = parseLyrics("[00:26.90]静寂に落ちた雫は\n"
                                      "[00:32.98]波纹を描き消えた\n"
                                      "[00:39.37]感伤の小波(さざなみ)に抱かれ\n"
                                      "[00:45.41]私は目を闭じた\n"
                                      "[00:57.01]そっと 饮み干して\n"
                                      "[01:17.07]一つの终わり 儚くて优しい\n"
                                      "[01:42.40]绽びた时间の中で\n"
                                      "[01:48.71]繋いだ指も离れ\n"
                                      "[01:55.47]感伤の残骸はやがて\n"
                                      "[02:01.01]土へと还るでしょう\n"
                                      "[02:51.71]深い闇から 私を连れだした\n"
                                      "[02:58.48]その手を ずっと离せずにいた\n"
                                      "[03:04.90]それはきっと 许されぬ罪\n"
                                      "[03:11.17]鸣り止まない La folia\n");

    Lyrics lyrics = parsed;
    populateJapaneseRomaji(lyrics);

    auto hasCjkIdeograph = [](std::string_view utf8) -> bool {
        for (std::size_t i = 0; i < utf8.size();) {
            const auto b0 = static_cast<unsigned char>(utf8[i]);
            char32_t cp = b0;
            if (b0 < 0x80) {
                ++i;
            } else if ((b0 & 0xE0) == 0xC0 && i + 1 < utf8.size()) {
                cp = ((b0 & 0x1Fu) << 6) | (static_cast<unsigned char>(utf8[i + 1]) & 0x3Fu);
                i += 2;
            } else if ((b0 & 0xF0) == 0xE0 && i + 2 < utf8.size()) {
                cp = ((b0 & 0x0Fu) << 12) | ((static_cast<unsigned char>(utf8[i + 1]) & 0x3Fu) << 6) |
                     (static_cast<unsigned char>(utf8[i + 2]) & 0x3Fu);
                i += 3;
            } else if ((b0 & 0xF8) == 0xF0 && i + 3 < utf8.size()) {
                cp = ((b0 & 0x07u) << 18) | ((static_cast<unsigned char>(utf8[i + 1]) & 0x3Fu) << 12) |
                     ((static_cast<unsigned char>(utf8[i + 2]) & 0x3Fu) << 6) |
                     (static_cast<unsigned char>(utf8[i + 3]) & 0x3Fu);
                i += 4;
            } else {
                ++i;
            }
            if ((cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0x3400 && cp <= 0x4DBF) ||
                (cp >= 0xF900 && cp <= 0xFAFF) || cp == 0x3005) {
                return true;
            }
        }
        return false;
    };

    for (const LyricLine& line : lyrics.lines) {
        if (line.isInterlude) {
            continue;
        }
        EXPECT_FALSE(line.romaji.empty()) << "Line had empty romaji: " << line.text;
        EXPECT_FALSE(hasCjkIdeograph(line.romaji))
            << "Raw Kanji leaked into flat romaji for [" << line.text << "] -> [" << line.romaji << "]";

        std::string rebuilt;
        for (const RubySegment& seg : line.romajiSegments) {
            rebuilt += seg.text;
            EXPECT_FALSE(hasCjkIdeograph(seg.romaji))
                << "Raw Kanji leaked into Ruby segment [" << seg.text << "] -> [" << seg.romaji << "]";
        }
        EXPECT_EQ(rebuilt, line.text) << "Ruby segments must preserve exact original lyric text";
    }

#ifdef _WIN32
    // Verify Windows MSIME.Japan accurately reads the normalized Japanese words & compounds.
    auto compactRomajiFor = [&](std::string_view text) -> std::string {
        for (const LyricLine& line : lyrics.lines) {
            if (line.text == text) {
                std::string compact;
                compact.reserve(line.romaji.size());
                for (const char c : line.romaji) {
                    if (c != ' ') {
                        compact.push_back(c);
                    }
                }
                return compact;
            }
        }
        return {};
    };
    EXPECT_NE(compactRomajiFor("波纹を描き消えた").find("hamon"), std::string::npos);
    EXPECT_NE(compactRomajiFor("感伤の小波(さざなみ)に抱かれ").find("kanshou"), std::string::npos);
    EXPECT_NE(compactRomajiFor("私は目を闭じた").find("tojita"), std::string::npos);
    EXPECT_NE(compactRomajiFor("そっと 饮み干して").find("nomihoshite"), std::string::npos);
    EXPECT_NE(compactRomajiFor("一つの终わり 儚くて优しい").find("owari"), std::string::npos);
    EXPECT_NE(compactRomajiFor("一つの终わり 儚くて优しい").find("hakanakuteyasashii"), std::string::npos);
    EXPECT_NE(compactRomajiFor("绽びた时间の中で").find("jikan"), std::string::npos);
    EXPECT_NE(compactRomajiFor("繋いだ指も离れ").find("tsunaidayubimohanare"), std::string::npos);
    EXPECT_NE(compactRomajiFor("土へと还るでしょう").find("kaeru"), std::string::npos);
    EXPECT_NE(compactRomajiFor("深い闇から 私を连れだした").find("tsure"), std::string::npos);
    EXPECT_NE(compactRomajiFor("その手を ずっと离せずにいた").find("zuttohanasezu"), std::string::npos);
    EXPECT_NE(compactRomajiFor("それはきっと 许されぬ罪").find("yurusarenu"), std::string::npos);
    EXPECT_NE(compactRomajiFor("鸣り止まない La folia").find("nari"), std::string::npos);
#endif
}

} // namespace
} // namespace opus::lyrics
