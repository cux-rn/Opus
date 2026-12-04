// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/HeadphoneDatabase.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>
#include <unordered_map>

namespace opus::audio {

namespace {

constexpr EqBand ls(double freq, double gain, double q = 0.71) noexcept {
    return {true, FilterType::LowShelf, freq, gain, q};
}

constexpr EqBand pk(double freq, double gain, double q = 1.41) noexcept {
    return {true, FilterType::Peaking, freq, gain, q};
}

constexpr EqBand hs(double freq, double gain, double q = 0.71) noexcept {
    return {true, FilterType::HighShelf, freq, gain, q};
}

// Curated offline Harman-target parametric EQ compensation profiles (10 bands each) for 37 popular
// audiophile, studio, and consumer headphones & IEMs. Negative preamp headroom protects against
// digital clipping even before the true-peak limiter.
constexpr std::array<HeadphoneProfile, 37> kProfiles = {{
    // ---- Sennheiser -----------------------------------------------------------------------------
    {"sennheiser-hd600",
     "Sennheiser",
     "HD 600",
     "Over-Ear",
     -5.8,
     {ls(105, 5.5, 0.71), pk(60, 1.0, 1.2), pk(185, -1.6, 1.1), pk(420, -0.5, 1.4), pk(1200, -0.8, 1.8),
      pk(2600, -1.2, 2.5), pk(3500, -2.0, 2.8), pk(5600, 1.5, 2.2), pk(8200, 1.2, 2.5),
      hs(10500, 1.5, 0.71)}},
    {"sennheiser-hd650",
     "Sennheiser",
     "HD 650 / HD 6XX",
     "Over-Ear",
     -6.2,
     {ls(105, 5.8, 0.71), pk(175, -2.5, 0.9), pk(380, -0.8, 1.4), pk(1100, -0.6, 1.6), pk(2200, 1.2, 2.0),
      pk(3400, -1.0, 2.6), pk(4800, 1.4, 2.2), pk(6800, 1.8, 2.5), pk(9500, 1.2, 2.0), hs(11000, 2.0, 0.71)}},
    {"sennheiser-hd560s",
     "Sennheiser",
     "HD 560S",
     "Over-Ear",
     -4.8,
     {ls(105, 4.5, 0.71), pk(190, -1.0, 1.2), pk(620, 0.6, 1.5), pk(1450, -1.2, 2.2), pk(2800, 1.0, 2.4),
      pk(4500, -2.6, 3.2), pk(6200, -1.4, 2.8), pk(8500, 0.8, 2.2), pk(11500, -0.8, 2.0),
      hs(13000, 0.5, 0.71)}},
    {"sennheiser-hd800s",
     "Sennheiser",
     "HD 800 S",
     "Over-Ear",
     -6.0,
     {ls(105, 5.5, 0.71), pk(165, -1.8, 1.1), pk(520, 0.8, 1.4), pk(1350, -1.0, 1.8), pk(2200, 2.8, 1.9),
      pk(3700, 1.2, 2.4), pk(5850, -4.2, 3.5), pk(7800, -1.5, 2.6), pk(10500, -1.8, 2.4),
      hs(12500, 0.5, 0.71)}},
    {"sennheiser-ie600",
     "Sennheiser",
     "IE 600",
     "IEM",
     -3.5,
     {ls(95, -1.0, 0.71), pk(180, -1.2, 1.3), pk(550, 0.8, 1.4), pk(1400, 0.6, 1.8), pk(2800, 1.4, 2.0),
      pk(4400, -1.6, 2.8), pk(7200, -2.8, 3.2), pk(9600, -2.2, 3.0), pk(12500, -1.2, 2.2),
      hs(14000, -0.5, 0.71)}},
    {"sennheiser-ie200",
     "Sennheiser",
     "IE 200",
     "IEM",
     -4.0,
     {ls(100, 2.5, 0.71), pk(190, -1.0, 1.2), pk(600, 0.8, 1.4), pk(1600, 1.2, 1.8), pk(2900, 1.8, 2.0),
      pk(4800, -1.5, 2.6), pk(7600, -2.5, 3.0), pk(10200, -1.0, 2.4), pk(13000, 0.5, 2.0),
      hs(14500, 0.5, 0.71)}},

    // ---- Hifiman --------------------------------------------------------------------------------
    {"hifiman-sundara",
     "Hifiman",
     "Sundara",
     "Over-Ear",
     -5.8,
     {ls(105, 5.5, 0.71), pk(195, -1.0, 1.1), pk(500, 0.6, 1.5), pk(1050, -0.8, 1.8), pk(1950, 2.6, 2.0),
      pk(3400, 0.8, 2.5), pk(5600, -2.0, 2.8), pk(8400, -2.6, 3.2), pk(11200, -1.2, 2.4),
      hs(13000, -0.8, 0.71)}},
    {"hifiman-edition-xs",
     "Hifiman",
     "Edition XS",
     "Over-Ear",
     -5.2,
     {ls(105, 4.8, 0.71), pk(185, -1.2, 1.2), pk(650, 0.5, 1.4), pk(1150, -0.8, 1.8), pk(1850, 3.2, 2.1),
      pk(3500, 1.0, 2.4), pk(5800, -1.8, 2.8), pk(8600, -2.8, 3.2), pk(11800, -1.5, 2.2),
      hs(13500, -0.6, 0.71)}},
    {"hifiman-arya-stealth",
     "Hifiman",
     "Arya Stealth",
     "Over-Ear",
     -4.8,
     {ls(105, 4.2, 0.71), pk(190, -1.0, 1.2), pk(720, 0.6, 1.5), pk(1200, -0.9, 1.8), pk(1850, 2.8, 2.1),
      pk(3800, 0.8, 2.5), pk(6200, -2.2, 3.0), pk(8800, -2.4, 3.2), pk(12000, -1.4, 2.2),
      hs(14000, -0.8, 0.71)}},
    {"hifiman-ananda",
     "Hifiman",
     "Ananda",
     "Over-Ear",
     -5.5,
     {ls(105, 5.0, 0.71), pk(210, -0.9, 1.2), pk(640, 0.5, 1.4), pk(1200, -0.8, 1.8), pk(1800, 2.8, 2.0),
      pk(3200, -0.8, 2.4), pk(5900, -1.6, 2.8), pk(8200, -3.0, 3.4), pk(11500, -1.4, 2.4),
      hs(13000, -0.5, 0.71)}},

    // ---- Beyerdynamic ---------------------------------------------------------------------------
    {"beyerdynamic-dt770-pro",
     "Beyerdynamic",
     "DT 770 Pro",
     "Over-Ear",
     -5.2,
     {ls(95, 2.2, 0.71), pk(210, 3.2, 1.6), pk(480, -1.2, 1.4), pk(1150, -0.8, 1.6), pk(2400, 1.2, 2.0),
      pk(3900, 2.5, 2.4), pk(5800, -2.8, 3.0), pk(8400, -5.2, 3.6), pk(11500, -2.0, 2.4),
      hs(13000, -1.5, 0.71)}},
    {"beyerdynamic-dt880-pro",
     "Beyerdynamic",
     "DT 880 Pro",
     "Over-Ear",
     -6.0,
     {ls(105, 5.5, 0.71), pk(195, -1.8, 1.1), pk(580, 0.6, 1.4), pk(1300, -0.6, 1.8), pk(2600, 1.2, 2.0),
      pk(4100, 1.4, 2.4), pk(6200, -2.6, 3.0), pk(8400, -5.4, 3.8), pk(11200, -1.8, 2.5),
      hs(13000, -1.0, 0.71)}},
    {"beyerdynamic-dt990-pro",
     "Beyerdynamic",
     "DT 990 Pro",
     "Over-Ear",
     -5.5,
     {ls(95, 4.2, 0.71), pk(175, -3.2, 0.9), pk(520, 0.8, 1.4), pk(1250, -0.6, 1.8), pk(2500, 1.5, 2.0),
      pk(4200, 1.6, 2.4), pk(6100, -3.5, 3.0), pk(8400, -6.5, 3.8), pk(11400, -2.5, 2.5),
      hs(13000, -1.5, 0.71)}},
    {"beyerdynamic-dt1990-pro",
     "Beyerdynamic",
     "DT 1990 Pro",
     "Over-Ear",
     -5.2,
     {ls(105, 4.5, 0.71), pk(185, -2.4, 1.0), pk(620, 0.6, 1.4), pk(1400, -0.5, 1.8), pk(2700, 1.6, 2.0),
      pk(4300, 1.8, 2.5), pk(6300, -2.4, 3.0), pk(8300, -6.2, 4.0), pk(11500, -1.8, 2.4),
      hs(13500, -1.2, 0.71)}},

    // ---- Sony -----------------------------------------------------------------------------------
    {"sony-mdr-7506",
     "Sony",
     "MDR-7506",
     "Over-Ear",
     -4.8,
     {ls(95, 3.6, 0.71), pk(195, -2.2, 1.0), pk(540, 1.0, 1.4), pk(1350, -0.8, 1.8), pk(2900, -2.6, 2.4),
      pk(4600, -2.4, 2.6), pk(6800, -1.6, 2.8), pk(9400, -3.8, 3.2), pk(12200, 1.2, 2.0),
      hs(14000, 1.5, 0.71)}},
    {"sony-wh1000xm4",
     "Sony",
     "WH-1000XM4",
     "Over-Ear",
     -4.5,
     {ls(95, -4.5, 0.71), pk(165, -4.2, 0.8), pk(420, -1.4, 1.3), pk(1050, 1.2, 1.6), pk(2400, 3.2, 1.8),
      pk(4100, 3.6, 2.2), pk(6400, 1.8, 2.5), pk(8800, 2.2, 2.4), pk(11500, 1.5, 2.0), hs(13000, 1.8, 0.71)}},
    {"sony-wh1000xm5",
     "Sony",
     "WH-1000XM5",
     "Over-Ear",
     -4.2,
     {ls(95, -3.5, 0.71), pk(175, -3.8, 0.85), pk(450, -1.0, 1.3), pk(1150, 1.0, 1.6), pk(2600, 2.8, 1.9),
      pk(4300, 3.0, 2.2), pk(6500, 1.6, 2.4), pk(9200, 2.0, 2.4), pk(11800, 1.2, 2.0), hs(13500, 1.5, 0.71)}},
    {"sony-wf1000xm5",
     "Sony",
     "WF-1000XM5",
     "IEM",
     -3.8,
     {ls(95, -2.2, 0.71), pk(185, -2.4, 1.0), pk(520, 0.6, 1.4), pk(1500, 1.0, 1.8), pk(2900, 2.6, 2.0),
      pk(4800, 2.0, 2.4), pk(7200, 1.4, 2.5), pk(9800, 1.8, 2.4), pk(12500, 1.2, 2.0), hs(14000, 1.2, 0.71)}},
    {"sony-ier-m9",
     "Sony",
     "IER-M9",
     "IEM",
     -3.5,
     {ls(95, 1.8, 0.71), pk(195, -1.5, 1.1), pk(580, 0.5, 1.4), pk(1450, 0.8, 1.8), pk(2900, 2.2, 2.0),
      pk(4800, 1.6, 2.4), pk(7400, -0.8, 2.6), pk(10200, 1.4, 2.4), pk(13000, 1.2, 2.0),
      hs(14500, 1.0, 0.71)}},

    // ---- Apple ----------------------------------------------------------------------------------
    {"apple-airpods-pro-2",
     "Apple",
     "AirPods Pro 2",
     "IEM",
     -2.5,
     {ls(90, 0.8, 0.71), pk(190, -1.4, 1.1), pk(520, 0.5, 1.4), pk(1350, 0.8, 1.8), pk(2800, 1.4, 2.0),
      pk(4400, -1.2, 2.5), pk(6600, 1.6, 2.4), pk(9200, 1.0, 2.4), pk(12000, 0.8, 2.0),
      hs(13500, 1.2, 0.71)}},
    {"apple-airpods-max",
     "Apple",
     "AirPods Max",
     "Over-Ear",
     -4.5,
     {ls(95, -1.2, 0.71), pk(175, -1.6, 1.1), pk(540, 0.6, 1.4), pk(1400, -0.8, 1.8), pk(2900, 3.6, 2.0),
      pk(4500, 3.2, 2.4), pk(6800, 1.5, 2.4), pk(9400, 1.2, 2.4), pk(12000, 0.8, 2.0), hs(13500, 1.2, 0.71)}},

    // ---- Audio-Technica -------------------------------------------------------------------------
    {"audio-technica-m50x",
     "Audio-Technica",
     "ATH-M50x",
     "Over-Ear",
     -4.0,
     {ls(95, -1.8, 0.71), pk(165, -3.0, 0.9), pk(420, 1.6, 1.4), pk(1150, -0.8, 1.8), pk(2400, 1.4, 2.0),
      pk(4400, -2.2, 2.8), pk(6800, 1.2, 2.5), pk(9400, -2.4, 3.0), pk(12200, 0.8, 2.2),
      hs(13500, 1.0, 0.71)}},
    {"audio-technica-r70x",
     "Audio-Technica",
     "ATH-R70x",
     "Over-Ear",
     -5.6,
     {ls(105, 5.2, 0.71), pk(185, -2.8, 0.95), pk(520, -0.6, 1.4), pk(1250, 0.5, 1.8), pk(2600, 1.2, 2.0),
      pk(4300, 1.8, 2.4), pk(6800, 1.4, 2.5), pk(9500, 1.0, 2.4), pk(12200, 1.2, 2.0), hs(13500, 1.5, 0.71)}},

    // ---- AKG ------------------------------------------------------------------------------------
    {"akg-k371",
     "AKG",
     "K371",
     "Over-Ear",
     -2.5,
     {ls(95, -0.5, 0.71), pk(180, 0.8, 1.3), pk(540, 0.4, 1.4), pk(1350, -0.6, 1.8), pk(2800, 0.8, 2.0),
      pk(4200, 1.8, 2.4), pk(6600, -0.8, 2.6), pk(9200, 0.8, 2.4), pk(12000, 0.6, 2.0),
      hs(13500, 0.8, 0.71)}},
    {"akg-k702",
     "AKG",
     "K702",
     "Over-Ear",
     -6.2,
     {ls(105, 5.8, 0.71), pk(195, -1.0, 1.2), pk(560, 0.8, 1.4), pk(1350, -0.6, 1.8), pk(2250, -3.2, 2.4),
      pk(3800, 1.4, 2.4), pk(6600, -2.0, 2.8), pk(9200, -1.4, 2.6), pk(12000, 0.8, 2.0),
      hs(13500, 1.0, 0.71)}},

    // ---- Focal ----------------------------------------------------------------------------------
    {"focal-clear-mg",
     "Focal",
     "Clear Mg",
     "Over-Ear",
     -4.6,
     {ls(105, 4.2, 0.71), pk(175, -1.8, 1.0), pk(540, 0.5, 1.4), pk(1350, -1.2, 1.8), pk(2700, 1.6, 2.0),
      pk(4500, 2.0, 2.4), pk(6500, -1.8, 2.8), pk(9400, 1.2, 2.4), pk(12000, 1.4, 2.0),
      hs(13500, 1.5, 0.71)}},
    {"focal-utopia",
     "Focal",
     "Utopia",
     "Over-Ear",
     -4.8,
     {ls(105, 4.5, 0.71), pk(185, -1.4, 1.1), pk(560, 0.5, 1.4), pk(1350, -1.0, 1.8), pk(2800, 1.0, 2.0),
      pk(4400, 1.2, 2.4), pk(6200, -2.4, 3.0), pk(9000, -1.2, 2.6), pk(11800, 0.6, 2.2),
      hs(13500, 0.5, 0.71)}},

    // ---- Moondrop -------------------------------------------------------------------------------
    {"moondrop-chu-2",
     "Moondrop",
     "Chu II",
     "IEM",
     -2.8,
     {ls(95, 1.2, 0.71), pk(195, -1.2, 1.2), pk(580, 0.6, 1.4), pk(1500, 0.6, 1.8), pk(2900, 1.2, 2.0),
      pk(4800, -1.4, 2.6), pk(7400, -1.8, 2.8), pk(10200, -1.0, 2.4), pk(13000, 0.8, 2.0),
      hs(14500, 0.8, 0.71)}},
    {"moondrop-aria-2",
     "Moondrop",
     "Aria 2",
     "IEM",
     -2.5,
     {ls(95, 1.4, 0.71), pk(195, -1.4, 1.2), pk(560, 0.5, 1.4), pk(1500, 0.5, 1.8), pk(2900, 1.0, 2.0),
      pk(4700, -1.2, 2.6), pk(7600, -1.6, 2.8), pk(10400, -0.8, 2.4), pk(13000, 0.6, 2.0),
      hs(14500, 0.6, 0.71)}},
    {"moondrop-blessing-3",
     "Moondrop",
     "Blessing 3",
     "IEM",
     -3.5,
     {ls(95, 3.2, 0.71), pk(190, -0.8, 1.2), pk(580, 0.4, 1.4), pk(1450, 0.4, 1.8), pk(2900, -0.6, 2.0),
      pk(4800, -1.0, 2.6), pk(7600, -1.4, 2.8), pk(10500, -0.8, 2.4), pk(13000, 0.5, 2.0),
      hs(14500, 0.5, 0.71)}},
    {"moondrop-variations",
     "Moondrop",
     "Variations",
     "IEM",
     -2.4,
     {ls(95, -1.2, 0.71), pk(210, 1.8, 1.3), pk(540, 0.5, 1.4), pk(1450, 0.4, 1.8), pk(3000, -0.8, 2.2),
      pk(4900, -0.6, 2.4), pk(7600, -0.8, 2.6), pk(10500, -0.6, 2.4), pk(13000, 0.5, 2.0),
      hs(14500, 0.4, 0.71)}},

    // ---- Truthear -------------------------------------------------------------------------------
    {"truthear-hexa",
     "Truthear",
     "Hexa",
     "IEM",
     -3.6,
     {ls(95, 3.2, 0.71), pk(195, -0.8, 1.2), pk(560, 0.4, 1.4), pk(1450, 0.6, 1.8), pk(2900, 0.8, 2.0),
      pk(4800, -0.8, 2.4), pk(7600, -1.2, 2.8), pk(10500, -0.6, 2.4), pk(13000, 0.6, 2.0),
      hs(14500, 0.5, 0.71)}},
    {"truthear-zero-red",
     "Truthear",
     "Zero:RED",
     "IEM",
     -2.2,
     {ls(95, 1.4, 0.71), pk(195, -0.6, 1.2), pk(560, 0.4, 1.4), pk(1450, 0.4, 1.8), pk(2900, 0.6, 2.0),
      pk(4800, -0.6, 2.4), pk(7600, -1.0, 2.6), pk(10500, -0.5, 2.4), pk(13000, 0.4, 2.0),
      hs(14500, 0.4, 0.71)}},

    // ---- Koss / Etymotic / Shure ----------------------------------------------------------------
    {"koss-porta-pro",
     "Koss",
     "Porta Pro",
     "On-Ear",
     -5.2,
     {ls(95, 3.8, 0.71), pk(165, -4.2, 0.85), pk(480, -1.2, 1.3), pk(1250, 0.8, 1.6), pk(2600, 3.4, 1.9),
      pk(4500, 3.6, 2.2), pk(6800, 2.4, 2.4), pk(9400, 1.8, 2.4), pk(12000, 1.6, 2.0), hs(13500, 2.0, 0.71)}},
    {"koss-ksc75",
     "Koss",
     "KSC75",
     "On-Ear",
     -6.0,
     {ls(105, 5.8, 0.71), pk(210, -1.4, 1.1), pk(560, 0.6, 1.4), pk(1350, -0.8, 1.8), pk(2800, -1.4, 2.2),
      pk(4800, -2.0, 2.6), pk(7200, 1.2, 2.4), pk(9800, 1.4, 2.4), pk(12200, 1.2, 2.0),
      hs(13500, 1.5, 0.71)}},
    {"etymotic-er2xr",
     "Etymotic",
     "ER2XR",
     "IEM",
     -3.8,
     {ls(95, 2.6, 0.71), pk(195, -0.8, 1.2), pk(580, 0.4, 1.4), pk(1450, 0.6, 1.8), pk(2700, -1.6, 2.2),
      pk(4800, 1.4, 2.4), pk(7600, 2.0, 2.6), pk(10500, 2.4, 2.4), pk(13000, 1.8, 2.0),
      hs(14500, 2.0, 0.71)}},
    {"shure-se215",
     "Shure",
     "SE215",
     "IEM",
     -5.0,
     {ls(95, -2.0, 0.71), pk(175, -3.2, 0.9), pk(480, -1.2, 1.3), pk(1350, 0.8, 1.6), pk(2900, 3.8, 1.9),
      pk(4800, 4.2, 2.2), pk(7400, 3.2, 2.4), pk(10200, 2.8, 2.4), pk(13000, 2.2, 2.0),
      hs(14500, 2.4, 0.71)}},
}};

std::string toLowerAscii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (const char ch : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return out;
}

} // namespace

std::span<const HeadphoneProfile> builtInHeadphoneProfiles() noexcept {
    return kProfiles;
}

std::vector<const HeadphoneProfile*> searchHeadphoneProfiles(std::string_view query) {
    std::vector<std::string> tokens;
    const std::string lower = toLowerAscii(query);
    std::size_t pos = 0;
    while (pos < lower.size()) {
        while (pos < lower.size() && std::isspace(static_cast<unsigned char>(lower[pos])) != 0) {
            ++pos;
        }
        const std::size_t start = pos;
        while (pos < lower.size() && std::isspace(static_cast<unsigned char>(lower[pos])) == 0) {
            ++pos;
        }
        if (pos > start) {
            tokens.push_back(lower.substr(start, pos - start));
        }
    }

    std::vector<const HeadphoneProfile*> results;
    results.reserve(kProfiles.size());
    for (const auto& profile : kProfiles) {
        if (tokens.empty()) {
            results.push_back(&profile);
            continue;
        }
        const std::string haystack = toLowerAscii(profile.brand) + ' ' + toLowerAscii(profile.model) + ' ' +
                                     toLowerAscii(profile.formFactor);
        const bool allMatch = std::all_of(tokens.begin(), tokens.end(), [&](const std::string& tok) {
            return haystack.find(tok) != std::string::npos;
        });
        if (allMatch) {
            results.push_back(&profile);
        }
    }
    return results;
}

const HeadphoneProfile* findHeadphoneProfile(std::string_view id) noexcept {
    for (const auto& profile : kProfiles) {
        if (profile.id == id) {
            return &profile;
        }
    }
    return nullptr;
}

EqSettings toEqSettings(const HeadphoneProfile& profile) {
    EqSettings settings;
    settings.enabled = true;
    settings.preampDb = profile.preampDb;
    settings.bands.assign(profile.bands.begin(), profile.bands.end());
    return settings;
}

std::vector<OpraHeadphoneProfile> parseOpraJsonl(std::string_view jsonlText) {
    struct ProductInfo {
        std::string vendorId;
        std::string name;
        std::string formFactor;
    };
    struct RawEq {
        std::string id;
        std::string productId;
        std::string author;
        std::string details;
        double preampDb = 0.0;
        std::vector<EqBand> bands;
    };

    auto mapSubtype = [](std::string_view raw) -> std::string {
        const std::string low = toLowerAscii(raw);
        if (low == "in_ear" || low == "iem") {
            return "IEM";
        }
        if (low == "on_ear") {
            return "On-Ear";
        }
        if (low == "earbud" || low == "earbuds") {
            return "Earbud";
        }
        return "Over-Ear";
    };

    auto mapFilterType = [](std::string_view raw) -> FilterType {
        const std::string low = toLowerAscii(raw);
        if (low == "low_shelf" || low == "lowshelf" || low == "lsc") {
            return FilterType::LowShelf;
        }
        if (low == "high_shelf" || low == "highshelf" || low == "hsc") {
            return FilterType::HighShelf;
        }
        if (low == "low_pass" || low == "lowpass" || low == "lpf") {
            return FilterType::LowPass;
        }
        if (low == "high_pass" || low == "highpass" || low == "hpf") {
            return FilterType::HighPass;
        }
        if (low == "notch") {
            return FilterType::Notch;
        }
        return FilterType::Peaking;
    };

    std::unordered_map<std::string, std::string> vendors;
    std::unordered_map<std::string, ProductInfo> products;
    std::vector<RawEq> rawEqs;

    std::size_t pos = 0;
    while (pos < jsonlText.size()) {
        std::size_t end = jsonlText.find('\n', pos);
        if (end == std::string_view::npos) {
            end = jsonlText.size();
        }
        std::string_view line = jsonlText.substr(pos, end - pos);
        pos = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
            line.remove_suffix(1);
        }
        if (line.empty()) {
            continue;
        }

        const auto obj = nlohmann::json::parse(line.begin(), line.end(), nullptr, false);
        if (obj.is_discarded() || !obj.is_object()) {
            continue;
        }
        const auto typeIt = obj.find("type");
        const auto idIt = obj.find("id");
        const auto dataIt = obj.find("data");
        if (typeIt == obj.end() || !typeIt->is_string() || idIt == obj.end() || !idIt->is_string() ||
            dataIt == obj.end() || !dataIt->is_object()) {
            continue;
        }

        const std::string recType = typeIt->get<std::string>();
        const std::string recId = idIt->get<std::string>();
        const auto& data = *dataIt;

        if (recType == "vendor") {
            if (auto it = data.find("name"); it != data.end() && it->is_string()) {
                vendors[recId] = it->get<std::string>();
            }
        } else if (recType == "product") {
            if (auto pt = data.find("type"); pt != data.end() && pt->is_string() && *pt != "headphones") {
                continue;
            }
            ProductInfo prod;
            if (auto it = data.find("vendor_id"); it != data.end() && it->is_string()) {
                prod.vendorId = it->get<std::string>();
            }
            if (auto it = data.find("name"); it != data.end() && it->is_string()) {
                prod.name = it->get<std::string>();
            }
            if (auto it = data.find("subtype"); it != data.end() && it->is_string()) {
                prod.formFactor = mapSubtype(it->get<std::string>());
            } else {
                prod.formFactor = "Over-Ear";
            }
            if (!prod.name.empty()) {
                products[recId] = std::move(prod);
            }
        } else if (recType == "eq") {
            const auto eqTypeIt = data.find("type");
            if (eqTypeIt == data.end() || !eqTypeIt->is_string() || *eqTypeIt != "parametric_eq") {
                continue;
            }
            const auto paramsIt = data.find("parameters");
            if (paramsIt == data.end() || !paramsIt->is_object()) {
                continue;
            }
            const auto bandsIt = paramsIt->find("bands");
            if (bandsIt == paramsIt->end() || !bandsIt->is_array() || bandsIt->empty()) {
                continue;
            }

            RawEq eq;
            eq.id = recId;
            if (auto it = data.find("product_id"); it != data.end() && it->is_string()) {
                eq.productId = it->get<std::string>();
            }
            if (auto it = data.find("author"); it != data.end() && it->is_string()) {
                eq.author = it->get<std::string>();
            }
            if (auto it = data.find("details"); it != data.end() && it->is_string()) {
                eq.details = it->get<std::string>();
            }
            if (auto it = paramsIt->find("gain_db"); it != paramsIt->end() && it->is_number()) {
                eq.preampDb = std::clamp(it->get<double>(), -18.0, 6.0);
            }

            for (const auto& b : *bandsIt) {
                if (!b.is_object() || eq.bands.size() >= 10) {
                    break;
                }
                const auto fIt = b.find("frequency");
                if (fIt == b.end() || !fIt->is_number()) {
                    continue;
                }
                EqBand band;
                band.enabled = true;
                band.type = (b.contains("type") && b["type"].is_string())
                                ? mapFilterType(b["type"].get<std::string>())
                                : FilterType::Peaking;
                band.frequencyHz = std::clamp(fIt->get<double>(), 20.0, 20000.0);
                band.gainDb = (b.contains("gain_db") && b["gain_db"].is_number())
                                  ? std::clamp(b["gain_db"].get<double>(), -18.0, 18.0)
                                  : 0.0;
                band.q = (b.contains("q") && b["q"].is_number()) ? std::clamp(b["q"].get<double>(), 0.1, 20.0)
                                                                 : 1.41;
                eq.bands.push_back(band);
            }
            if (!eq.bands.empty() && !eq.productId.empty()) {
                rawEqs.push_back(std::move(eq));
            }
        }
    }

    std::vector<OpraHeadphoneProfile> out;
    out.reserve(rawEqs.size());
    for (RawEq& raw : rawEqs) {
        const auto prodIt = products.find(raw.productId);
        if (prodIt == products.end()) {
            continue;
        }
        const ProductInfo& prod = prodIt->second;
        std::string brand = prod.vendorId;
        if (const auto vendIt = vendors.find(prod.vendorId);
            vendIt != vendors.end() && !vendIt->second.empty()) {
            brand = vendIt->second;
        }

        OpraHeadphoneProfile p;
        p.id = std::move(raw.id);
        p.brand = std::move(brand);
        p.model = prod.name;
        p.formFactor = prod.formFactor;
        p.author = raw.author.empty() ? std::string("OPRA") : std::move(raw.author);
        p.details = std::move(raw.details);
        p.searchKey = toLowerAscii(p.brand) + ' ' + toLowerAscii(p.model) + ' ' + toLowerAscii(p.formFactor) +
                      ' ' + toLowerAscii(p.author) + ' ' + toLowerAscii(p.details);
        p.preampDb = raw.preampDb;
        p.bands = std::move(raw.bands);
        out.push_back(std::move(p));
    }

    std::sort(out.begin(), out.end(), [](const OpraHeadphoneProfile& a, const OpraHeadphoneProfile& b) {
        if (a.searchKey != b.searchKey) {
            return a.searchKey < b.searchKey;
        }
        return a.id < b.id;
    });
    return out;
}

std::vector<const OpraHeadphoneProfile*> searchOpraProfiles(std::span<const OpraHeadphoneProfile> catalog,
                                                            std::string_view query, std::size_t maxResults) {
    std::vector<std::string> tokens;
    const std::string lower = toLowerAscii(query);
    std::size_t pos = 0;
    while (pos < lower.size()) {
        while (pos < lower.size() && std::isspace(static_cast<unsigned char>(lower[pos])) != 0) {
            ++pos;
        }
        const std::size_t start = pos;
        while (pos < lower.size() && std::isspace(static_cast<unsigned char>(lower[pos])) == 0) {
            ++pos;
        }
        if (pos > start) {
            tokens.push_back(lower.substr(start, pos - start));
        }
    }

    std::vector<const OpraHeadphoneProfile*> results;
    results.reserve(std::min(catalog.size(), maxResults));
    for (const OpraHeadphoneProfile& profile : catalog) {
        if (!tokens.empty()) {
            const bool allMatch = std::all_of(tokens.begin(), tokens.end(), [&](const std::string& tok) {
                return profile.searchKey.find(tok) != std::string::npos;
            });
            if (!allMatch) {
                continue;
            }
        }
        results.push_back(&profile);
        if (results.size() >= maxResults) {
            break;
        }
    }
    return results;
}

const OpraHeadphoneProfile* findOpraProfile(std::span<const OpraHeadphoneProfile> catalog,
                                            std::string_view id) noexcept {
    for (const OpraHeadphoneProfile& profile : catalog) {
        if (profile.id == id) {
            return &profile;
        }
    }
    return nullptr;
}

EqSettings toEqSettings(const OpraHeadphoneProfile& profile) {
    EqSettings settings;
    settings.enabled = true;
    settings.preampDb = profile.preampDb;
    settings.bands.clear();
    settings.bands.reserve(10);
    for (std::size_t i = 0; i < profile.bands.size() && i < 10; ++i) {
        settings.bands.push_back(profile.bands[i]);
    }
    // Pad unused slots with disabled neutral bands so the 10-band UI always renders cleanly.
    static constexpr std::array<double, 10> kDefaultFreqs = {31.25,  62.5,   125.0,  250.0,  500.0,
                                                             1000.0, 2000.0, 4000.0, 8000.0, 16000.0};
    while (settings.bands.size() < 10) {
        EqBand neutral;
        neutral.enabled = false;
        neutral.type = FilterType::Peaking;
        neutral.frequencyHz = kDefaultFreqs[settings.bands.size()];
        neutral.gainDb = 0.0;
        neutral.q = 1.41;
        settings.bands.push_back(neutral);
    }
    return settings;
}

} // namespace opus::audio
