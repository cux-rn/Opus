// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/core/Result.h"
#include "opus/sources/Chart.h"

#include <filesystem>
#include <string_view>

namespace opus::sources {

/// Parses a Taiko `.tja` (TJAPlayer3 / OpenTaiko) chart text. Pure C++, read-only.
[[nodiscard]] Result<Chart> parseTaikoText(std::string_view input);

/// Reads and parses a `.tja` file from disk. [thread: worker]
[[nodiscard]] Result<Chart> parseTaikoFile(const std::filesystem::path& path);

} // namespace opus::sources
