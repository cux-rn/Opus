// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace opus::library {

/// Lightweight numeric range predicate (inclusive bounds when present).
struct NumericRange {
    std::optional<double> minVal;
    std::optional<double> maxVal;

    [[nodiscard]] bool matches(double value) const noexcept {
        if (minVal && value < *minVal) {
            return false;
        }
        if (maxVal && value > *maxVal) {
            return false;
        }
        return true;
    }
};

/// Track metadata view supplied by the caller for SmartQuery evaluation.
struct SmartQueryTrackView {
    std::string_view searchKey; ///< Pre-normalized title/artist/album/mapper/phonetic search text.
    std::string_view titleLower;
    std::string_view artistLower;
    std::string_view albumLower;
    std::string_view mapperLower;
    std::string_view pathLower; ///< Normalized lowercase path using forward slashes (`/`).
    std::string_view sourceLower;
    std::string_view modeLower; ///< Beatmap ruleset: "osu", "taiko", "catch", "mania", or "".
    std::string_view extLower;  ///< File extension without leading dot (e.g. "flac", "mp3").
    std::string_view tagsLower; ///< Space-separated lowercase personal tags (e.g. "chill study").
    double bpm = 0.0;
    double starRating = 0.0; ///< Highest beatmap Star Rating (osu! SR), 0 when unknown.
    double duration = 0.0;
    double addedAgeSeconds = -1.0; ///< Seconds elapsed since track was added (< 0 when unknown).
    std::int64_t fileSize = 0;
    int rating = 0;
    int playCount = 0;
    bool lossless = false;
    bool loved = false;
    bool hasVideo = false;
    bool hasStoryboard = false;
    bool isDuplicate = false;
    bool hasArtwork = false;
    bool hasRates = false;
    bool isCue = false;
};

/// Compiled structured smart query supporting both free-text Pinyin/Romaji search terms, `-`
/// negation prefixes (`-source:osu`, `-ext:mp3`, `-tag:chill`, `-remix`), quoted phrases, and
/// field predicates (`bpm:170-200`, `dur:>=5m`, `size:>20mb`, `rating:>=4`, `mapper:sotarks`,
/// `source:osu`, `ext:flac`, `has:video`, `has:sb`, `has:rates`, `is:cue`, `has:art`, `no:art`,
/// `no:bpm`, `loved:true`, `lossless:true`, `is:dup`). Pure C++, no Qt.
struct SmartQuery {
    std::vector<std::string> textTerms;
    std::vector<std::string> excludedTextTerms;
    std::optional<NumericRange> bpmRange;
    std::optional<NumericRange> srRange;
    std::optional<NumericRange> excludedSrRange;
    std::optional<NumericRange> durationRange;
    std::optional<NumericRange> addedAgeRange;
    std::optional<NumericRange> excludedAddedAgeRange;
    std::optional<NumericRange> sizeRange;
    std::optional<NumericRange> ratingRange;
    std::optional<NumericRange> playCountRange;
    std::vector<std::string> mapperTerms;
    std::vector<std::string> excludedMapperTerms;
    std::vector<std::string> titleTerms;
    std::vector<std::string> excludedTitleTerms;
    std::vector<std::string> artistTerms;
    std::vector<std::string> excludedArtistTerms;
    std::vector<std::string> albumTerms;
    std::vector<std::string> excludedAlbumTerms;
    std::vector<std::string> pathTerms;
    std::vector<std::string> excludedPathTerms;
    std::vector<std::string> tagTerms;
    std::vector<std::string> excludedTagTerms;
    std::string sourceFilter;
    std::vector<std::string> excludedSources;
    std::string modeFilter;
    std::vector<std::string> excludedModes;
    std::string extFilter;
    std::vector<std::string> excludedExts;
    std::optional<bool> losslessFilter;
    std::optional<bool> lovedFilter;
    std::optional<bool> videoFilter;
    std::optional<bool> storyboardFilter;
    std::optional<bool> duplicateFilter;
    std::optional<bool> artworkFilter;
    std::optional<bool> hasBpmFilter;
    std::optional<bool> ratesFilter;
    std::optional<bool> cueFilter;

    [[nodiscard]] bool isEmpty() const noexcept {
        return textTerms.empty() && excludedTextTerms.empty() && !bpmRange && !srRange && !excludedSrRange &&
               !durationRange && !addedAgeRange && !excludedAddedAgeRange && !sizeRange && !ratingRange &&
               !playCountRange && mapperTerms.empty() && excludedMapperTerms.empty() && titleTerms.empty() &&
               excludedTitleTerms.empty() && artistTerms.empty() && excludedArtistTerms.empty() &&
               albumTerms.empty() && excludedAlbumTerms.empty() && pathTerms.empty() &&
               excludedPathTerms.empty() && tagTerms.empty() && excludedTagTerms.empty() &&
               sourceFilter.empty() && excludedSources.empty() && modeFilter.empty() &&
               excludedModes.empty() && extFilter.empty() && excludedExts.empty() && !losslessFilter &&
               !lovedFilter && !videoFilter && !storyboardFilter && !duplicateFilter && !artworkFilter &&
               !hasBpmFilter && !ratesFilter && !cueFilter;
    }

    [[nodiscard]] bool matches(const SmartQueryTrackView& track) const noexcept;
};

/// Parses a user search bar string into a compiled SmartQuery.
/// Unrecognized `foo:bar` tokens (such as song titles like `Re:Zero`) remain normal text terms.
[[nodiscard]] SmartQuery parseSmartQuery(std::string_view query);

} // namespace opus::library
