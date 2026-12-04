// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/storyboard/StoryboardEvaluator.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace opus::storyboard {

namespace {

double bounceOut(double t) noexcept {
    if (t < 1.0 / 2.75) {
        return 7.5625 * t * t;
    }
    if (t < 2.0 / 2.75) {
        t -= 1.5 / 2.75;
        return 7.5625 * t * t + 0.75;
    }
    if (t < 2.5 / 2.75) {
        t -= 2.25 / 2.75;
        return 7.5625 * t * t + 0.9375;
    }
    t -= 2.625 / 2.75;
    return 7.5625 * t * t + 0.984375;
}

double elasticOut(double t, double period) noexcept {
    if (t <= 0.0 || t >= 1.0) {
        return t;
    }
    return std::pow(2.0, -10.0 * t) * std::sin((t - period / 4.0) * (2.0 * std::numbers::pi) / period) + 1.0;
}

double lerp(double a, double b, double t) noexcept {
    return a + (b - a) * t;
}

struct ScalarChannel {
    struct Sample {
        const Command* cmd = nullptr;
        double s = 0.0;
        double e = 0.0;
    };

    Sample first;
    Sample active;
    Sample lastEnded;

    void observe(const Command& c, double sv, double ev, double timeMs) noexcept {
        if (first.cmd == nullptr || c.startMs < first.cmd->startMs) {
            first = {&c, sv, ev};
        }
        if (timeMs >= c.startMs && timeMs <= c.endMs) {
            active = {&c, sv, ev}; // Prefer latest matching command at exact timestamp (e.g. instant jumps)
        } else if (c.endMs < timeMs && (lastEnded.cmd == nullptr || c.endMs >= lastEnded.cmd->endMs)) {
            lastEnded = {&c, sv, ev};
        }
    }

    [[nodiscard]] bool resolve(double timeMs, double& out) const noexcept {
        if (first.cmd == nullptr) {
            return false;
        }
        if (active.cmd != nullptr) {
            const double span = active.cmd->endMs - active.cmd->startMs;
            const double t =
                span > 1e-6 ? applyEasing(active.cmd->easing, (timeMs - active.cmd->startMs) / span) : 1.0;
            out = lerp(active.s, active.e, t);
            return true;
        }
        if (lastEnded.cmd != nullptr) {
            out = lastEnded.e;
            return true;
        }
        out = first.s;
        return true;
    }
};

struct ColorChannel {
    const Command* first = nullptr;
    const Command* active = nullptr;
    const Command* lastEnded = nullptr;

    void observe(const Command& c, double timeMs) noexcept {
        if (first == nullptr || c.startMs < first->startMs) {
            first = &c;
        }
        if (timeMs >= c.startMs && timeMs <= c.endMs) {
            active = &c;
        } else if (c.endMs < timeMs && (lastEnded == nullptr || c.endMs >= lastEnded->endMs)) {
            lastEnded = &c;
        }
    }

    [[nodiscard]] bool resolve(double timeMs, double& outR, double& outG, double& outB) const noexcept {
        if (first == nullptr) {
            return false;
        }
        if (active != nullptr) {
            const double span = active->endMs - active->startMs;
            const double t =
                span > 1e-6 ? applyEasing(active->easing, (timeMs - active->startMs) / span) : 1.0;
            outR = lerp(active->sx, active->ex, t);
            outG = lerp(active->sy, active->ey, t);
            outB = lerp(active->sz, active->ez, t);
            return true;
        }
        if (lastEnded != nullptr) {
            outR = lastEnded->ex;
            outG = lastEnded->ey;
            outB = lastEnded->ez;
            return true;
        }
        outR = first->sx;
        outG = first->sy;
        outB = first->sz;
        return true;
    }
};

bool isParameterActive(const Command& c, double timeMs) noexcept {
    if (c.startMs == c.endMs) {
        return timeMs >= c.startMs;
    }
    return timeMs >= c.startMs && timeMs <= c.endMs;
}

bool evaluateSprite(const Sprite& s, std::size_t spriteIndex, double timeMs, bool populatePath,
                    SpriteState& st) {
    if (timeMs < s.minTimeMs || timeMs > s.maxTimeMs) {
        return false;
    }

    ScalarChannel fade;
    ScalarChannel posX;
    ScalarChannel posY;
    ScalarChannel scaleXTrack;
    ScalarChannel scaleYTrack;
    ScalarChannel rotate;
    ColorChannel color;
    bool flipH = false;
    bool flipV = false;
    bool additive = false;

    for (const Command& c : s.commands) {
        switch (c.type) {
        case CommandType::Fade:
            fade.observe(c, c.sx, c.ex, timeMs);
            break;
        case CommandType::Move:
            posX.observe(c, c.sx, c.ex, timeMs);
            posY.observe(c, c.sy, c.ey, timeMs);
            break;
        case CommandType::MoveX:
            posX.observe(c, c.sx, c.ex, timeMs);
            break;
        case CommandType::MoveY:
            posY.observe(c, c.sx, c.ex, timeMs);
            break;
        case CommandType::Scale:
            scaleXTrack.observe(c, c.sx, c.ex, timeMs);
            scaleYTrack.observe(c, c.sx, c.ex, timeMs);
            break;
        case CommandType::VectorScale:
            scaleXTrack.observe(c, c.sx, c.ex, timeMs);
            scaleYTrack.observe(c, c.sy, c.ey, timeMs);
            break;
        case CommandType::Rotate:
            rotate.observe(c, c.sx, c.ex, timeMs);
            break;
        case CommandType::Color:
            color.observe(c, timeMs);
            break;
        case CommandType::FlipH:
            if (!flipH && isParameterActive(c, timeMs)) {
                flipH = true;
            }
            break;
        case CommandType::FlipV:
            if (!flipV && isParameterActive(c, timeMs)) {
                flipV = true;
            }
            break;
        case CommandType::Additive:
            if (!additive && isParameterActive(c, timeMs)) {
                additive = true;
            }
            break;
        }
    }

    double opacity = 1.0;
    (void)fade.resolve(timeMs, opacity);
    opacity = std::clamp(opacity, 0.0, 1.0);
    if (opacity <= 0.002) {
        return false;
    }

    double scaleX = 1.0;
    double scaleY = 1.0;
    (void)scaleXTrack.resolve(timeMs, scaleX);
    (void)scaleYTrack.resolve(timeMs, scaleY);
    if (std::abs(scaleX) <= 1e-4 || std::abs(scaleY) <= 1e-4) {
        return false;
    }

    double x = s.baseX;
    double y = s.baseY;
    (void)posX.resolve(timeMs, x);
    (void)posY.resolve(timeMs, y);

    double rot = 0.0;
    (void)rotate.resolve(timeMs, rot);

    double r = 255.0;
    double g = 255.0;
    double b = 255.0;
    (void)color.resolve(timeMs, r, g, b);

    int frameIdx = 0;
    if (s.isAnimation && s.frameCount > 1) {
        const double elapsed = std::max(0.0, timeMs - s.minTimeMs);
        frameIdx = static_cast<int>(std::floor(elapsed / s.frameDelayMs));
        if (s.loopType == LoopType::LoopOnce) {
            frameIdx = std::clamp(frameIdx, 0, s.frameCount - 1);
        } else {
            frameIdx = frameIdx % s.frameCount;
        }
    }

    if (populatePath) {
        if (s.isAnimation && s.frameCount > 1) {
            st.filePath = animationFramePath(s.filePath, frameIdx);
        } else {
            st.filePath = s.filePath;
        }
    } else {
        st.filePath.clear();
    }
    st.spriteIndex = spriteIndex;
    st.frameIndex = frameIdx;
    st.origin = s.origin;
    st.x = x;
    st.y = y;
    st.scaleX = scaleX;
    st.scaleY = scaleY;
    st.rotationRad = rot;
    st.opacity = opacity;
    st.r = static_cast<float>(std::clamp(r / 255.0, 0.0, 1.0));
    st.g = static_cast<float>(std::clamp(g / 255.0, 0.0, 1.0));
    st.b = static_cast<float>(std::clamp(b / 255.0, 0.0, 1.0));
    st.flipH = flipH;
    st.flipV = flipV;
    st.additive = additive;
    return true;
}

} // namespace

double applyEasing(int easingId, double t) noexcept {
    t = std::clamp(t, 0.0, 1.0);
    constexpr double kBack = 1.70158;
    constexpr double kBackInOut = 1.70158 * 1.525;

    switch (easingId) {
    case 0:
        return t;
    case 1: // Out (QuadOut)
    case 4:
        return -t * (t - 2.0);
    case 2: // In (QuadIn)
    case 3:
        return t * t;
    case 5: // QuadInOut
        return t < 0.5 ? (2.0 * t * t) : (-1.0 + (4.0 - 2.0 * t) * t);
    case 6: // CubicIn
        return t * t * t;
    case 7: { // CubicOut
        const double u = t - 1.0;
        return u * u * u + 1.0;
    }
    case 8: { // CubicInOut
        if (t < 0.5) {
            return 4.0 * t * t * t;
        }
        const double u = 2.0 * t - 2.0;
        return 0.5 * u * u * u + 1.0;
    }
    case 9: // QuartIn
        return t * t * t * t;
    case 10: { // QuartOut
        const double u = t - 1.0;
        return 1.0 - u * u * u * u;
    }
    case 11: { // QuartInOut
        if (t < 0.5) {
            return 8.0 * t * t * t * t;
        }
        const double u = t - 1.0;
        return 1.0 - 8.0 * u * u * u * u;
    }
    case 12: // QuintIn
        return t * t * t * t * t;
    case 13: { // QuintOut
        const double u = t - 1.0;
        return u * u * u * u * u + 1.0;
    }
    case 14: { // QuintInOut
        if (t < 0.5) {
            return 16.0 * t * t * t * t * t;
        }
        const double u = 2.0 * t - 2.0;
        return 0.5 * u * u * u * u * u + 1.0;
    }
    case 15: // SineIn
        return 1.0 - std::cos(t * std::numbers::pi * 0.5);
    case 16: // SineOut
        return std::sin(t * std::numbers::pi * 0.5);
    case 17: // SineInOut
        return 0.5 * (1.0 - std::cos(std::numbers::pi * t));
    case 18: // ExpoIn
        return t <= 0.0 ? 0.0 : std::pow(2.0, 10.0 * (t - 1.0));
    case 19: // ExpoOut
        return t >= 1.0 ? 1.0 : (1.0 - std::pow(2.0, -10.0 * t));
    case 20: // ExpoInOut
        if (t <= 0.0 || t >= 1.0) {
            return t;
        }
        return t < 0.5 ? 0.5 * std::pow(2.0, 20.0 * t - 10.0) : 1.0 - 0.5 * std::pow(2.0, -20.0 * t + 10.0);
    case 21: // CircIn
        return 1.0 - std::sqrt(std::max(0.0, 1.0 - t * t));
    case 22: { // CircOut
        const double u = t - 1.0;
        return std::sqrt(std::max(0.0, 1.0 - u * u));
    }
    case 23: // CircInOut
        return t < 0.5 ? 0.5 * (1.0 - std::sqrt(std::max(0.0, 1.0 - 4.0 * t * t)))
                       : 0.5 * (std::sqrt(std::max(0.0, -(2.0 * t - 3.0) * (2.0 * t - 1.0))) + 1.0);
    case 24: // ElasticIn
        return t <= 0.0 || t >= 1.0 ? t
                                    : -std::pow(2.0, 10.0 * (t - 1.0)) *
                                          std::sin((t - 1.075) * (2.0 * std::numbers::pi) / 0.3);
    case 25: // ElasticOut
        return elasticOut(t, 0.3);
    case 26: // ElasticHalfOut
        return elasticOut(t * 0.5, 0.3);
    case 27: // ElasticQuarterOut
        return elasticOut(t * 0.25, 0.3);
    case 28: // ElasticInOut
        if (t <= 0.0 || t >= 1.0) {
            return t;
        }
        return t < 0.5 ? -0.5 * std::pow(2.0, 20.0 * t - 10.0) *
                             std::sin((20.0 * t - 11.125) * (2.0 * std::numbers::pi) / 4.5)
                       : 0.5 * std::pow(2.0, -20.0 * t + 10.0) *
                                 std::sin((20.0 * t - 11.125) * (2.0 * std::numbers::pi) / 4.5) +
                             1.0;
    case 29: // BackIn
        return t * t * ((kBack + 1.0) * t - kBack);
    case 30: { // BackOut
        const double u = t - 1.0;
        return u * u * ((kBack + 1.0) * u + kBack) + 1.0;
    }
    case 31: { // BackInOut
        const double u = t * 2.0;
        if (u < 1.0) {
            return 0.5 * (u * u * ((kBackInOut + 1.0) * u - kBackInOut));
        }
        const double v = u - 2.0;
        return 0.5 * (v * v * ((kBackInOut + 1.0) * v + kBackInOut) + 2.0);
    }
    case 32: // BounceIn
        return 1.0 - bounceOut(1.0 - t);
    case 33: // BounceOut
        return bounceOut(t);
    case 34: // BounceInOut
        return t < 0.5 ? 0.5 * (1.0 - bounceOut(1.0 - 2.0 * t)) : 0.5 * bounceOut(2.0 * t - 1.0) + 0.5;
    default:
        return t;
    }
}

std::string animationFramePath(const std::string& basePath, int frameIndex) {
    const std::size_t dot = basePath.find_last_of('.');
    const std::size_t slash = basePath.find_last_of('/');
    if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) {
        return basePath.substr(0, dot) + std::to_string(frameIndex) + basePath.substr(dot);
    }
    return basePath + std::to_string(frameIndex);
}

void evaluateStoryboard(const Storyboard& storyboard, double timeMs, std::vector<SpriteState>& out) {
    out.clear();
    if (storyboard.sprites.empty()) {
        return;
    }

    static constexpr std::array<Layer, 4> kDrawOrder{Layer::Background, Layer::Pass, Layer::Foreground,
                                                     Layer::Overlay};

    for (const Layer layer : kDrawOrder) {
        for (std::size_t i = 0; i < storyboard.sprites.size(); ++i) {
            const Sprite& s = storyboard.sprites[i];
            if (s.layer != layer) {
                continue;
            }
            SpriteState st;
            if (evaluateSprite(s, i, timeMs, /*populatePath=*/true, st)) {
                out.push_back(std::move(st));
            }
        }
    }
}

void evaluateStoryboardIndexed(const Storyboard& storyboard, double timeMs, std::vector<SpriteState>& out) {
    out.clear();
    if (storyboard.sprites.empty()) {
        return;
    }

    SpriteState st;
    for (std::size_t i = 0; i < storyboard.sprites.size(); ++i) {
        const Sprite& s = storyboard.sprites[i];
        if (s.layer == Layer::Fail) {
            continue;
        }
        if (evaluateSprite(s, i, timeMs, /*populatePath=*/false, st)) {
            out.push_back(st);
        }
    }
}

} // namespace opus::storyboard
