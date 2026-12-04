// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/audio/ParametricEq.h"

#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace opus::audio {

/// Offline Harman-target 10-band parametric EQ compensation profile for a headphone or IEM
/// (FEATURE_MATRIX §3). Pure C++, zero Qt, zero network calls.
struct HeadphoneProfile {
    std::string_view id;
    std::string_view brand;
    std::string_view model;
    std::string_view formFactor; ///< "Over-Ear", "On-Ear", or "IEM"
    double preampDb = 0.0;
    std::array<EqBand, 10> bands{};
};

/// Returns the complete built-in offline catalog of headphones & IEMs.
[[nodiscard]] std::span<const HeadphoneProfile> builtInHeadphoneProfiles() noexcept;

/// Case-insensitive multi-token search across brand, model, and form factor.
/// Empty query returns all built-in profiles in catalog order.
[[nodiscard]] std::vector<const HeadphoneProfile*> searchHeadphoneProfiles(std::string_view query);

/// Exact lookup by stable profile `id`, or `nullptr` if unknown.
[[nodiscard]] const HeadphoneProfile* findHeadphoneProfile(std::string_view id) noexcept;

/// Converts a built-in profile into an enabled `EqSettings` ready for `ParametricEq`.
[[nodiscard]] EqSettings toEqSettings(const HeadphoneProfile& profile);

/// Open-source OPRA (Open Profiles for Revealing Audio, CC BY-SA 4.0) parametric EQ profile parsed
/// from `database_v1.jsonl`. Pure C++, zero Qt.
struct OpraHeadphoneProfile {
    std::string id;
    std::string brand;
    std::string model;
    std::string formFactor; ///< "Over-Ear", "On-Ear", "IEM", or "Earbud"
    std::string author;     ///< Attribution: e.g. "Oratory1990", "AutoEQ"
    std::string details;    ///< Optional measurement rig / target notes
    std::string searchKey;  ///< Pre-lowercased concatenation for fast interactive search
    double preampDb = 0.0;
    std::vector<EqBand> bands;
};

/// Parses an OPRA `database_v1.jsonl` document (vendors, products, and `parametric_eq` entries)
/// into a sorted vector of ready-to-apply headphone & IEM profiles. Tolerates malformed lines safely.
[[nodiscard]] std::vector<OpraHeadphoneProfile> parseOpraJsonl(std::string_view jsonlText);

/// Case-insensitive multi-token search across brand, model, form factor, author, and details.
[[nodiscard]] std::vector<const OpraHeadphoneProfile*>
searchOpraProfiles(std::span<const OpraHeadphoneProfile> catalog, std::string_view query,
                   std::size_t maxResults = 60);

/// Exact lookup by OPRA profile `id`, or `nullptr` if not found.
[[nodiscard]] const OpraHeadphoneProfile* findOpraProfile(std::span<const OpraHeadphoneProfile> catalog,
                                                          std::string_view id) noexcept;

/// Converts an OPRA profile into a full 10-band enabled `EqSettings` ready for `ParametricEq`.
[[nodiscard]] EqSettings toEqSettings(const OpraHeadphoneProfile& profile);

} // namespace opus::audio
