// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Shapes

/// A glyph from Icons, rendered as resolution-independent curves (DESIGN_SYSTEM §6).
Item {
    id: icon

    property string name: "missing"
    property real size: 20
    property color color: Theme.color.labelPrimary
    readonly property var glyph: Icons.glyph(name)

    implicitWidth: size
    implicitHeight: size

    Shape {
        width: 24
        height: 24
        scale: icon.size / 24
        transformOrigin: Item.TopLeft
        preferredRendererType: Shape.CurveRenderer

        ShapePath {
            strokeWidth: icon.glyph.filled ? -1 : 1.7
            strokeColor: icon.glyph.filled ? "transparent" : icon.color
            fillColor: icon.glyph.filled ? icon.color : "transparent"
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin

            PathSvg { path: icon.glyph.d }
        }
    }
}
