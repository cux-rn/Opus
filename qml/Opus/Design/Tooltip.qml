// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Window

/// Floating hover tooltip (DESIGN_SYSTEM §10).
/// Renders directly in the host Window's contentItem at top z-order so it is never clipped by
/// scroll containers, sidebars, or rounded floating bars, and flips automatically to stay inside
/// the window bounds. Instantiated lazily only while visible.
Item {
    id: root

    /// The control the tooltip anchors to.
    required property Item target
    /// Localized label to display. Empty text disables the tooltip.
    property string text: ""
    /// True while the pointer hovers the target.
    property bool hovered: false
    /// Suppresses and immediately dismisses the tooltip (e.g. while pressed).
    property bool suppressed: false
    /// Delay before appearing, matching macOS / desktop conventions.
    property int delayMs: 360
    /// Preferred placement relative to target: "auto" (top, flips bottom), "top", "bottom", or "right".
    property string preferredSide: "auto"

    property bool shown: false
    property bool bubbleActive: false

    width: 0
    height: 0

    function syncHoverState() {
        if (root.hovered && !root.suppressed && root.text.length > 0 && root.target.visible && root.target.enabled) {
            if (!root.shown)
                delayTimer.restart();
        } else {
            delayTimer.stop();
            if (root.shown)
                root.shown = false;
        }
    }

    Component.onCompleted: syncHoverState()
    onHoveredChanged: syncHoverState()
    onSuppressedChanged: syncHoverState()
    onTextChanged: {
        if (root.text.length === 0) {
            delayTimer.stop();
            root.shown = false;
        }
    }
    onShownChanged: {
        if (root.shown) {
            unloadTimer.stop();
            root.bubbleActive = true;
        } else if (Motion.reduceMotion) {
            unloadTimer.stop();
            root.bubbleActive = false;
        } else {
            unloadTimer.restart();
        }
    }

    Component.onDestruction: {
        delayTimer.stop();
        unloadTimer.stop();
        root.shown = false;
        root.bubbleActive = false;
    }

    Connections {
        target: root.target
        function onVisibleChanged() {
            if (!root.target.visible) {
                delayTimer.stop();
                root.shown = false;
            }
        }
        function onEnabledChanged() {
            if (!root.target.enabled) {
                delayTimer.stop();
                root.shown = false;
            }
        }
    }

    Timer {
        id: delayTimer
        interval: root.delayMs
        onTriggered: {
            if (root.hovered && !root.suppressed && root.text.length > 0 && root.target.visible && root.target.enabled)
                root.shown = true;
        }
    }

    Timer {
        id: unloadTimer
        interval: Motion.durationMicro + 24
        onTriggered: {
            if (!root.shown)
                root.bubbleActive = false;
        }
    }

    Loader {
        id: bubbleLoader
        active: root.bubbleActive && root.target.Window.contentItem !== null && root.text.length > 0
        sourceComponent: bubbleComponent
    }

    Component {
        id: bubbleComponent

        Item {
            id: bubble

            z: 9999
            width: Math.min(280, tipLabel.implicitWidth + 2 * Theme.spacing.s8 + 4)
            height: tipLabel.implicitHeight + 2 * Theme.spacing.s4 + 2

            property bool primed: false
            property string placedSide: "top"
            readonly property bool openState: root.shown && primed

            function reposition() {
                const host = root.target.Window.contentItem;
                if (!host || !root.target)
                    return;
                if (bubble.parent !== host)
                    bubble.parent = host;
                const margin = Theme.spacing.s8;
                const gap = Theme.spacing.s8;
                const origin = root.target.mapToItem(host, 0, 0);
                const tw = root.target.width;
                const th = root.target.height;
                const bw = bubble.width;
                const bh = bubble.height;

                let side = root.preferredSide === "auto" ? "top" : root.preferredSide;
                let tx = origin.x + (tw - bw) / 2;
                let ty = origin.y - bh - gap;

                if (side === "right") {
                    tx = origin.x + tw + gap;
                    ty = origin.y + (th - bh) / 2;
                    if (tx + bw + margin > host.width) {
                        side = "left";
                        tx = origin.x - bw - gap;
                    }
                } else if (side === "bottom") {
                    ty = origin.y + th + gap;
                    if (ty + bh + margin > host.height && origin.y - bh - gap >= margin) {
                        side = "top";
                        ty = origin.y - bh - gap;
                    }
                } else {
                    ty = origin.y - bh - gap;
                    if (ty < margin && origin.y + th + gap + bh + margin <= host.height) {
                        side = "bottom";
                        ty = origin.y + th + gap;
                    }
                }

                bubble.placedSide = side;
                bubble.x = Math.round(Math.max(margin, Math.min(host.width - bw - margin, tx)));
                bubble.y = Math.round(Math.max(margin, Math.min(host.height - bh - margin, ty)));
            }

            Component.onCompleted: {
                reposition();
                Qt.callLater(() => {
                    if (bubble)
                        bubble.primed = true;
                });
            }
            onWidthChanged: reposition()
            onHeightChanged: reposition()

            Connections {
                target: root
                function onTextChanged() { bubble.reposition(); }
                function onShownChanged() {
                    if (root.shown)
                        bubble.reposition();
                }
            }

            opacity: openState ? 1.0 : 0.0
            transform: Translate {
                x: (Motion.reduceMotion || bubble.openState) ? 0
                    : (bubble.placedSide === "right" ? -4 : bubble.placedSide === "left" ? 4 : 0)
                y: (Motion.reduceMotion || bubble.openState) ? 0
                    : (bubble.placedSide === "top" ? 4 : bubble.placedSide === "bottom" ? -4 : 0)

                Behavior on x {
                    enabled: !Motion.reduceMotion
                    NumberAnimation { duration: Motion.durationMicro; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
                }
                Behavior on y {
                    enabled: !Motion.reduceMotion
                    NumberAnimation { duration: Motion.durationMicro; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
                }
            }

            Behavior on opacity {
                enabled: !Motion.reduceMotion
                NumberAnimation { duration: Motion.durationMicro; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
            }

            // Subtle ambient drop-shadow halo for crisp separation over both light and dark surfaces.
            Rectangle {
                anchors.fill: parent
                anchors.margins: -1
                anchors.topMargin: 0
                anchors.bottomMargin: -2
                radius: Theme.radius.r8 + 1
                color: Qt.rgba(0, 0, 0, Theme.dark ? 0.42 : 0.12)
            }

            Rectangle {
                anchors.fill: parent
                radius: Theme.radius.r8
                color: Theme.color.surfaceRaised
                border.width: 1
                border.color: Theme.color.separator

                Label {
                    id: tipLabel
                    anchors.centerIn: parent
                    width: Math.min(implicitWidth, 280 - 2 * Theme.spacing.s8 - 4)
                    text: root.text
                    textStyle: Theme.typography.caption
                    color: Theme.color.labelPrimary
                    horizontalAlignment: Text.AlignHCenter
                }
            }
        }
    }
}
