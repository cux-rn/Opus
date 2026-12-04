// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace opus::sources {

/// Fallback metadata for a Geometry Dash official OST or Newgrounds custom track.
struct GeometryDashTrackInfo {
    std::string title;
    std::string artist;
    std::string album;
    int trackNumber = 0;
};

/// Returns true if `folder` looks like a Geometry Dash user song cache (`%LOCALAPPDATA%/GeometryDash`
/// containing `CCGameManager.dat` / `CCLocalLevels.dat`) or its `Resources` soundtrack folder.
/// Strictly read-only.
[[nodiscard]] bool isGeometryDashFolder(const std::filesystem::path& folder);

/// Returns true if an audio file inside a Geometry Dash directory is a short UI/gameplay sound
/// effect (e.g. `explode_11.ogg`, `playSound_01.ogg`, `chestOpen01.ogg`) that should be skipped.
[[nodiscard]] bool isGeometryDashSfxFile(std::string_view stem, std::string_view extension) noexcept;

/// Resolves official Geometry Dash OST filenames (e.g. `StereoMadness`, `Electroman`, `Deadlocked`)
/// or numeric Newgrounds custom song IDs (e.g. `467339`) into clean display metadata.
[[nodiscard]] std::optional<GeometryDashTrackInfo> lookupGeometryDashTrack(std::string_view stem);

} // namespace opus::sources
