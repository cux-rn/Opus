// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/core/Result.h"
#include "opus/sources/Chart.h"

#include <filesystem>
#include <string_view>

namespace opus::sources {

/// Parses a StepMania / Etterna / ITGmania `.sm` or `.ssc` chart text. Pure C++, read-only.
[[nodiscard]] Result<Chart> parseStepManiaText(std::string_view input);

/// Reads and parses a `.sm` or `.ssc` file from disk. If `#MUSIC:` is omitted, probes the chart
/// directory for a sibling audio file (standard StepMania fallback). [thread: worker]
[[nodiscard]] Result<Chart> parseStepManiaFile(const std::filesystem::path& path);

} // namespace opus::sources
