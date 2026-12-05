// SPDX-License-Identifier: GPL-3.0-or-later
#include "CoverAccent.h"

#include <gtest/gtest.h>

#include <QtGui/QImage>

namespace opus::ui {
namespace {

TEST(CoverAccent, ExtractsVividAccentFromChromaticCoverAndRejectsGray) {
    QImage vivid(64, 64, QImage::Format_RGB32);
    vivid.fill(QColor(25, 28, 35));
    for (int y = 8; y < 56; ++y) {
        for (int x = 8; x < 56; ++x) {
            vivid.setPixelColor(x, y, QColor(42, 145, 240));
        }
    }
    const QColor accent = extractOklabAccent(vivid);
    ASSERT_TRUE(accent.isValid());
    // Extracted accent should preserve the dominant blue hue and remain bright enough for dark UI.
    EXPECT_GT(accent.blue(), accent.red());
    EXPECT_GT(accent.lightnessF(), 0.45);

    QImage gray(64, 64, QImage::Format_RGB32);
    gray.fill(QColor(128, 128, 128));
    EXPECT_FALSE(extractOklabAccent(gray).isValid());
}

TEST(CoverAccent, PastelCoverNotHijackedByTinyRedStamp) {
    QImage pastel(64, 64, QImage::Format_RGB32);
    pastel.fill(QColor(175, 210, 236)); // Soft pastel sky blue cover
    // Tiny 2% vivid red logo stamp in corner must not hijack the overall mood.
    for (int y = 0; y < 9; ++y) {
        for (int x = 0; x < 9; ++x) {
            pastel.setPixelColor(x, y, QColor(235, 30, 45));
        }
    }
    const QColor accent = extractOklabAccent(pastel);
    ASSERT_TRUE(accent.isValid());
    EXPECT_GT(accent.blue(), accent.red());
}

} // namespace
} // namespace opus::ui
