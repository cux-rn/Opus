// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick

/// Horizontal slider over 0..1 (DESIGN_SYSTEM §10: Slider, SeekBar, VolumeSlider).
/// A thin track that thickens on hover, with a knob that appears on hover, focus and drag.
/// `moved` fires while dragging and on arrow keys; `committed` when the drag ends (a seek bar
/// applies its value there, a volume slider on every `moved`).
Item {
    id: control

    property real value: 0
    property real stepSize: 0.05
    property string accessibleName
    property color trackColor: Theme.color.fillTrack
    property color fillColor: Theme.color.labelSecondary
    property color knobColor: Theme.color.labelPrimary
    property real restThickness: 4
    property real hoverThickness: 6
    readonly property bool hovered: area.containsMouse
    readonly property bool dragging: area.pressed
    /// What the slider shows: the pointer's value while dragging, `value` otherwise.
    readonly property real shownValue: dragging ? dragValue : value
    property real dragValue: 0

    signal moved(real value)
    signal committed(real value)

    implicitWidth: 120
    implicitHeight: 20
    activeFocusOnTab: enabled
    opacity: enabled ? 1 : 0.4

    Accessible.role: Accessible.Slider
    Accessible.name: control.accessibleName
    Keys.onLeftPressed: control.step(-control.stepSize)
    Keys.onRightPressed: control.step(control.stepSize)

    function step(delta: real) {
        const v = Math.max(0, Math.min(1, control.value + delta));
        control.moved(v);
        control.committed(v);
    }

    Spring {
        id: thickness
        spec: Motion.snappy
        target: control.hovered || control.dragging ? control.hoverThickness : control.restThickness
    }
    Spring {
        id: knob
        spec: Motion.snappy
        target: control.hovered || control.dragging || (control.activeFocus && InputModality.keyboard) ? 1 : 0
    }

    Rectangle {
        id: track
        anchors.verticalCenter: parent.verticalCenter
        width: parent.width
        height: thickness.value
        radius: height / 2
        color: control.trackColor

        Rectangle {
            width: Math.max(track.height, track.width * control.shownValue)
            height: track.height
            radius: track.radius
            color: control.fillColor
            visible: control.shownValue > 0
        }
    }

    Rectangle {
        width: 12
        height: 12
        radius: width / 2
        x: control.shownValue * control.width - width / 2
        anchors.verticalCenter: parent.verticalCenter
        color: control.knobColor
        scale: knob.value
        visible: knob.value > 0.01
    }

    MouseArea {
        id: area
        anchors.fill: parent
        hoverEnabled: true
        preventStealing: true
        cursorShape: Qt.PointingHandCursor

        function valueAt(x: real): real {
            return Math.max(0, Math.min(1, x / control.width));
        }

        onPressed: mouse => {
            control.forceActiveFocus(Qt.MouseFocusReason);
            control.dragValue = valueAt(mouse.x);
            control.moved(control.dragValue);
        }
        onPositionChanged: mouse => {
            if (pressed) {
                control.dragValue = valueAt(mouse.x);
                control.moved(control.dragValue);
            }
        }
        onReleased: control.committed(control.dragValue)
    }
}
