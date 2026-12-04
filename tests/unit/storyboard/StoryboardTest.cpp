// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/storyboard/StoryboardEvaluator.h"
#include "opus/storyboard/StoryboardParser.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <vector>

namespace opus::storyboard {
namespace {

TEST(Storyboard, ParsesVariablesCommandsLoopsAndEvaluatesTimeline) {
    static constexpr const char* kOsb = R"(
[Variables]
$bg=sb\star.png
$cx=320

[Events]
// Background sprite with fade, move, scale, rotate, flip and loop
Sprite,Background,Centre,"$bg",$cx,240
 F,0,1000,2000,0,1
 M,0,1000,3000,100,200,500,400
 S,0,1000,2000,0.5,1.5
 R,0,1000,2000,0,1.570796
 P,0,1500,2500,H
 L,3000,2
  F,0,0,500,1,0.2
  F,0,500,1000,0.2,1
Sprite,Fail,Centre,"fail.png",320,240
 F,0,0,5000,1,1
)";

    const Storyboard sb = parseStoryboardText({}, kOsb);
    ASSERT_EQ(sb.sprites.size(), 2u);
    EXPECT_EQ(sb.sprites[0].filePath, "sb/star.png");

    std::vector<SpriteState> states;
    // Before sprite active window -> invisible
    evaluateStoryboard(sb, 500.0, states);
    EXPECT_TRUE(states.empty());

    // Midpoint t=1500: Fail layer skipped; Background sprite at opacity 0.5, x=200, y=250, scale=1.0,
    // flipH=true
    evaluateStoryboard(sb, 1500.0, states);
    ASSERT_EQ(states.size(), 1u);
    EXPECT_EQ(states[0].filePath, "sb/star.png");
    EXPECT_NEAR(states[0].opacity, 0.5, 1e-3);
    EXPECT_NEAR(states[0].x, 200.0, 1e-3);
    EXPECT_NEAR(states[0].y, 250.0, 1e-3);
    EXPECT_NEAR(states[0].scaleX, 1.0, 1e-3);
    EXPECT_NEAR(states[0].rotationRad, 1.570796 * 0.5, 1e-3);
    EXPECT_TRUE(states[0].flipH);

    // Loop iteration 2 midpoint (t = 3000 + 1000 + 500 = 4500) -> opacity = 0.2
    evaluateStoryboard(sb, 4500.0, states);
    ASSERT_EQ(states.size(), 1u);
    EXPECT_NEAR(states[0].opacity, 0.2, 1e-3);
}

TEST(Storyboard, EvaluatesAnimationsAndAllEasingsCleanly) {
    static constexpr const char* kOsu = R"(
[General]
WidescreenStoryboard: 1

[Events]
Animation,Foreground,TopLeft,"fx/pulse.png",0,0,4,100,LoopForever
 F,0,0,1000,1,1
)";
    const Storyboard sb = parseStoryboardText(kOsu);
    EXPECT_TRUE(sb.widescreen);

    std::vector<SpriteState> states;
    evaluateStoryboard(sb, 250.0, states);
    ASSERT_EQ(states.size(), 1u);
    EXPECT_EQ(states[0].filePath, "fx/pulse2.png");

    evaluateStoryboard(sb, 550.0, states);
    ASSERT_EQ(states.size(), 1u);
    EXPECT_EQ(states[0].filePath, "fx/pulse1.png"); // wrapped around 4 frames

    // All 35 osu! easing curves return finite values with exact 0 and 1 endpoints (except half/quarter
    // elastic).
    for (int id = 0; id <= 34; ++id) {
        const double start = applyEasing(id, 0.0);
        const double mid = applyEasing(id, 0.5);
        const double end = applyEasing(id, 1.0);
        EXPECT_TRUE(std::isfinite(start)) << "easing " << id;
        EXPECT_TRUE(std::isfinite(mid)) << "easing " << id;
        EXPECT_TRUE(std::isfinite(end)) << "easing " << id;
        EXPECT_NEAR(start, 0.0, 1e-3) << "easing " << id;
        if (id != 26 && id != 27) {
            EXPECT_NEAR(end, 1.0, 1e-3) << "easing " << id;
        }
    }
}

TEST(Storyboard, LoadsOsuAndMergesCompanionOsbFromDisk) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto dir = std::filesystem::temp_directory_path() / ("opus_sb_test_" + std::to_string(stamp));
    std::filesystem::create_directories(dir);
    {
        std::ofstream(dir / "map.osu", std::ios::binary)
            << "[Events]\nSprite,Background,Centre,\"bg.png\",320,240\n F,0,0,2000,1,1\n";
        std::ofstream(dir / "set.osb", std::ios::binary)
            << "[Events]\nSprite,Foreground,Centre,\"fg.png\",320,240\n F,0,0,2000,0.8,0.8\n";
    }

    const auto loaded = loadStoryboardFile(dir / "map.osu");
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);

    ASSERT_TRUE(loaded.has_value()) << loaded.error().message;
    std::vector<SpriteState> states;
    evaluateStoryboard(*loaded, 1000.0, states);
    ASSERT_EQ(states.size(), 2u);
    EXPECT_EQ(states[0].filePath, "bg.png");
    EXPECT_EQ(states[1].filePath, "fg.png");
}

TEST(Storyboard, ExpandsMultiValueShorthandAndDetectsHiddenBeatmapBackground) {
    static constexpr const char* kOsu = R"(
[Events]
0,0,"map_bg.jpg",0,0
)";
    static constexpr const char* kOsb = R"(
[Events]
Sprite,Background,Centre,"map_bg.jpg",320,240
 F,0,0,,0
Sprite,Foreground,Centre,"fx.png",320,240
 F,0,1000,2000,0,1,0.5,0
)";
    const Storyboard sb = parseStoryboardText(kOsu, kOsb);
    EXPECT_EQ(sb.backgroundFile, "map_bg.jpg");
    EXPECT_TRUE(sb.hidesBackground);
    ASSERT_EQ(sb.sprites.size(), 2u);

    std::vector<SpriteState> states;
    // Segment 1 (1000..2000): 0 -> 1, midpoint 1500 = 0.5
    evaluateStoryboard(sb, 1500.0, states);
    ASSERT_EQ(states.size(), 1u);
    EXPECT_NEAR(states[0].opacity, 0.5, 1e-3);

    // Segment 2 (2000..3000): 1 -> 0.5, midpoint 2500 = 0.75
    evaluateStoryboard(sb, 2500.0, states);
    ASSERT_EQ(states.size(), 1u);
    EXPECT_NEAR(states[0].opacity, 0.75, 1e-3);

    // Segment 3 (3000..4000): 0.5 -> 0, midpoint 3500 = 0.25
    evaluateStoryboard(sb, 3500.0, states);
    ASSERT_EQ(states.size(), 1u);
    EXPECT_NEAR(states[0].opacity, 0.25, 1e-3);
}

TEST(Storyboard, IndexedEvaluatorMatchesStandardEvaluatorBitForBit) {
    static constexpr const char* kOsb = R"(
[Events]
Sprite,Background,Centre,"bg.png",320,240
 F,0,0,2000,0.2,1.0
 C,0,0,2000,255,128,64,64,192,255
 P,0,500,1500,A
Animation,Foreground,BottomRight,"fx/anim.png",100,200,4,100,LoopForever
 F,0,0,2000,1,1
 M,0,0,2000,100,200,400,300
 V,0,0,2000,1,2,2,1
 R,0,0,2000,0,1.5
 P,0,0,2000,V
)";
    const Storyboard sb = parseStoryboardText({}, kOsb);
    std::vector<SpriteState> full;
    std::vector<SpriteState> indexed;
    evaluateStoryboard(sb, 1000.0, full);
    evaluateStoryboardIndexed(sb, 1000.0, indexed);

    ASSERT_EQ(indexed.size(), full.size());
    ASSERT_EQ(indexed.size(), 2u);
    for (std::size_t i = 0; i < full.size(); ++i) {
        EXPECT_EQ(indexed[i].spriteIndex, full[i].spriteIndex);
        EXPECT_EQ(indexed[i].frameIndex, full[i].frameIndex);
        EXPECT_TRUE(indexed[i].filePath.empty());
        EXPECT_DOUBLE_EQ(indexed[i].x, full[i].x);
        EXPECT_DOUBLE_EQ(indexed[i].y, full[i].y);
        EXPECT_DOUBLE_EQ(indexed[i].scaleX, full[i].scaleX);
        EXPECT_DOUBLE_EQ(indexed[i].scaleY, full[i].scaleY);
        EXPECT_DOUBLE_EQ(indexed[i].rotationRad, full[i].rotationRad);
        EXPECT_DOUBLE_EQ(indexed[i].opacity, full[i].opacity);
        EXPECT_FLOAT_EQ(indexed[i].r, full[i].r);
        EXPECT_FLOAT_EQ(indexed[i].g, full[i].g);
        EXPECT_FLOAT_EQ(indexed[i].b, full[i].b);
        EXPECT_EQ(indexed[i].flipH, full[i].flipH);
        EXPECT_EQ(indexed[i].flipV, full[i].flipV);
        EXPECT_EQ(indexed[i].additive, full[i].additive);
    }
    EXPECT_EQ(indexed[1].frameIndex, 2); // 1000 / 100 % 4 == 2
}

TEST(Storyboard, QuotedCommaPathsAndMultiSpaceOrTabIndentParseCleanly) {
    static constexpr const char* kOsb = R"([Events]
Sprite,Background,Centre,"/sb/scene,01/hero.png",320,240
  F,0,0,1000,1
	M,0,0,1000,100,200,300,400
)";
    const Storyboard sb = parseStoryboardText({}, kOsb);
    ASSERT_EQ(sb.sprites.size(), 1u);
    EXPECT_EQ(sb.sprites[0].filePath, "sb/scene,01/hero.png");
    EXPECT_EQ(sb.sprites[0].commands.size(), 2u);

    std::vector<SpriteState> states;
    evaluateStoryboard(sb, 500.0, states);
    ASSERT_EQ(states.size(), 1u);
    EXPECT_NEAR(states[0].x, 200.0, 1e-6);
    EXPECT_NEAR(states[0].y, 300.0, 1e-6);
}

TEST(Storyboard, MoveAndScaleChannelsRespectChronologicalPrecedence) {
    static constexpr const char* kOsb = R"([Events]
Sprite,Foreground,Centre,"p.png",0,0
 F,0,0,4000,1
 V,0,0,1000,2.0,0.5
 S,0,2000,3000,1.5
 MX,0,0,1000,100
 M,0,2000,3000,200,300,400,500
)";
    const Storyboard sb = parseStoryboardText({}, kOsb);
    ASSERT_EQ(sb.sprites.size(), 1u);

    std::vector<SpriteState> states;
    evaluateStoryboard(sb, 1500.0, states);
    ASSERT_EQ(states.size(), 1u);
    EXPECT_NEAR(states[0].scaleX, 2.0, 1e-6);
    EXPECT_NEAR(states[0].scaleY, 0.5, 1e-6);
    EXPECT_NEAR(states[0].x, 100.0, 1e-6);

    // At 2500 ms, S and M are active and must override earlier ended V and MX.
    evaluateStoryboard(sb, 2500.0, states);
    ASSERT_EQ(states.size(), 1u);
    EXPECT_NEAR(states[0].scaleX, 1.5, 1e-6);
    EXPECT_NEAR(states[0].scaleY, 1.5, 1e-6);
    EXPECT_NEAR(states[0].x, 300.0, 1e-6);
    EXPECT_NEAR(states[0].y, 400.0, 1e-6);
}

TEST(Storyboard, LoadingOsbOrNonOsuCompanionStillReadsOsuWidescreenFlag) {
    const auto dir = std::filesystem::temp_directory_path() / "opus_sb_companion_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);

    {
        std::ofstream osu(dir / "chart.osu", std::ios::binary);
        osu << "[General]\nWidescreenStoryboard: 1\n[Events]\n0,0,\"bg.jpg\",0,0\n";
    }
    {
        std::ofstream osb(dir / "song.osb", std::ios::binary);
        osb << "[Events]\nSprite,Background,Centre,\"bg.jpg\",320,240\n F,0,0,1000,1\n";
    }
    {
        std::ofstream mc(dir / "malody.mc", std::ios::binary);
        mc << "{}";
    }

    const auto fromOsb = loadStoryboardFile(dir / "song.osb");
    ASSERT_TRUE(fromOsb.has_value());
    EXPECT_TRUE(fromOsb->widescreen);
    EXPECT_TRUE(fromOsb->hidesBackground);
    ASSERT_EQ(fromOsb->sprites.size(), 1u);

    const auto fromMc = loadStoryboardFile(dir / "malody.mc");
    ASSERT_TRUE(fromMc.has_value());
    EXPECT_TRUE(fromMc->widescreen);
    ASSERT_EQ(fromMc->sprites.size(), 1u);

    std::filesystem::remove_all(dir, ec);
}

} // namespace
} // namespace opus::storyboard
