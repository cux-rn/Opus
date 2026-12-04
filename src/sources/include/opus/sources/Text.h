// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/core/Result.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

/// Small text helpers shared by the source adapters. ASCII-only case handling on purpose:
/// chart keys and file extensions are ASCII; display text is never case-folded here.
namespace opus::sources::text {

[[nodiscard]] std::string_view trim(std::string_view s) noexcept;
[[nodiscard]] std::string_view stripUtf8Bom(std::string_view s) noexcept;
[[nodiscard]] bool startsWith(std::string_view s, std::string_view prefix) noexcept;
[[nodiscard]] bool iequals(std::string_view a, std::string_view b) noexcept;
[[nodiscard]] std::string toLowerAscii(std::string_view s);

[[nodiscard]] std::optional<double> parseDouble(std::string_view s) noexcept;
[[nodiscard]] std::optional<std::int64_t> parseInt(std::string_view s) noexcept;

/// Decodes %XX escapes (Malody stores some names URL-encoded). Invalid escapes are kept as-is.
[[nodiscard]] std::string percentDecode(std::string_view s);

/// UTF-8 conversions for std::filesystem::path, which is UTF-16 on Windows.
[[nodiscard]] std::string toUtf8(const std::filesystem::path& path);
[[nodiscard]] std::filesystem::path fromUtf8(std::string_view utf8);

/// Reads a whole file. Refuses files larger than `maxBytes`.
[[nodiscard]] Result<std::string> readFile(const std::filesystem::path& path, std::uintmax_t maxBytes);

} // namespace opus::sources::text
