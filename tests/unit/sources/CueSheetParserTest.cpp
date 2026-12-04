// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/sources/CueSheetParser.h"

#include <gtest/gtest.h>

namespace opus::sources {
namespace {

TEST(CueSheetParser, ParsesSingleFileLosslessAlbumWithPreciseFrameTimings) {
    static constexpr const char* kSampleCue = "\xEF\xBB\xBF"
                                              "REM GENRE Electronic\r\n"
                                              "REM DATE 2024\r\n"
                                              "PERFORMER \"Camellia\"\r\n"
                                              "TITLE \"Ashed Wings\"\r\n"
                                              "FILE \"Ashed Wings.flac\" WAVE\r\n"
                                              "  TRACK 01 AUDIO\r\n"
                                              "    TITLE \"Intro\"\r\n"
                                              "    INDEX 01 00:00:00\r\n"
                                              "  TRACK 02 AUDIO\r\n"
                                              "    TITLE \"Flamewall\"\r\n"
                                              "    PERFORMER \"Camellia feat. Nanahira\"\r\n"
                                              "    INDEX 00 01:30:00\r\n"
                                              "    INDEX 01 01:32:15\r\n"
                                              "  TRACK 03 AUDIO\r\n"
                                              "    TITLE \"Finale\"\r\n"
                                              "    INDEX 01 05:10:00\r\n";

    const auto parsed = parseCueSheetText(kSampleCue);
    ASSERT_TRUE(parsed.has_value()) << parsed.error().message;
    EXPECT_EQ(parsed->title, "Ashed Wings");
    EXPECT_EQ(parsed->performer, "Camellia");
    EXPECT_EQ(parsed->genre, "Electronic");
    EXPECT_EQ(parsed->date, "2024");
    ASSERT_EQ(parsed->tracks.size(), 3u);

    EXPECT_EQ(parsed->tracks[0].number, 1);
    EXPECT_EQ(parsed->tracks[0].title, "Intro");
    EXPECT_EQ(parsed->tracks[0].performer, "Camellia");
    EXPECT_EQ(parsed->tracks[0].file, "Ashed Wings.flac");
    EXPECT_DOUBLE_EQ(parsed->tracks[0].startSeconds, 0.0);
    EXPECT_DOUBLE_EQ(parsed->tracks[0].endSeconds, 90.0); // Track 2 INDEX 00 pregap

    EXPECT_EQ(parsed->tracks[1].number, 2);
    EXPECT_EQ(parsed->tracks[1].performer, "Camellia feat. Nanahira");
    EXPECT_NEAR(parsed->tracks[1].startSeconds, 92.2, 1e-6); // 1m 32s + 15/75s
    EXPECT_DOUBLE_EQ(parsed->tracks[1].endSeconds, 310.0);

    EXPECT_EQ(parsed->tracks[2].number, 3);
    EXPECT_DOUBLE_EQ(parsed->tracks[2].startSeconds, 310.0);
    EXPECT_DOUBLE_EQ(parsed->tracks[2].endSeconds, -1.0);
}

TEST(CueSheetParser, RejectsEmptyCueSheet) {
    const auto parsed = parseCueSheetText("TITLE \"Empty\"\n");
    EXPECT_FALSE(parsed.has_value());
}

TEST(CueSheetParser, ParsesEmbeddedCueSheetWithoutFileDirective) {
    // Embedded Vorbis CUESHEET comments frequently omit FILE or reference a placeholder name.
    constexpr std::string_view kEmbedded = "TITLE \"Embedded Album\"\n"
                                           "PERFORMER \"Album Artist\"\n"
                                           "TRACK 01 AUDIO\n"
                                           "  TITLE \"Opening\"\n"
                                           "  INDEX 01 00:00:00\n"
                                           "TRACK 02 AUDIO\n"
                                           "  TITLE \"Finale\"\n"
                                           "  PERFORMER \"Guest Artist\"\n"
                                           "  INDEX 01 02:30:00\n";

    const auto parsed = parseCueSheetText(kEmbedded);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_EQ(parsed->tracks.size(), 2u);
    EXPECT_EQ(parsed->tracks[0].title, "Opening");
    EXPECT_EQ(parsed->tracks[0].performer, "Album Artist");
    EXPECT_DOUBLE_EQ(parsed->tracks[0].startSeconds, 0.0);
    EXPECT_DOUBLE_EQ(parsed->tracks[0].endSeconds, 150.0);
    EXPECT_EQ(parsed->tracks[1].title, "Finale");
    EXPECT_EQ(parsed->tracks[1].performer, "Guest Artist");
    EXPECT_DOUBLE_EQ(parsed->tracks[1].startSeconds, 150.0);
    EXPECT_DOUBLE_EQ(parsed->tracks[1].endSeconds, -1.0);
}

} // namespace
} // namespace opus::sources
