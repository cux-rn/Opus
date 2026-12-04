// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/core/Result.h"
#include "opus/sources/Chart.h"

#include <filesystem>
#include <string_view>

namespace opus::sources {

/// Parses a Quaver `.qua` YAML chart text. Pure C++, read-only, zero external YAML dependencies.
[[nodiscard]] Result<Chart> parseQuaverText(std::string_view input);

/// Reads and parses a `.qua` file from disk. [thread: worker]
[[nodiscard]] Result<Chart> parseQuaverFile(const std::filesystem::path& path);

} // namespace opus::sources
