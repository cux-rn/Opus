// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <limits>
#include <string>
#include <vector>

namespace opus::storyboard {

enum class Layer {
    Background = 0,
    Fail = 1,
    Pass = 2,
    Foreground = 3,
    Overlay = 4,
};

enum class Origin {
    TopLeft = 0,
    TopCentre = 1,
    TopRight = 2,
    CentreLeft = 3,
    Centre = 4,
    CentreRight = 5,
    BottomLeft = 6,
    BottomCentre = 7,
    BottomRight = 8,
};

enum class LoopType {
    LoopForever = 0,
    LoopOnce = 1,
};

enum class CommandType {
    Fade,
    Move,
    MoveX,
    MoveY,
    Scale,
    VectorScale,
    Rotate,
    Color,
    FlipH,
    FlipV,
    Additive,
};

/// One flattened storyboard timeline command (loops are unrolled at parse time for fast evaluation).
struct Command {
    CommandType type = CommandType::Fade;
    int easing = 0;
    double startMs = 0.0;
    double endMs = 0.0;
    double sx = 0.0;
    double sy = 0.0;
    double sz = 0.0;
    double ex = 0.0;
    double ey = 0.0;
    double ez = 0.0;
};

/// One visual sprite or frame-by-frame animation in an osu! storyboard.
struct Sprite {
    Layer layer = Layer::Background;
    Origin origin = Origin::Centre;
    std::string filePath; ///< Relative path as declared in .osu/.osb (forward-slash normalized).
    double baseX = 320.0;
    double baseY = 240.0;

    bool isAnimation = false;
    int frameCount = 1;
    double frameDelayMs = 100.0;
    LoopType loopType = LoopType::LoopForever;

    double minTimeMs = std::numeric_limits<double>::infinity();
    double maxTimeMs = -std::numeric_limits<double>::infinity();
    std::vector<Command> commands;
};

/// Complete parsed storyboard (merged from .osu [Events] and companion .osb).
struct Storyboard {
    bool widescreen = false;
    /// Beatmap static background image from `.osu` `[Events]` (`0,0,"bg.jpg"`), normalized.
    std::string backgroundFile;
    /// True when the storyboard explicitly references `backgroundFile` as a Sprite (osu! wiki
    /// General Rules: referencing the beatmap background suppresses the default static backdrop).
    bool hidesBackground = false;
    std::vector<Sprite> sprites;

    [[nodiscard]] bool empty() const noexcept { return sprites.empty(); }
};

/// Evaluated render state of one visible sprite at a specific playback timestamp.
/// Coordinates live in osu!'s 640×480 logical space (x extends to -107..747 for 16:9 widescreen).
struct SpriteState {
    std::string filePath;
    std::size_t spriteIndex = 0; ///< Index into `Storyboard::sprites`.
    int frameIndex = 0;          ///< Resolved animation frame index (0 for static sprites).
    Origin origin = Origin::Centre;
    double x = 320.0;
    double y = 240.0;
    double scaleX = 1.0;
    double scaleY = 1.0;
    double rotationRad = 0.0;
    double opacity = 1.0;
    float r = 1.0f;
    float g = 1.0f;
    float b = 1.0f;
    bool flipH = false;
    bool flipV = false;
    bool additive = false;
};

} // namespace opus::storyboard
