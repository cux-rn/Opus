// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/library/SmartQuery.h"

#include "opus/library/SearchText.h"

#include <gtest/gtest.h>

namespace opus::library {
namespace {

TEST(SmartQueryTest, ParsesCompoundPredicatesAndFreeText) {
    const SmartQuery q =
        parseSmartQuery("bpm:175-210 rating:>=4 mapper:monstrata source:osu ext:flac has:sb camellia");
    ASSERT_TRUE(q.bpmRange.has_value());
    ASSERT_TRUE(q.ratingRange.has_value());
    EXPECT_EQ(q.sourceFilter, "osu");
    EXPECT_EQ(q.extFilter, "flac");
    EXPECT_EQ(q.storyboardFilter, true);
    ASSERT_EQ(q.mapperTerms.size(), 1u);
    EXPECT_EQ(q.mapperTerms[0], "monstrata");
    ASSERT_EQ(q.textTerms.size(), 1u);
    EXPECT_EQ(q.textTerms[0], "camellia");

    SmartQueryTrackView hit;
    hit.searchKey = "camellia ghost";
    hit.mapperLower = "monstrata";
    hit.sourceLower = "osu";
    hit.extLower = "flac";
    hit.bpm = 190.0;
    hit.rating = 5;
    hit.lossless = true;
    hit.hasStoryboard = true;
    EXPECT_TRUE(q.matches(hit));

    // Out-of-range BPM fails
    auto slow = hit;
    slow.bpm = 160.0;
    EXPECT_FALSE(q.matches(slow));

    // Below-threshold rating fails
    auto lowRated = hit;
    lowRated.rating = 3;
    EXPECT_FALSE(q.matches(lowRated));
}

TEST(SmartQueryTest, PreservesUnknownColonTokensAsText) {
    // Song titles like "Re:Zero" must not be swallowed as invalid predicates.
    const SmartQuery q = parseSmartQuery("Re:Zero bpm:>150");
    EXPECT_TRUE(q.bpmRange.has_value());
    ASSERT_FALSE(q.textTerms.empty());

    const std::string key = normalizeSearchText("Re:Zero Opening");
    SmartQueryTrackView hit;
    hit.searchKey = key;
    hit.bpm = 165.0;
    EXPECT_TRUE(q.matches(hit));

    auto exact150 = hit;
    exact150.bpm = 150.0;
    EXPECT_FALSE(q.matches(exact150));
}

TEST(SmartQueryTest, FiltersDuplicateTracksViaIsDupAndDupFalse) {
    const SmartQuery onlyDup = parseSmartQuery("is:dup");
    EXPECT_EQ(onlyDup.duplicateFilter, true);

    SmartQueryTrackView dup;
    dup.isDuplicate = true;
    SmartQueryTrackView unique;
    unique.isDuplicate = false;

    EXPECT_TRUE(onlyDup.matches(dup));
    EXPECT_FALSE(onlyDup.matches(unique));

    const SmartQuery noDup = parseSmartQuery("dup:false");
    EXPECT_EQ(noDup.duplicateFilter, false);
    EXPECT_FALSE(noDup.matches(dup));
    EXPECT_TRUE(noDup.matches(unique));
}

TEST(SmartQueryTest, MatchesPersonalTagAndHashtagFilters) {
    SmartQueryTrackView chillStudy;
    chillStudy.tagsLower = "chill study";
    SmartQueryTrackView gymOnly;
    gymOnly.tagsLower = "gym";

    const SmartQuery q1 = parseSmartQuery("tag:chill #study");
    EXPECT_EQ(q1.tagTerms.size(), 2u);
    EXPECT_TRUE(q1.matches(chillStudy));
    EXPECT_FALSE(q1.matches(gymOnly));

    // Exact whole-tag match prevents substring false positives.
    const SmartQuery partial = parseSmartQuery("#ch");
    EXPECT_FALSE(partial.matches(chillStudy));
}

TEST(SmartQueryTest, MatchesArtworkAndNegatedMissingPredicates) {
    SmartQueryTrackView complete;
    complete.hasArtwork = true;
    complete.bpm = 174.0;
    complete.hasVideo = true;

    SmartQueryTrackView sparse;
    sparse.hasArtwork = false;
    sparse.bpm = 0.0;
    sparse.hasVideo = false;

    const SmartQuery missingArt = parseSmartQuery("no:art");
    EXPECT_EQ(missingArt.artworkFilter, false);
    EXPECT_FALSE(missingArt.matches(complete));
    EXPECT_TRUE(missingArt.matches(sparse));

    const SmartQuery hasCoverAndBpm = parseSmartQuery("has:cover has:bpm");
    EXPECT_TRUE(hasCoverAndBpm.matches(complete));
    EXPECT_FALSE(hasCoverAndBpm.matches(sparse));

    const SmartQuery missingBpmNoVideo = parseSmartQuery("missing:bpm no:video");
    EXPECT_FALSE(missingBpmNoVideo.matches(complete));
    EXPECT_TRUE(missingBpmNoVideo.matches(sparse));
}

TEST(SmartQueryTest, MatchesPlayCountRangesAndUnheardShortcuts) {
    SmartQueryTrackView fresh;
    fresh.playCount = 0;
    SmartQueryTrackView favorite;
    favorite.playCount = 12;

    const SmartQuery unheard = parseSmartQuery("is:unheard");
    EXPECT_TRUE(unheard.matches(fresh));
    EXPECT_FALSE(unheard.matches(favorite));

    const SmartQuery noPlays = parseSmartQuery("no:plays");
    EXPECT_TRUE(noPlays.matches(fresh));
    EXPECT_FALSE(noPlays.matches(favorite));

    const SmartQuery frequent = parseSmartQuery("plays:>=5");
    EXPECT_FALSE(frequent.matches(fresh));
    EXPECT_TRUE(frequent.matches(favorite));

    const SmartQuery exactZero = parseSmartQuery("plays:0");
    EXPECT_TRUE(exactZero.matches(fresh));
    EXPECT_FALSE(exactZero.matches(favorite));
}

TEST(SmartQueryTest, MatchesDurationRangesWithSecondsMinutesAndColonSyntax) {
    SmartQueryTrackView tvSize;
    tvSize.duration = 92.0; // 1:32
    SmartQueryTrackView standard;
    standard.duration = 215.0; // 3:35
    SmartQueryTrackView marathon;
    marathon.duration = 480.0; // 8:00

    const SmartQuery longMaps = parseSmartQuery("dur:>=5m");
    EXPECT_FALSE(longMaps.matches(tvSize));
    EXPECT_FALSE(longMaps.matches(standard));
    EXPECT_TRUE(longMaps.matches(marathon));

    const SmartQuery midRange = parseSmartQuery("dur:2:00..4:00");
    EXPECT_FALSE(midRange.matches(tvSize));
    EXPECT_TRUE(midRange.matches(standard));
    EXPECT_FALSE(midRange.matches(marathon));

    const SmartQuery shortCuts = parseSmartQuery("len:<100s");
    EXPECT_TRUE(shortCuts.matches(tvSize));
    EXPECT_FALSE(shortCuts.matches(standard));
}

TEST(SmartQueryTest, MatchesFileSizeRangesWithUnits) {
    SmartQueryTrackView ogg;
    ogg.fileSize = 3LL * 1024 * 1024; // 3 MB
    SmartQueryTrackView flac;
    flac.fileSize = 42LL * 1024 * 1024; // 42 MB

    const SmartQuery bigHiRes = parseSmartQuery("size:>=25mb");
    EXPECT_FALSE(bigHiRes.matches(ogg));
    EXPECT_TRUE(bigHiRes.matches(flac));

    const SmartQuery smallLossy = parseSmartQuery("size:<5000kb");
    EXPECT_TRUE(smallLossy.matches(ogg));
    EXPECT_FALSE(smallLossy.matches(flac));

    const SmartQuery midRange = parseSmartQuery("filesize:2..10");
    EXPECT_TRUE(midRange.matches(ogg));
    EXPECT_FALSE(midRange.matches(flac));
}

TEST(SmartQueryTest, SupportsNegationQuotedTokensRatesAndCuePredicates) {
    SmartQueryTrackView osuRate;
    osuRate.searchKey = "freedom dive xi";
    osuRate.mapperLower = "nakagawa kanon";
    osuRate.sourceLower = "osu";
    osuRate.extLower = "mp3";
    osuRate.tagsLower = "stream stamina";
    osuRate.hasRates = true;

    SmartQueryTrackView flacCue;
    flacCue.searchKey = "midnight jazz remix";
    flacCue.mapperLower = "";
    flacCue.sourceLower = "folder";
    flacCue.extLower = "flac";
    flacCue.tagsLower = "chill";
    flacCue.isCue = true;

    const SmartQuery exclOsu = parseSmartQuery("-source:osu -remix");
    EXPECT_FALSE(exclOsu.matches(osuRate));
    EXPECT_FALSE(exclOsu.matches(flacCue));

    const SmartQuery exclOsuOnly = parseSmartQuery("-source:osu -ext:mp3 -#stamina");
    EXPECT_FALSE(exclOsuOnly.matches(osuRate));
    EXPECT_TRUE(exclOsuOnly.matches(flacCue));

    const SmartQuery quotedMapper = parseSmartQuery(R"(mapper:"Nakagawa Kanon" has:rates)");
    EXPECT_TRUE(quotedMapper.matches(osuRate));
    EXPECT_FALSE(quotedMapper.matches(flacCue));

    const SmartQuery cueOnly = parseSmartQuery("is:cue -tag:stamina");
    EXPECT_FALSE(cueOnly.matches(osuRate));
    EXPECT_TRUE(cueOnly.matches(flacCue));
}

TEST(SmartQueryTest, MatchesTitleArtistAndAlbumPredicatesWithNegation) {
    SmartQueryTrackView a;
    a.titleLower = "ghost";
    a.artistLower = "camellia";
    a.albumLower = "blackmagik blazing";

    SmartQueryTrackView b;
    b.titleLower = "ghost (vip remix)";
    b.artistLower = "camellia";
    b.albumLower = "remix anthology";

    const SmartQuery q = parseSmartQuery(R"(artist:camellia title:ghost -album:"remix anthology")");
    EXPECT_TRUE(q.matches(a));
    EXPECT_FALSE(q.matches(b));

    const SmartQuery q2 = parseSmartQuery(R"(album:"blackmagik" -artist:xi)");
    EXPECT_TRUE(q2.matches(a));
    EXPECT_FALSE(q2.matches(b));
}

TEST(SmartQueryTest, MatchesPathAndFolderPredicatesWithSlashNormalizationAndNegation) {
    SmartQueryTrackView ost;
    ost.pathLower = "d:/music/soundtracks/nier automata/weight of the world.flac";
    SmartQueryTrackView osu;
    osu.pathLower = "d:/games/osu!/songs/12345 freedom dive/audio.mp3";

    // Backslash query matches forward-slash normalized path.
    const SmartQuery q1 = parseSmartQuery(R"(folder:"soundtracks\nier" -dir:games)");
    EXPECT_TRUE(q1.matches(ost));
    EXPECT_FALSE(q1.matches(osu));

    const SmartQuery q2 = parseSmartQuery(R"(path:osu!/songs -folder:soundtracks)");
    EXPECT_FALSE(q2.matches(ost));
    EXPECT_TRUE(q2.matches(osu));
}

TEST(SmartQueryTest, MatchesAddedAgeDatePredicatesAndNegation) {
    SmartQueryTrackView fresh;
    fresh.addedAgeSeconds = 2.0 * 86400.0; // 2 days ago
    SmartQueryTrackView old;
    old.addedAgeSeconds = 45.0 * 86400.0; // 45 days ago
    SmartQueryTrackView unknown;
    unknown.addedAgeSeconds = -1.0;

    const SmartQuery recent7d = parseSmartQuery("added:7d");
    EXPECT_TRUE(recent7d.matches(fresh));
    EXPECT_FALSE(recent7d.matches(old));
    EXPECT_FALSE(recent7d.matches(unknown));

    const SmartQuery olderThan30d = parseSmartQuery("added:>=30d");
    EXPECT_FALSE(olderThan30d.matches(fresh));
    EXPECT_TRUE(olderThan30d.matches(old));

    const SmartQuery excludeRecent = parseSmartQuery("-added:7d");
    EXPECT_FALSE(excludeRecent.matches(fresh));
    EXPECT_TRUE(excludeRecent.matches(old));
}

TEST(SmartQueryTest, MatchesBeatmapStarRatingAndModeWithNegation) {
    SmartQueryTrackView maniaHigh;
    maniaHigh.sourceLower = "osu";
    maniaHigh.modeLower = "mania";
    maniaHigh.starRating = 7.56;

    SmartQueryTrackView stdMid;
    stdMid.sourceLower = "osu";
    stdMid.modeLower = "osu";
    stdMid.starRating = 4.35;

    SmartQueryTrackView plainAudio;
    plainAudio.sourceLower = "folder";
    plainAudio.starRating = 0.0;

    const SmartQuery highSr = parseSmartQuery("sr:>=5 mode:mania");
    EXPECT_TRUE(highSr.matches(maniaHigh));
    EXPECT_FALSE(highSr.matches(stdMid));
    EXPECT_FALSE(highSr.matches(plainAudio));

    const SmartQuery midRange = parseSmartQuery("sr:4..6 -mode:mania");
    EXPECT_FALSE(midRange.matches(maniaHigh));
    EXPECT_TRUE(midRange.matches(stdMid));
    EXPECT_FALSE(midRange.matches(plainAudio));

    const SmartQuery stdAlias = parseSmartQuery("mode:std");
    EXPECT_TRUE(stdAlias.matches(stdMid));
    EXPECT_FALSE(stdAlias.matches(maniaHigh));
}

TEST(SmartQueryTest, MatchesOsuLazerSourceAndIncludesLazerInOsuFilter) {
    SmartQueryTrackView stable;
    stable.sourceLower = "osu";
    SmartQueryTrackView lazer;
    lazer.sourceLower = "lazer";
    SmartQueryTrackView folder;
    folder.sourceLower = "folder";

    const SmartQuery qLazer = parseSmartQuery("source:lazer");
    EXPECT_FALSE(qLazer.matches(stable));
    EXPECT_TRUE(qLazer.matches(lazer));
    EXPECT_FALSE(qLazer.matches(folder));

    const SmartQuery qOsu = parseSmartQuery("source:osu");
    EXPECT_TRUE(qOsu.matches(stable));
    EXPECT_TRUE(qOsu.matches(lazer));
    EXPECT_FALSE(qOsu.matches(folder));

    const SmartQuery qNotOsu = parseSmartQuery("-source:osu");
    EXPECT_FALSE(qNotOsu.matches(stable));
    EXPECT_FALSE(qNotOsu.matches(lazer));
    EXPECT_TRUE(qNotOsu.matches(folder));
}

} // namespace
} // namespace opus::library
