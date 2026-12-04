// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/HeadphoneDatabase.h"

#include <gtest/gtest.h>

#include <unordered_set>

namespace opus::audio {
namespace {

TEST(HeadphoneDatabaseTest, AllBuiltInProfilesAreValidUniqueAndSafeHeadroom) {
    const auto profiles = builtInHeadphoneProfiles();
    ASSERT_GE(profiles.size(), 30u);

    std::unordered_set<std::string_view> seenIds;
    for (const HeadphoneProfile& p : profiles) {
        EXPECT_FALSE(p.id.empty());
        EXPECT_TRUE(seenIds.insert(p.id).second) << "Duplicate profile ID: " << p.id;
        EXPECT_FALSE(p.brand.empty());
        EXPECT_FALSE(p.model.empty());
        EXPECT_TRUE(p.formFactor == "Over-Ear" || p.formFactor == "On-Ear" || p.formFactor == "IEM");
        EXPECT_LE(p.preampDb, 0.0) << p.id << " should have non-positive preamp headroom";
        EXPECT_GE(p.preampDb, -12.0);

        for (const EqBand& b : p.bands) {
            EXPECT_TRUE(b.enabled);
            EXPECT_GE(b.frequencyHz, 20.0);
            EXPECT_LE(b.frequencyHz, 20000.0);
            EXPECT_GE(b.q, 0.3);
            EXPECT_LE(b.q, 12.0);
            EXPECT_GE(b.gainDb, -12.0);
            EXPECT_LE(b.gainDb, 12.0);
        }

        const EqSettings eq = toEqSettings(p);
        EXPECT_TRUE(eq.enabled);
        EXPECT_TRUE(eq.isActive());
        EXPECT_EQ(eq.bands.size(), 10u);
    }
}

TEST(HeadphoneDatabaseTest, SearchSupportsCaseInsensitiveMultiTokenQueriesAndExactLookup) {
    const auto all = searchHeadphoneProfiles("");
    EXPECT_EQ(all.size(), builtInHeadphoneProfiles().size());

    const auto hd600 = searchHeadphoneProfiles("senn 600");
    ASSERT_FALSE(hd600.empty());
    EXPECT_EQ(hd600.front()->id, "sennheiser-hd600");

    const auto iems = searchHeadphoneProfiles("IEM");
    EXPECT_GE(iems.size(), 10u);
    for (const auto* p : iems) {
        EXPECT_EQ(p->formFactor, "IEM");
    }

    const auto blessing = searchHeadphoneProfiles("moondrop blessing");
    ASSERT_EQ(blessing.size(), 1u);
    EXPECT_EQ(blessing.front()->id, "moondrop-blessing-3");

    EXPECT_NE(findHeadphoneProfile("hifiman-sundara"), nullptr);
    EXPECT_EQ(findHeadphoneProfile("does-not-exist"), nullptr);
}

TEST(HeadphoneDatabaseTest, ParsesOpraJsonlVendorsProductsAndParametricEqProfiles) {
    const std::string sampleJsonl =
        R"({"type":"vendor","id":"sennheiser","data":{"name":"Sennheiser"}})"
        "\n"
        R"({"type":"vendor","id":"moondrop","data":{"name":"Moondrop"}})"
        "\n"
        R"({"type":"product","id":"sennheiser::hd600","data":{"name":"HD 600","type":"headphones","subtype":"over_ear","vendor_id":"sennheiser"}})"
        "\n"
        R"({"type":"product","id":"moondrop::dusk","data":{"name":"Dusk","type":"headphones","subtype":"in_ear","vendor_id":"moondrop"}})"
        "\n"
        R"({"type":"eq","id":"sennheiser:hd600::oratory1990","data":{"product_id":"sennheiser::hd600","author":"Oratory1990","details":"Harman OE 2018","type":"parametric_eq","parameters":{"gain_db":-6.4,"bands":[{"type":"low_shelf","frequency":105,"gain_db":6.2,"q":0.71},{"type":"peak_dip","frequency":3300,"gain_db":-2.5,"q":2.1},{"type":"high_shelf","frequency":10000,"gain_db":1.5,"q":0.71}]}}})"
        "\n"
        R"({"type":"eq","id":"moondrop:dusk::autoeq_crin","data":{"product_id":"moondrop::dusk","author":"AutoEQ","details":"Measured by Crinacle","type":"parametric_eq","parameters":{"gain_db":-3.1,"bands":[{"type":"low_shelf","frequency":95,"gain_db":2.0,"q":0.7},{"type":"peak_dip","frequency":2500,"gain_db":-1.8,"q":1.9}]}}})"
        "\n"
        "{malformed line ignored safely\n";

    const auto catalog = parseOpraJsonl(sampleJsonl);
    ASSERT_EQ(catalog.size(), 2u);

    const auto senn = searchOpraProfiles(catalog, "sennheiser oratory");
    ASSERT_EQ(senn.size(), 1u);
    EXPECT_EQ(senn[0]->brand, "Sennheiser");
    EXPECT_EQ(senn[0]->model, "HD 600");
    EXPECT_EQ(senn[0]->formFactor, "Over-Ear");
    EXPECT_EQ(senn[0]->author, "Oratory1990");
    EXPECT_DOUBLE_EQ(senn[0]->preampDb, -6.4);
    ASSERT_EQ(senn[0]->bands.size(), 3u);
    EXPECT_EQ(senn[0]->bands[0].type, FilterType::LowShelf);
    EXPECT_EQ(senn[0]->bands[1].type, FilterType::Peaking);
    EXPECT_EQ(senn[0]->bands[2].type, FilterType::HighShelf);

    // Converting a 3-band OPRA profile pads to 10 bands with disabled neutral tail slots.
    const EqSettings eq = toEqSettings(*senn[0]);
    EXPECT_TRUE(eq.enabled);
    ASSERT_EQ(eq.bands.size(), 10u);
    EXPECT_TRUE(eq.bands[0].enabled);
    EXPECT_TRUE(eq.bands[2].enabled);
    EXPECT_FALSE(eq.bands[3].enabled);

    const auto dusk = findOpraProfile(catalog, "moondrop:dusk::autoeq_crin");
    ASSERT_NE(dusk, nullptr);
    EXPECT_EQ(dusk->formFactor, "IEM");
}

} // namespace
} // namespace opus::audio
