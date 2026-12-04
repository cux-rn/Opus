// SPDX-License-Identifier: GPL-3.0-or-later
pragma Singleton
import QtQuick

/// Motion tokens (DESIGN_SYSTEM §7). Movement and scale use springs; opacity, color and blur use
/// the eased durations. Keep the spring values in sync with src/core/include/opus/core/Spring.h.
QtObject {
    /// True when the user asked for reduced motion. Springs then jump and transitions become fades.
    property bool reduceMotion: false

    readonly property SpringSpec snappy: SpringSpec { response: 0.30; dampingRatio: 0.86 }
    readonly property SpringSpec smooth: SpringSpec { response: 0.45; dampingRatio: 1.00 }
    readonly property SpringSpec bouncy: SpringSpec { response: 0.50; dampingRatio: 0.72 }
    readonly property SpringSpec gentle: SpringSpec { response: 0.70; dampingRatio: 0.92 }
    readonly property SpringSpec lyric: SpringSpec { response: 0.62; dampingRatio: 0.82 }
    readonly property SpringSpec interactive: SpringSpec { response: 0.18; dampingRatio: 0.86 }

    readonly property int durationMicro: 100
    readonly property int durationShort: 160
    readonly property int durationMedium: 240
    readonly property int durationLong: 400
    readonly property int durationColor: 600

    /// Easing.BezierSpline control points: cubic-bezier(0.2, 0, 0, 1) and cubic-bezier(0.4, 0, 1, 1).
    readonly property list<real> easeStandard: [0.2, 0.0, 0.0, 1.0, 1.0, 1.0]
    readonly property list<real> easeExit: [0.4, 0.0, 1.0, 1.0, 1.0, 1.0]
}
