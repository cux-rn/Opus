// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick

/// A capsule of mutually exclusive options; the thumb slides with the smooth spring.
Item {
    id: control

    property list<string> options
    property int currentIndex: 0
    property int segmentWidth: 88

    signal activated(int index)

    implicitWidth: options.length * segmentWidth + 4
    implicitHeight: 32
    activeFocusOnTab: true

    Accessible.role: Accessible.PageTabList
    Keys.onLeftPressed: control.select(Math.max(0, control.currentIndex - 1))
    Keys.onRightPressed: control.select(Math.min(control.options.length - 1, control.currentIndex + 1))

    function select(index: int) {
        if (index === control.currentIndex)
            return;
        control.currentIndex = index;
        control.activated(index);
    }

    Rectangle {
        anchors.fill: parent
        radius: height / 2
        color: Theme.color.surfaceSunken
    }

    Spring {
        id: slide
        spec: Motion.smooth
        target: control.currentIndex * control.segmentWidth
    }

    Rectangle {
        x: 2 + slide.value
        y: 2
        width: control.segmentWidth
        height: control.height - 4
        radius: height / 2
        color: Theme.color.segmentThumb
    }

    Repeater {
        model: control.options

        delegate: Item {
            id: segment
            required property int index
            required property string modelData
            readonly property bool selected: index === control.currentIndex

            x: 2 + index * control.segmentWidth
            y: 2
            width: control.segmentWidth
            height: control.height - 4

            Accessible.role: Accessible.PageTab
            Accessible.name: segment.modelData
            Accessible.selected: segment.selected

            Label {
                anchors.centerIn: parent
                content: true
                text: segment.modelData
                textStyle: segment.selected ? Theme.typography.calloutStrong : Theme.typography.callout
                color: segment.selected ? Theme.color.labelPrimary : Theme.color.labelSecondary
            }

            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: control.select(segment.index)
            }
        }
    }

    FocusRing {
        control: control
        controlRadius: control.height / 2
    }
}
