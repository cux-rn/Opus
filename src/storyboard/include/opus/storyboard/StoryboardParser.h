// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/core/Result.h"
#include "opus/storyboard/Storyboard.h"

#include <filesystem>
#include <string_view>

namespace opus::storyboard {

/// Parses storyboard events from raw `.osu` and/or `.osb` UTF-8 text.
/// Supports `[Variables]` substitution, `Sprite` / `Animation`, `L` loop unrolling, and all
/// standard visual commands (`F`, `M`, `MX`, `MY`, `S`, `V`, `R`, `C`, `P`).
[[nodiscard]] Storyboard parseStoryboardText(std::string_view osuText, std::string_view osbText = {});

/// Loads a storyboard from a `.osu` or `.osb` file on disk. When given a `.osu` file, also
/// discovers and merges any companion `.osb` file in the same beatmap folder (standard osu! layout).
[[nodiscard]] Result<Storyboard> loadStoryboardFile(const std::filesystem::path& path);

} // namespace opus::storyboard
