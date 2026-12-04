// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/storyboard/Storyboard.h"

#include <vector>

namespace opus::storyboard {

/// Applies osu! easing curve `easingId` (0..34) to normalized progress `t` in [0, 1].
[[nodiscard]] double applyEasing(int easingId, double t) noexcept;

/// Resolves the relative frame path for an animated sprite (e.g. `foo.png` + frame 3 -> `foo3.png`).
[[nodiscard]] std::string animationFramePath(const std::string& basePath, int frameIndex);

/// Evaluates all visible sprites in `storyboard` at `timeMs` (milliseconds) into `out` in exact
/// draw order (Background -> Pass -> Foreground -> Overlay; Fail layer is skipped).
void evaluateStoryboard(const Storyboard& storyboard, double timeMs, std::vector<SpriteState>& out);

/// Zero-allocation hot-path evaluator for real-time 60-240 Hz rendering.
/// Expects `storyboard.sprites` to already be ordered by draw layer (and Fail sprites removed).
/// Populates `SpriteState::spriteIndex` and `frameIndex` without copying `filePath` strings.
void evaluateStoryboardIndexed(const Storyboard& storyboard, double timeMs, std::vector<SpriteState>& out);

} // namespace opus::storyboard
