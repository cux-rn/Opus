// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick

/// Parameters of one frosted material (DESIGN_SYSTEM §5.1).
QtObject {
    property real blur: 40
    /// Extra saturation applied to the blurred backdrop, as MultiEffect's -1..1 range.
    property real saturation: 0.35
    property color tint
}
