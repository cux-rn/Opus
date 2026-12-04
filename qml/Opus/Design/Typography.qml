// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick

/// The type scale (DESIGN_SYSTEM §3.2). Use at most four of these on one screen.
QtObject {
    readonly property TypeStyle display: TypeStyle { size: 44; lineHeight: 52; weight: Font.Bold; letterSpacing: -1.0 }
    readonly property TypeStyle largeTitle: TypeStyle { size: 30; lineHeight: 36; weight: Font.Bold; letterSpacing: -0.6 }
    readonly property TypeStyle title1: TypeStyle { size: 22; lineHeight: 28; weight: Font.Bold; letterSpacing: -0.3 }
    readonly property TypeStyle title2: TypeStyle { size: 17; lineHeight: 22; weight: Font.DemiBold; letterSpacing: -0.1 }
    readonly property TypeStyle headline: TypeStyle { size: 14; lineHeight: 20; weight: Font.DemiBold }
    readonly property TypeStyle body: TypeStyle { size: 14; lineHeight: 20; weight: Font.Normal }
    readonly property TypeStyle callout: TypeStyle { size: 13; lineHeight: 18; weight: Font.Normal }
    readonly property TypeStyle calloutStrong: TypeStyle { size: 13; lineHeight: 18; weight: Font.DemiBold }
    readonly property TypeStyle caption: TypeStyle { size: 12; lineHeight: 16; weight: Font.Medium }
    readonly property TypeStyle captionStrong: TypeStyle { size: 12; lineHeight: 16; weight: Font.DemiBold }
    readonly property TypeStyle micro: TypeStyle { size: 10; lineHeight: 12; weight: Font.DemiBold; letterSpacing: 0.4 }
}
