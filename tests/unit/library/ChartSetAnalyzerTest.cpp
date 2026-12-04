// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/library/ChartSetAnalyzer.h"

#include <gtest/gtest.h>

#include <string>

namespace opus::library {
namespace {

using sources::Chart;
using sources::ChartSet;

Chart chart(std::string audio, std::string title, std::string version, double bpm,
            std::string artist = "Artist") {
    Chart c;
    c.audioFile = std::move(audio);
    c.title = std::move(title);
    c.version = std::move(version);
    c.artist = std::move(artist);
    c.mainBpm = bpm;
    return c;
}

const AnalyzedTrack& track(const ChartSetAnalysis& a, const std::string& audio) {
    for (const auto& t : a.tracks) {
        if (t.audioFile == audio) {
            return t;
        }
    }
    throw std::runtime_error("no track " + audio);
}

TEST(ChartSetAnalyzer, SingleAudioIsOneOriginalTrack) {
    ChartSet set;
    set.charts = {chart("audio.mp3", "Song", "Easy", 180), chart("audio.mp3", "Song", "Hard", 180)};
    const auto a = analyzeChartSet(set);
    EXPECT_EQ(a.kind, SetKind::Single);
    ASSERT_EQ(a.tracks.size(), 1u);
    EXPECT_EQ(a.tracks[0].kind, VersionKind::Original);
    EXPECT_EQ(a.tracks[0].charts.size(), 2u);
}

TEST(ChartSetAnalyzer, SpeedPackWithBase) {
    // "(200-260bpm)Heaven's Fall": audio.mp3 at 200 BPM and audioNNN.mp3 variants.
    ChartSet set;
    set.charts = {chart("audio.mp3", "Heaven's Fall", "Lost Age", 200),
                  chart("audio105.mp3", "Heaven's Fall", "Lost Age [1.05x Rate]", 210),
                  chart("audio110.mp3", "Heaven's Fall", "Lost Age [1.1x Rate]", 220),
                  chart("audio 1.200x (pitch raised).mp3", "Heaven's Fall", "Lost Age [1.2]", 240)};
    const auto a = analyzeChartSet(set);
    EXPECT_EQ(a.kind, SetKind::Versions);
    EXPECT_EQ(track(a, "audio.mp3").kind, VersionKind::Original);

    const auto& v105 = track(a, "audio105.mp3");
    EXPECT_EQ(v105.kind, VersionKind::Speed);
    EXPECT_NEAR(v105.rate, 1.05, 1e-9);
    EXPECT_GE(v105.confidence, 0.9);
    ASSERT_TRUE(v105.baseTrack.has_value());
    EXPECT_EQ(a.tracks[*v105.baseTrack].audioFile, "audio.mp3");

    const auto& v120 = track(a, "audio 1.200x (pitch raised).mp3");
    EXPECT_EQ(v120.kind, VersionKind::Speed);
    EXPECT_EQ(v120.pitch, PitchMode::Raised);
}

TEST(ChartSetAnalyzer, BareRateNamesNeedTheBpmToAgree) {
    ChartSet set;
    set.charts = {chart("castles.ogg", "Castles", "4K - Jake", 132.1),
                  chart("0.8.ogg", "Castles", "4K - Jake [0.8]", 105.68),
                  chart("1.2.ogg", "Castles", "4K - Jake [1.2]", 158.52)};
    const auto a = analyzeChartSet(set);
    EXPECT_EQ(a.kind, SetKind::Versions);
    EXPECT_NEAR(track(a, "0.8.ogg").rate, 0.8, 1e-9);
    EXPECT_NEAR(track(a, "1.2.ogg").rate, 1.2, 1e-9);
    EXPECT_GE(track(a, "1.2.ogg").confidence, 0.9);
}

TEST(ChartSetAnalyzer, BpmRatioAloneFindsUnnamedSpeedVariant) {
    ChartSet set;
    set.charts = {chart("song.mp3", "Song", "Hard", 150), chart("song_fast.mp3", "Song", "Hard+", 180)};
    const auto a = analyzeChartSet(set);
    const auto& fast = track(a, "song_fast.mp3");
    EXPECT_EQ(fast.kind, VersionKind::Speed);
    EXPECT_NEAR(fast.rate, 1.2, 1e-9);
}

TEST(ChartSetAnalyzer, SameBpmWithCutWordIsTvSize) {
    ChartSet set;
    set.charts = {chart("full.mp3", "KICK BACK", "Hard", 183),
                  chart("tv.mp3", "KICK BACK (TV Size)", "Normal", 183)};
    const auto a = analyzeChartSet(set);
    EXPECT_EQ(a.kind, SetKind::Versions);
    EXPECT_EQ(track(a, "tv.mp3").kind, VersionKind::TvSize);
}

TEST(ChartSetAnalyzer, PackWithContainerTitleTakesSongsFromVersions) {
    // "4K Contest Stamina Pack 1": one Title for all, the real songs in the difficulty names.
    ChartSet set;
    set.charts = {
        chart("a.ogg", "4K Contest Stamina Pack 1", "(4DM2023 GF RC1) Horie Yui - The World's End", 107.1,
              "Various"),
        chart("b.ogg", "4K Contest Stamina Pack 1", "(4DM2023 QF RC1) Outracks - Blockbuster", 223.1,
              "Various"),
        chart("c.ogg", "4K Contest Stamina Pack 1", "(AC F RC3) Imperial Circus Dead Decadence - Yomi", 275,
              "Various"),
    };
    const auto a = analyzeChartSet(set);
    EXPECT_EQ(a.kind, SetKind::Pack);
    const auto& first = track(a, "a.ogg");
    EXPECT_TRUE(first.fromPack);
    EXPECT_EQ(first.artist, "Horie Yui");
    EXPECT_EQ(first.title, "The World's End");
    EXPECT_EQ(track(a, "b.ogg").title, "Blockbuster");
}

TEST(ChartSetAnalyzer, PackWithDifferentTitles) {
    ChartSet set;
    set.charts = {chart("x.mp3", "Song A", "Hard", 150), chart("y.mp3", "Song B", "Hard", 170),
                  chart("z.mp3", "Song C", "Hard", 190)};
    const auto a = analyzeChartSet(set);
    EXPECT_EQ(a.kind, SetKind::Pack);
    EXPECT_EQ(track(a, "y.mp3").title, "Song B");
}

TEST(ChartSetAnalyzer, PackSongAtFixedRateHasNoBase) {
    // "Amei's 260bpm Handstream pack": every song shifted to the same BPM.
    ChartSet set;
    set.charts = {
        chart("a reyvateil's curse_1.18.mp3", "Amei's Pack", "[Lv3.5]A Reyvateil's Curse [1.18x]", 270),
        chart("anomaly_1.24.mp3", "Amei's Pack", "[Lv4]Lynessa - Anomaly [1.24x]", 260),
        chart("another me _1.24.mp3", "Amei's Pack", "[Lv1]Antithesis - Another me [1.24x]", 260)};
    const auto a = analyzeChartSet(set);
    EXPECT_EQ(a.kind, SetKind::Pack);
    const auto& anomaly = track(a, "anomaly_1.24.mp3");
    EXPECT_EQ(anomaly.kind, VersionKind::Speed);
    EXPECT_NEAR(anomaly.rate, 1.24, 1e-9);
    EXPECT_FALSE(anomaly.baseTrack.has_value());
    EXPECT_EQ(anomaly.title, "Anomaly");
}

TEST(ChartSetAnalyzer, PackWordsSplitFoldersWithoutSongNames) {
    // "Fullbracket Pack": file names only, BPMs unrelated. Must not become fake speed variants.
    ChartSet set;
    set.folder = "994817 Various Artists - Fullbracket Pack";
    set.charts = {chart("188 Rengoku Teien.mp3", "Fullbracket Pack", "Hard", 188, "Various Artists"),
                  chart("eva.mp3", "Fullbracket Pack", "Hard", 222, "Various Artists"),
                  chart("yuta.mp3", "Fullbracket Pack", "Hard", 265, "Various Artists")};
    const auto a = analyzeChartSet(set);
    EXPECT_EQ(a.kind, SetKind::Pack);
    EXPECT_EQ(track(a, "eva.mp3").kind, VersionKind::Original);
}

TEST(ChartSetAnalyzer, CompilationInSpeedVariantsStaysVersions) {
    ChartSet set;
    set.folder = "1014484 DJ Sharpnel - Songs Compilation!";
    set.charts = {chart("audio.mp3", "Songs Compilation!", "Marathon", 186.54),
                  chart("audio_1.05.mp3", "Songs Compilation!", "Marathon 1.05x", 195.87),
                  chart("audio_1.10.mp3", "Songs Compilation!", "Marathon 1.1x", 205.19)};
    const auto a = analyzeChartSet(set);
    EXPECT_EQ(a.kind, SetKind::Versions);
    EXPECT_NEAR(track(a, "audio_1.10.mp3").rate, 1.1, 1e-9);
}

TEST(ChartSetAnalyzer, CleanSongName) {
    EXPECT_EQ(cleanSongName("(4DM2023 GF RC1) Horie Yui - The World's End"), "Horie Yui - The World's End");
    EXPECT_EQ(cleanSongName("[Lv4]Lynessa - Anomaly [1.24x]"), "Lynessa - Anomaly");
    EXPECT_EQ(cleanSongName("Omae Wa Mou 1,1x"), "Omae Wa Mou");
    EXPECT_EQ(cleanSongName("curse_1.18"), "curse");
    EXPECT_EQ(cleanSongName("Insane"), "Insane");
    // Nested trailing brackets must never eat parenthesized artist credits like (feat. ...) or (CV:...).
    EXPECT_EQ(cleanSongName("(GBC 2025 Spring EX+ QF RC3) Sabaton (feat. Peter Tagtgren) - Twilight of the "
                            "Thunder God [DannyPX] (Thunderstorm [1.15x Rate])"),
              "Sabaton (feat. Peter Tagtgren) - Twilight of the Thunder God");
    EXPECT_EQ(cleanSongName("(GBC 2024 Spring A-2 RC2) Ogiso Setsuna (CV:Madoka Yonezawa) - WHITE ALBUM "
                            "[PORTTAYER] (edit winter (cut))"),
              "Ogiso Setsuna (CV:Madoka Yonezawa) - WHITE ALBUM");
    // Plain integer titles must not be mistaken for a trailing rate token.
    EXPECT_EQ(cleanSongName("(MCNC 4K 2025 F RC1) DASU - 8 6 [YuEast 2018] (110)"), "DASU - 8 6");
}

TEST(ChartSetAnalyzer, PackExtractsVersionSongsWithoutDashAndKeepsPackTitle) {
    ChartSet set;
    set.folder = "2181524_various_artists_-_4k_ln_dan_courses_v2_~_stage_1_map_pack_~";
    set.charts = {
        chart("0.mp3", "4K LN Dan Courses v2 ~ Stage 1 Map Pack ~", "Hitorigoto ~ 1st ~ (Marathon)", 165,
              "Various Artists"),
        chart("10.mp3", "4K LN Dan Courses v2 ~ Stage 1 Map Pack ~", "Enigma 1.1x ~ Yoake ~ (Marathon)", 180,
              "Various Artists"),
        chart("14.mp3", "4K LN Dan Courses v2 ~ Stage 1 Map Pack ~",
              "Doki Doki Literature Club! ~ 2nd ~ (Marathon)", 150, "Various Artists"),
    };
    const auto a = analyzeChartSet(set);
    EXPECT_EQ(a.kind, SetKind::Pack);
    EXPECT_EQ(track(a, "0.mp3").title, "Hitorigoto ~ 1st ~");
    EXPECT_EQ(track(a, "0.mp3").packTitle, "4K LN Dan Courses v2 ~ Stage 1 Map Pack ~");
    EXPECT_EQ(track(a, "14.mp3").title, "Doki Doki Literature Club! ~ 2nd ~");
}

TEST(ChartSetAnalyzer, SpeedPackTaggedVariousArtistsStillFoldsAsVersions) {
    // "Why We Lose" & "Qi Feng Le": one song in bare-rate versions ("1.0x", "1.1x", ...) tagged
    // with "Various Artist(s)". Must stay SetKind::Versions so speeds fold into the original.
    ChartSet whyWeLose;
    whyWeLose.folder = "why_we_lose";
    whyWeLose.charts = {
        chart("Cartoon  Why We Lose.mp3", "Why We Lose", "1.0x", 174, "Various Artist"),
        chart("Cartoon  Why We Lose110.mp3", "Why We Lose", "1.1x", 191.4, "Various Artist"),
        chart("Cartoon  Why We Lose120.mp3", "Why We Lose", "1.2x", 208.8, "Various Artist"),
        chart("Cartoon  Why We Lose150.mp3", "Why We Lose", "1.5x", 261, "Various Artist"),
    };
    const auto a1 = analyzeChartSet(whyWeLose);
    EXPECT_EQ(a1.kind, SetKind::Versions);
    EXPECT_EQ(track(a1, "Cartoon  Why We Lose.mp3").kind, VersionKind::Original);
    EXPECT_EQ(track(a1, "Cartoon  Why We Lose120.mp3").kind, VersionKind::Speed);
    EXPECT_TRUE(track(a1, "Cartoon  Why We Lose120.mp3").baseTrack.has_value());

    ChartSet qiFengLe;
    qiFengLe.folder = "2367613_various_artists_-_qi_feng_le";
    qiFengLe.charts = {
        chart("audio.mp3", "Qi Feng Le", "Yi ai zhi ming ni hai yuanyi ma?", 140, "Various Artists"),
        chart("audio90.mp3", "Qi Feng Le", "0.9x", 126, "Various Artists"),
        chart("audio110.mp3", "Qi Feng Le", "1.1x", 154, "Various Artists"),
    };
    const auto a2 = analyzeChartSet(qiFengLe);
    EXPECT_EQ(a2.kind, SetKind::Versions);
    EXPECT_EQ(track(a2, "audio.mp3").kind, VersionKind::Original);
    EXPECT_EQ(track(a2, "audio110.mp3").kind, VersionKind::Speed);
}

TEST(ChartSetAnalyzer, PackNumericDifficultyFallsBackToFileNameAndIgnoresSlotPrefix) {
    ChartSet set;
    set.folder = "wds0_dan_jack";
    set.charts = {
        chart("Vista.mp3", "wds0 Dan - Jack", "1 - Vista", 180, "Various Artists"),
        chart("Pi Pa Xing.mp3", "wds0 Dan - Jack", "0", 160, "Various Artists"),
        chart("Innocent warrior.mp3", "wds0 Dan - Jack", "10 - Innocent warrior", 200, "Various Artists"),
    };
    const auto a = analyzeChartSet(set);
    EXPECT_EQ(a.kind, SetKind::Pack);
    EXPECT_EQ(track(a, "Vista.mp3").title, "Vista");
    EXPECT_EQ(track(a, "Vista.mp3").artist, "Various Artists");
    EXPECT_EQ(track(a, "Pi Pa Xing.mp3").title, "Pi Pa Xing");
    EXPECT_EQ(track(a, "Innocent warrior.mp3").title, "Innocent warrior");
}

TEST(ChartSetAnalyzer, MalodyMixedFolderPreservesSongTitleWhenVersionHasKeyModePrefix) {
    // Malody flat folder "0/" holds many unrelated songs whose difficulty names often start with
    // "4K - ..." or contain " - ". Individual songs with their own title/artist must NEVER have
    // their real song title replaced by the difficulty name or their artist replaced by "4K".
    ChartSet set;
    set.folder = "0";
    Chart hitsugi =
        chart("1762254262.ogg", "Hitsugi to Futago", "4K - [J?ck] Lv.42", 172.0, "plastic feat.Sakito");
    hitsugi.titleUnicode = "ひつぎとふたご";
    hitsugi.artistUnicode = "plastic feat.サキト";
    Chart heavens = chart("heavens.ogg", "Heaven's Fall", "Helblinde - 4K Fall", 200.0, "Helblinde");
    Chart jackPack =
        chart("1750159025.ogg", "F-777 Collections Jack Pack", "4K - [Dark Angel] Lv.36", 180.0, "F-777");
    Chart otherSong = chart("material.ogg", "- IMAGE -MATERIAL-", "4K Extra", 260.0, "Tatsh");
    set.charts = {hitsugi, heavens, jackPack, otherSong};

    const auto a = analyzeChartSet(set);
    EXPECT_EQ(a.kind, SetKind::Pack);

    const auto& h = track(a, "1762254262.ogg");
    EXPECT_EQ(h.title, "Hitsugi to Futago");
    EXPECT_EQ(h.titleUnicode, "ひつぎとふたご");
    EXPECT_EQ(h.artist, "plastic feat.Sakito");
    EXPECT_EQ(h.artistUnicode, "plastic feat.サキト");
    EXPECT_TRUE(h.packTitle.empty());

    const auto& hf = track(a, "heavens.ogg");
    EXPECT_EQ(hf.title, "Heaven's Fall");
    EXPECT_EQ(hf.artist, "Helblinde");
    EXPECT_TRUE(hf.packTitle.empty());

    const auto& jp = track(a, "1750159025.ogg");
    EXPECT_EQ(jp.title, "[Dark Angel] Lv.36");
    EXPECT_EQ(jp.artist, "F-777"); // Must NOT become "4K"
    EXPECT_EQ(jp.packTitle, "F-777 Collections Jack Pack");
}

TEST(ChartSetAnalyzer, PackIgnoresModeDanAndPatternPrefixesAsArtist) {
    ChartSet set;
    set.folder = "community_pack";
    set.charts = {
        chart("1.ogg", "Community Chordjack Pack", "4K - [Boss] Stage 3", 180.0, "Various Artists"),
        chart("2.ogg", "Community Chordjack Pack", "14th Dan - Yami", 190.0, "Various Artists"),
        chart("3.ogg", "Community Chordjack Pack", "Chordjack - Hand in Hand", 170.0, "Various Artists"),
        chart("4.ogg", "Community Chordjack Pack", "~ FINAL - ETA ~", 200.0, "Various Artists"),
    };
    const auto a = analyzeChartSet(set);
    EXPECT_EQ(a.kind, SetKind::Pack);
    EXPECT_EQ(track(a, "1.ogg").artist, "Various Artists");
    EXPECT_EQ(track(a, "1.ogg").title, "[Boss] Stage 3");
    EXPECT_EQ(track(a, "2.ogg").artist, "Various Artists");
    EXPECT_EQ(track(a, "2.ogg").title, "Yami");
    EXPECT_EQ(track(a, "3.ogg").artist, "Various Artists");
    EXPECT_EQ(track(a, "3.ogg").title, "Hand in Hand");
    EXPECT_EQ(track(a, "4.ogg").artist, "Various Artists");
    EXPECT_EQ(track(a, "4.ogg").title, "ETA ~");
}

} // namespace
} // namespace opus::library
