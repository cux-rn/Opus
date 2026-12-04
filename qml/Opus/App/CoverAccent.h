// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtGui/QColor>
#include <QtGui/QImage>

namespace opus::ui {

/// Extracts a vivid, dark-backdrop-legible accent color from `image` in OKLab perceptual color
/// space using a lightweight 4-cluster k-means pass (DESIGN_SYSTEM §9.4).
/// Returns an invalid QColor when the image is empty or nearly achromatic.
[[nodiscard]] QColor extractOklabAccent(const QImage& image);

} // namespace opus::ui
