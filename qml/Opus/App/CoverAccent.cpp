// SPDX-License-Identifier: GPL-3.0-or-later
#include "CoverAccent.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace opus::ui {

namespace {

struct Oklab {
    float L = 0.0f;
    float a = 0.0f;
    float b = 0.0f;
};

float srgbToLinear(float c) {
    return c <= 0.04045f ? (c / 12.92f) : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

float linearToSrgb(float c) {
    c = std::clamp(c, 0.0f, 1.0f);
    return c <= 0.0031308f ? (12.92f * c) : (1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f);
}

Oklab rgbToOklab(float r, float g, float b) {
    const float rl = srgbToLinear(r);
    const float gl = srgbToLinear(g);
    const float bl = srgbToLinear(b);

    const float l = 0.4122214708f * rl + 0.5363325363f * gl + 0.0514459929f * bl;
    const float m = 0.2119034982f * rl + 0.6806995451f * gl + 0.1073969566f * bl;
    const float s = 0.0883024619f * rl + 0.2817188376f * gl + 0.6299787005f * bl;

    const float l_ = std::cbrt(std::max(0.0f, l));
    const float m_ = std::cbrt(std::max(0.0f, m));
    const float s_ = std::cbrt(std::max(0.0f, s));

    return {0.2104542553f * l_ + 0.7936177850f * m_ - 0.0040720468f * s_,
            1.9779984951f * l_ - 2.4285922050f * m_ + 0.4505937099f * s_,
            0.0259040371f * l_ + 0.7827717662f * m_ - 0.8086757660f * s_};
}

QColor oklabToColor(Oklab c) {
    const float l_ = c.L + 0.3963377774f * c.a + 0.2158037573f * c.b;
    const float m_ = c.L - 0.1055613458f * c.a - 0.0638541728f * c.b;
    const float s_ = c.L - 0.0894841775f * c.a - 1.2914855480f * c.b;

    const float l = l_ * l_ * l_;
    const float m = m_ * m_ * m_;
    const float s = s_ * s_ * s_;

    const float rl = +4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s;
    const float gl = -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s;
    const float bl = -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s;

    return QColor::fromRgbF(linearToSrgb(rl), linearToSrgb(gl), linearToSrgb(bl));
}

float distSq(Oklab x, Oklab y) {
    const float dL = x.L - y.L;
    const float da = x.a - y.a;
    const float db = x.b - y.b;
    return dL * dL + da * da + db * db;
}

} // namespace

QColor extractOklabAccent(const QImage& image) {
    if (image.isNull()) {
        return {};
    }
    const QImage small = image.scaled(48, 48, Qt::IgnoreAspectRatio, Qt::FastTransformation)
                             .convertToFormat(QImage::Format_RGB32);
    const int w = small.width();
    const int h = small.height();
    std::vector<Oklab> samples;
    samples.reserve(static_cast<std::size_t>(w * h));

    for (int y = 0; y < h; ++y) {
        const auto* line = reinterpret_cast<const QRgb*>(small.constScanLine(y));
        for (int x = 0; x < w; ++x) {
            const QRgb px = line[x];
            const Oklab lab = rgbToOklab(qRed(px) / 255.0f, qGreen(px) / 255.0f, qBlue(px) / 255.0f);
            // Skip near-black and near-white extremes so accents stay lively.
            if (lab.L > 0.14f && lab.L < 0.94f) {
                samples.push_back(lab);
            }
        }
    }
    if (samples.size() < 8) {
        return {};
    }

    constexpr std::size_t kClusters = 4;
    std::array<Oklab, kClusters> centers{};
    for (std::size_t k = 0; k < kClusters; ++k) {
        centers[k] = samples[(samples.size() * (2 * k + 1)) / (2 * kClusters)];
    }

    std::array<int, kClusters> counts{};
    for (int iter = 0; iter < 6; ++iter) {
        std::array<Oklab, kClusters> sums{};
        counts.fill(0);
        for (const Oklab& s : samples) {
            std::size_t best = 0;
            float bestD = distSq(s, centers[0]);
            for (std::size_t k = 1; k < kClusters; ++k) {
                const float d = distSq(s, centers[k]);
                if (d < bestD) {
                    bestD = d;
                    best = k;
                }
            }
            sums[best].L += s.L;
            sums[best].a += s.a;
            sums[best].b += s.b;
            ++counts[best];
        }
        for (std::size_t k = 0; k < kClusters; ++k) {
            if (counts[k] > 0) {
                const float inv = 1.0f / static_cast<float>(counts[k]);
                centers[k] = {sums[k].L * inv, sums[k].a * inv, sums[k].b * inv};
            }
        }
    }

    // Score each cluster by chroma * population^(0.35): favors vivid colors without picking tiny noise.
    float bestScore = -1.0f;
    Oklab winner{};
    for (std::size_t k = 0; k < kClusters; ++k) {
        if (counts[k] == 0) {
            continue;
        }
        const float chroma = std::hypot(centers[k].a, centers[k].b);
        const float share = static_cast<float>(counts[k]) / static_cast<float>(samples.size());
        const float score = chroma * std::pow(share, 0.35f);
        if (score > bestScore) {
            bestScore = score;
            winner = centers[k];
        }
    }

    const float chroma = std::hypot(winner.a, winner.b);
    if (chroma < 0.035f) {
        return {}; // Achromatic cover: caller falls back to default Theme accent.
    }

    // Normalize lightness & chroma so the accent glows legibly on Now Playing's dark glass stage.
    const float targetChroma = std::clamp(chroma * 1.15f, 0.11f, 0.21f);
    const float scale = targetChroma / chroma;
    winner.L = std::clamp(winner.L, 0.66f, 0.80f);
    winner.a *= scale;
    winner.b *= scale;
    return oklabToColor(winner);
}

} // namespace opus::ui
