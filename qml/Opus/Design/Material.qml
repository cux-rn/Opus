// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick

/// Frosted glass (DESIGN_SYSTEM §5.1): blurs what `backdrop` draws under this item, then tints it.
/// `backdrop` must be a sibling layer, never an ancestor, or the capture would include itself.
/// At most three live materials on one screen.
Item {
    id: material

    required property Item backdrop
    property MaterialSpec spec: Theme.material.regular
    property real radius: Theme.radius.r16
    property rect captureRect: Qt.rect(0, 0, 0, 0)
    // Defer offscreen FBO + MultiEffect shader compilation until right after Frame 1 so cold
    // startup skips blur pipeline creation while the backdrop is still an empty flat surface.
    property bool blurReady: false
    readonly property bool liveBlur: !Motion.reduceMotion && material.blurReady

    Timer {
        interval: 16
        running: !Motion.reduceMotion && !material.blurReady
        onTriggered: material.blurReady = true
    }

    function updateCaptureRect() {
        const origin = material.mapToItem(material.backdrop, 0, 0);
        material.captureRect = Qt.rect(origin.x, origin.y, material.width, material.height);
    }

    onXChanged: updateCaptureRect()
    onYChanged: updateCaptureRect()
    onWidthChanged: updateCaptureRect()
    onHeightChanged: updateCaptureRect()
    onBackdropChanged: updateCaptureRect()
    Component.onCompleted: updateCaptureRect()

    Connections {
        target: material.backdrop
        function onWidthChanged() { material.updateCaptureRect(); }
        function onHeightChanged() { material.updateCaptureRect(); }
    }

    Loader {
        id: blurLoader
        anchors.fill: parent
        active: material.liveBlur
        source: "MaterialBlur.qml"

        Binding { target: blurLoader.item; property: "backdrop"; value: material.backdrop; when: blurLoader.item !== null }
        Binding { target: blurLoader.item; property: "captureRect"; value: material.captureRect; when: blurLoader.item !== null }
        Binding { target: blurLoader.item; property: "radius"; value: material.radius; when: blurLoader.item !== null }
        Binding { target: blurLoader.item; property: "blurMax"; value: Math.round(material.spec.blur); when: blurLoader.item !== null }
        Binding { target: blurLoader.item; property: "saturation"; value: material.spec.saturation; when: blurLoader.item !== null }
    }

    Rectangle {
        anchors.fill: parent
        radius: material.radius
        color: material.liveBlur ? material.spec.tint : Theme.color.surfaceRaised
        border.width: 1
        border.color: Theme.color.glassEdge
    }

    // Specular highlight along the top edge.
    Rectangle {
        x: material.radius
        y: 1
        width: material.width - 2 * material.radius
        height: 1
        color: Theme.color.glassHighlight
    }
}
