// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick

/// ListView with the design system's scrolling (WheelScroller, DESIGN_SYSTEM §7.5): spring-smoothed
/// wheel, direct touchpad, a thin draggable thumb. Mouse drag does not scroll the content.
ListView {
    id: list

    clip: true
    boundsBehavior: Flickable.StopAtBounds
    flickableDirection: Flickable.VerticalFlick
    interactive: false // the wheel and the thumb move it; no drag-to-scroll with a mouse
    keyNavigationEnabled: true // (it would follow `interactive` otherwise)
    reuseItems: true

    function stopWheelSpring(): void {
        wheelScroller.snapToCurrent();
    }

    WheelScroller {
        id: wheelScroller
        flickable: list
    }
}
