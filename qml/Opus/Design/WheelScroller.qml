// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick

/// The scrolling feel of DESIGN_SYSTEM §7.5 for any Flickable (list or grid): each wheel notch
/// moves a target by 120 px and the view follows it on the `interactive` spring, so continuous
/// scrolling keeps its speed; touchpads (pixel deltas) follow the finger directly. Adds a thin
/// scroll thumb that shows while scrolling or hovered, and can be dragged.
///
/// Put it inside the view: `ListView { id: list; WheelScroller { flickable: list } }`.
Item {
    id: scroller

    required property Flickable flickable
    readonly property real minContentY: flickable.originY
    readonly property real maxContentY: Math.max(minContentY, minContentY + flickable.contentHeight - flickable.height)

    // On the view itself, not its content item, so it stays put while the content moves.
    parent: flickable
    anchors.fill: parent
    z: 1

    function clamp(y: real): real {
        return Math.max(scroller.minContentY, Math.min(scroller.maxContentY, y));
    }

    function snapToCurrent(): void {
        spring.snap(scroller.flickable.contentY);
    }

    Spring {
        id: spring
        spec: Motion.interactive
        onValueChanged: if (running) scroller.flickable.contentY = scroller.clamp(value)
    }

    WheelHandler {
        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
        onWheel: event => {
            const view = scroller.flickable;
            if (event.pixelDelta.y !== 0) {
                spring.snap(view.contentY);
                view.contentY = scroller.clamp(view.contentY - event.pixelDelta.y);
                return;
            }
            const from = spring.running ? spring.target : view.contentY;
            if (!spring.running)
                spring.snap(view.contentY);
            spring.target = scroller.clamp(from - event.angleDelta.y);
            thumb.reveal();
        }
    }

    Connections {
        target: scroller.flickable
        function onContentYChanged() {
            if (scroller.flickable.moving || spring.running)
                thumb.reveal();
        }
    }

    Rectangle {
        id: thumb

        readonly property Flickable view: scroller.flickable
        readonly property real span: view.contentHeight > 0 ? view.height / view.contentHeight : 1
        property bool shown: false

        function reveal() {
            shown = true;
            hideTimer.restart();
        }

        anchors.right: parent.right
        anchors.rightMargin: Theme.spacing.s2
        width: thumbArea.containsMouse || thumbArea.pressed ? 8 : 5
        radius: width / 2

        Behavior on width {
            NumberAnimation {
                duration: Motion.reduceMotion ? 0 : Motion.durationMicro
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Motion.easeStandard
            }
        }
        height: Math.max(32, view.height * span)
        y: view.contentHeight > view.height
           ? (view.contentY - view.originY) / (view.contentHeight - view.height) * (view.height - height)
           : 0
        visible: span < 1
        color: Theme.color.labelTertiary
        opacity: shown || thumbArea.containsMouse || thumbArea.pressed ? 1 : 0

        Behavior on opacity {
            NumberAnimation {
                duration: Motion.reduceMotion ? 0 : Motion.durationShort
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Motion.easeStandard
            }
        }

        Timer {
            id: hideTimer
            interval: Motion.durationLong * 2 // stays a moment after scrolling stops
            onTriggered: thumb.shown = false
        }

        MouseArea {
            id: thumbArea
            anchors.fill: parent
            anchors.margins: -Theme.spacing.s4
            hoverEnabled: true
            property real grab: 0
            onPressed: mouse => grab = mouse.y
            onPositionChanged: mouse => {
                if (!pressed)
                    return;
                const view = thumb.view;
                const travel = view.height - thumb.height;
                const y = Math.max(0, Math.min(travel, thumb.y + mouse.y - grab));
                spring.snap(view.contentY);
                view.contentY = view.originY + (travel > 0 ? y / travel : 0) * (view.contentHeight - view.height);
            }
        }
    }
}
