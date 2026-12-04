// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/library/ThirdPartyImport.h"

#include <gtest/gtest.h>

namespace opus::library {
namespace {

TEST(ThirdPartyImportTest, ParsesItunesLibraryXmlTracksRatingsLovedAndUserPlaylists) {
    constexpr std::string_view kXml = R"(<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple Computer//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>Major Version</key><integer>1</integer>
  <key>Tracks</key>
  <dict>
    <key>101</key>
    <dict>
      <key>Track ID</key><integer>101</integer>
      <key>Name</key><string>Night &amp; Day</string>
      <key>Rating</key><integer>100</integer>
      <key>Loved</key><true/>
      <key>Play Count</key><integer>14</integer>
      <key>Location</key><string>file://localhost/D:/Music/My%20Album/01%20Night%20%26%20Day.flac</string>
    </dict>
    <key>102</key>
    <dict>
      <key>Track ID</key><integer>102</integer>
      <key>Rating</key><integer>80</integer>
      <key>Rating Computed</key><true/>
      <key>Play Count</key><integer>3</integer>
      <key>Location</key><string>file:///D:/Music/%E6%98%A5%E3%82%92%E5%91%8A%E3%81%92%E3%82%8B.mp3</string>
    </dict>
    <key>103</key>
    <dict>
      <key>Track ID</key><integer>103</integer>
      <key>Podcast</key><true/>
      <key>Play Count</key><integer>2</integer>
      <key>Location</key><string>file:///D:/Music/podcast.mp3</string>
    </dict>
  </dict>
  <key>Playlists</key>
  <array>
    <dict>
      <key>Name</key><string>Library</string>
      <key>Master</key><true/>
      <key>Playlist Items</key>
      <array>
        <dict><key>Track ID</key><integer>101</integer></dict>
      </array>
    </dict>
    <dict>
      <key>Name</key><string>Late Night Hi-Fi</string>
      <key>Playlist Items</key>
      <array>
        <dict><key>Track ID</key><integer>101</integer></dict>
        <dict><key>Track ID</key><integer>102</integer></dict>
      </array>
    </dict>
  </array>
</dict>
</plist>)";

    const ThirdPartyImportResult res = parseThirdPartyImport(kXml, "C:/exports/iTunes Music Library.xml");
    EXPECT_EQ(res.format, "itunes-xml");
    ASSERT_EQ(res.tracks.size(), 2u);
    EXPECT_EQ(res.tracks[0].path, std::filesystem::path(u8"D:/Music/My Album/01 Night & Day.flac"));
    EXPECT_EQ(res.tracks[0].rating, 5);
    EXPECT_TRUE(res.tracks[0].loved);
    EXPECT_EQ(res.tracks[0].playCount, 14);

    // Computed album rating should not pollute user star rating, but playCount is preserved.
    EXPECT_EQ(res.tracks[1].path, std::filesystem::path(u8"D:/Music/春を告げる.mp3"));
    EXPECT_EQ(res.tracks[1].rating, 0);
    EXPECT_FALSE(res.tracks[1].loved);
    EXPECT_EQ(res.tracks[1].playCount, 3);

    ASSERT_EQ(res.playlists.size(), 1u);
    EXPECT_EQ(res.playlists[0].name, "Late Night Hi-Fi");
    ASSERT_EQ(res.playlists[0].tracks.size(), 2u);
    EXPECT_EQ(res.playlists[0].tracks[0], std::filesystem::path(u8"D:/Music/My Album/01 Night & Day.flac"));
    EXPECT_EQ(res.playlists[0].tracks[1], std::filesystem::path(u8"D:/Music/春を告げる.mp3"));
}

TEST(ThirdPartyImportTest, ParsesXspfAndPlsPlaylists) {
    constexpr std::string_view kXspf = R"(<?xml version="1.0" encoding="UTF-8"?>
<playlist version="1" xmlns="http://xspf.org/ns/0/">
  <title>Foobar &amp; AIMP Mix</title>
  <trackList>
    <track><location>file:///D:/Music/Track%20One.flac</location></track>
    <track><location>sub/Track Two.ogg</location></track>
    <track><location>https://example.com/stream.mp3</location></track>
  </trackList>
</playlist>)";

    const ThirdPartyImportResult xspf = parseThirdPartyImport(kXspf, "D:/Playlists/export.xspf");
    EXPECT_EQ(xspf.format, "xspf");
    ASSERT_EQ(xspf.playlists.size(), 1u);
    EXPECT_EQ(xspf.playlists[0].name, "Foobar & AIMP Mix");
    ASSERT_EQ(xspf.playlists[0].tracks.size(), 2u);
    EXPECT_EQ(xspf.playlists[0].tracks[0], std::filesystem::path("D:/Music/Track One.flac"));
    EXPECT_EQ(xspf.playlists[0].tracks[1], std::filesystem::path("D:/Playlists/sub/Track Two.ogg"));

    constexpr std::string_view kPls = "[playlist]\r\n"
                                      "File2=second.flac\r\n"
                                      "Title2=Second\r\n"
                                      "File10=tenth.flac\r\n"
                                      "File1=D:\\Music\\first.flac\r\n"
                                      "NumberOfEntries=3\r\n";

    const ThirdPartyImportResult pls = parseThirdPartyImport(kPls, "D:/Playlists/Rhythm.pls");
    EXPECT_EQ(pls.format, "pls");
    ASSERT_EQ(pls.playlists.size(), 1u);
    EXPECT_EQ(pls.playlists[0].name, "Rhythm");
    ASSERT_EQ(pls.playlists[0].tracks.size(), 3u);
    EXPECT_EQ(pls.playlists[0].tracks[0], std::filesystem::path("D:/Music/first.flac"));
    EXPECT_EQ(pls.playlists[0].tracks[1], std::filesystem::path("D:/Playlists/second.flac"));
    EXPECT_EQ(pls.playlists[0].tracks[2], std::filesystem::path("D:/Playlists/tenth.flac"));
}

TEST(ThirdPartyImportTest, ParsesKglXmlAndPlainTextTracklists) {
    constexpr std::string_view kKgl = R"(<?xml version="1.0" encoding="UTF-8"?>
<List ListName="Rhythm &amp; Chill">
  <File>
    <FileName>A-39 - WATER(Feat.Miku).flac</FileName>
    <Duration>243000</Duration>
  </File>
  <File>
    <FileName>Camellia - Ghost.mp3</FileName>
    <Duration>310000</Duration>
  </File>
</List>)";

    const ParsedTracklist kgl = parseKglPlaylist(kKgl, "Fallback");
    EXPECT_EQ(kgl.name, "Rhythm & Chill");
    ASSERT_EQ(kgl.tracks.size(), 2u);
    EXPECT_EQ(kgl.tracks[0].artist, "A-39");
    EXPECT_EQ(kgl.tracks[0].title, "WATER(Feat.Miku)");
    EXPECT_NEAR(kgl.tracks[0].durationSeconds, 243.0, 1e-6);
    EXPECT_EQ(kgl.tracks[1].artist, "Camellia");
    EXPECT_EQ(kgl.tracks[1].title, "Ghost");

    constexpr std::string_view kTxt = "# comment\n"
                                      "1. WATER(Feat.Miku) - A-39\n"
                                      "02) DEEP BLUE SONG — 内田彩\n"
                                      "Freedom Dive\n";
    const ParsedTracklist txt = parsePlainTextTracklist(kTxt, "My Mix");
    EXPECT_EQ(txt.name, "My Mix");
    ASSERT_EQ(txt.tracks.size(), 3u);
    EXPECT_EQ(txt.tracks[0].title, "WATER(Feat.Miku)");
    EXPECT_EQ(txt.tracks[0].artist, "A-39");
    EXPECT_TRUE(txt.tracks[0].ambiguousOrder);
    EXPECT_EQ(txt.tracks[1].title, "DEEP BLUE SONG");
    EXPECT_EQ(txt.tracks[1].artist, "内田彩");
    EXPECT_EQ(txt.tracks[2].title, "Freedom Dive");
    EXPECT_TRUE(txt.tracks[2].artist.empty());
}

} // namespace
} // namespace opus::library
