// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick

/// Capsule switch (DESIGN_SYSTEM §10): thumb slides on the `snappy` spring.
Item {
    id: control

    property bool checked: false
    property string accessibleName
    readonly property bool hovered: area.containsMouse

    signal toggled(bool checked)

    implicitWidth: 44
    implicitHeight: 24
    activeFocusOnTab: enabled
    opacity: enabled ? 1 : 0.4

    Accessible.role: Accessible.CheckBox
    Accessible.name: control.accessibleName
    Accessible.checked: control.checked
    Accessible.onToggleAction: control.toggle()
    Keys.onSpacePressed: control.toggle()
    Keys.onReturnPressed: control.toggle()

    function toggle() {
        control.checked = !control.checked;
        control.toggled(control.checked);
    }

    Spring {
        id: slide
        spec: Motion.snappy
        target: control.checked ? 1 : 0
    }

    Rectangle {
        anchors.fill: parent
        radius: height / 2
        color: control.checked ? Theme.color.accentFill : Theme.color.fillTrack

        Behavior on color {
            ColorAnimation { duration: Motion.durationShort; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeStandard }
        }

        Rectangle {
            x: 2 + slide.value * (parent.width - width - 4)
            y: 2
            width: parent.height - 4
            height: width
            radius: width / 2
            color: Theme.color.onAccentFill
        }
    }

    FocusRing {
        control: control
        controlRadius: control.height / 2
    }

    MouseArea {
        id: area
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: control.toggle()
    }
}
