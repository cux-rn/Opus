// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick

/// The way to animate movement and scale: `Spring { spec: Motion.snappy; target: ... }` and bind
/// a property to `value`. Honors Motion.reduceMotion.
SpringValue {
    property SpringSpec spec: Motion.smooth

    response: spec.response
    dampingRatio: spec.dampingRatio
    animated: !Motion.reduceMotion
}
