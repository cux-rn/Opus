// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Shapes
import Opus.Design

/// The Opus mark: two rings and a pulse line (resources/brand/opus-mark.svg), redrawn with theme
/// colours so it reads in light and dark mode alike. Geometry is the SVG's, moved to a 66 × 62 box.
Item {
    id: mark

    /// Height in pixels; the width follows the mark's proportions.
    property real size: 24
    readonly property real unit: size / 62

    implicitWidth: 66 * unit
    implicitHeight: size

    Shape {
        width: 66
        height: 62
        scale: mark.unit
        transformOrigin: Item.TopLeft
        preferredRendererType: Shape.CurveRenderer

        // Strokes keep at least a device pixel (or a pixel and a half for the pulse), so the
        // hairline rings of the 180-unit original survive at sidebar size.
        ShapePath {
            strokeWidth: Math.max(1, 1 * mark.unit) / mark.unit
            strokeColor: Theme.color.labelTertiary
            fillColor: "transparent"
            PathAngleArc { centerX: 33; centerY: 31; radiusX: 30; radiusY: 30; startAngle: 0; sweepAngle: 360 }
        }
        ShapePath {
            strokeWidth: Math.max(1, 1 * mark.unit) / mark.unit
            strokeColor: Theme.color.labelSecondary
            fillColor: "transparent"
            PathAngleArc { centerX: 33; centerY: 31; radiusX: 23; radiusY: 23; startAngle: 0; sweepAngle: 360 }
        }
        ShapePath {
            strokeWidth: Math.max(1.5, 2 * mark.unit) / mark.unit
            strokeColor: Theme.color.labelPrimary
            fillColor: "transparent"
            joinStyle: ShapePath.RoundJoin
            capStyle: ShapePath.FlatCap
            PathSvg { path: "M0 31 H16 L24 16 L34 48 L44 21 L52 31 H66" }
        }
    }
}
