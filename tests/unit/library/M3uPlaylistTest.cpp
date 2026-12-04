// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/library/M3uPlaylist.h"

#include <gtest/gtest.h>

namespace opus::library {
namespace {

TEST(M3uPlaylist, ParsesUtf8BomExtInfRelativeAndFileUri) {
    const std::string payload = "\xEF\xBB\xBF#EXTM3U\r\n"
                                "# Comment line\r\n"
                                "#EXTINF:215,Camellia - #1f1e33\r\n"
                                "albums/heart_of_android/01.flac\r\n"
                                "#EXTINF:180,Just Title\r\n"
                                "file:///D:/Music/My%20Song.mp3\r\n"
                                "https://example.com/stream.mp3\r\n"
                                "D:\\osu!\\Songs\\123\\audio.ogg\r\n";

    const auto entries = parseM3u(payload, std::filesystem::path("D:/Playlists"));
    ASSERT_EQ(entries.size(), 3u);

    EXPECT_EQ(entries[0].artist, "Camellia");
    EXPECT_EQ(entries[0].title, "#1f1e33");
    EXPECT_DOUBLE_EQ(entries[0].durationSeconds, 215.0);
    EXPECT_EQ(entries[0].path.generic_string(), "D:/Playlists/albums/heart_of_android/01.flac");

    EXPECT_TRUE(entries[1].artist.empty());
    EXPECT_EQ(entries[1].title, "Just Title");
    EXPECT_DOUBLE_EQ(entries[1].durationSeconds, 180.0);
    EXPECT_EQ(entries[1].path.generic_string(), "D:/Music/My Song.mp3");

    EXPECT_DOUBLE_EQ(entries[2].durationSeconds, -1.0);
    EXPECT_EQ(entries[2].path.generic_string(), "D:/osu!/Songs/123/audio.ogg");
}

TEST(M3uPlaylist, SerializesAndRoundTrips) {
    const std::vector<M3uEntry> input = {
        {std::filesystem::path("D:/Music/Track One.flac"), "Track One", "Artist A", 204.6},
        {std::filesystem::path("D:/Music/Instrumental.wav"), "Instrumental", "", -1.0},
    };
    const std::string m3u8 = serializeM3u8(input);
    EXPECT_NE(m3u8.find("#EXTM3U\n"), std::string::npos);
    EXPECT_NE(m3u8.find("#EXTINF:205,Artist A - Track One\n"), std::string::npos);

    const auto parsed = parseM3u(m3u8);
    ASSERT_EQ(parsed.size(), 2u);
    EXPECT_EQ(parsed[0].artist, "Artist A");
    EXPECT_EQ(parsed[0].title, "Track One");
    EXPECT_DOUBLE_EQ(parsed[0].durationSeconds, 205.0);
    EXPECT_EQ(parsed[0].path.generic_string(), "D:/Music/Track One.flac");
    EXPECT_EQ(parsed[1].title, "Instrumental");
    EXPECT_EQ(parsed[1].path.generic_string(), "D:/Music/Instrumental.wav");
}

TEST(M3uPlaylist, SerializesValidXspfXmlAndMarkdownTracklist) {
    const std::vector<M3uEntry> input = {
        {std::filesystem::path("D:/Music/A & B [1.0x].flac"), "Song <1> & \"More\"", "Artist A", 215.0},
        {std::filesystem::path("D:/Music/Finale.ogg"), "Finale", "xi", 125.0},
    };
    const std::string xspf = serializeXspf("Top & Favorites", input);
    EXPECT_NE(xspf.find("<playlist version=\"1\" xmlns=\"http://xspf.org/ns/0/\">"), std::string::npos);
    EXPECT_NE(xspf.find("<title>Top &amp; Favorites</title>"), std::string::npos);
    EXPECT_NE(xspf.find("<location>file:///D:/Music/A%20&amp;%20B%20%5B1.0x%5D.flac</location>"),
              std::string::npos);
    EXPECT_NE(xspf.find("<title>Song &lt;1&gt; &amp; &quot;More&quot;</title>"), std::string::npos);
    EXPECT_NE(xspf.find("<duration>215000</duration>"), std::string::npos);

    const std::string md = formatTracklistMarkdown("Warmup Set", input);
    EXPECT_NE(md.find("# Warmup Set (2 tracks · 5 min)"), std::string::npos);
    EXPECT_NE(md.find("1. **Song <1> & \"More\"** — Artist A `3:35`"), std::string::npos);
    EXPECT_NE(md.find("2. **Finale** — xi `2:05`"), std::string::npos);
}

} // namespace
} // namespace opus::library
