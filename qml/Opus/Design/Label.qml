// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick

/// Text set in one of the design system's type styles (DESIGN_SYSTEM §3.2).
Text {
    id: label

    property TypeStyle textStyle: Theme.typography.body
    /// Tabular figures for times and counts, so digits do not shift while they change.
    property bool tabularNumbers: false
    /// True for content in any script (titles, artists, native language names): the face is
    /// chosen from the string itself instead of the interface language.
    property bool content: false
    /// A face chosen in advance, e.g. by a C++ model for list rows (DESIGN_SYSTEM §3.1: large lists
    /// do not call familyFor per row in QML). Overrides `content`.
    property string family: ""

    color: Theme.color.labelPrimary
    font.family: family !== "" ? family : content ? Fonts.familyFor(text) : Theme.fontFamily
    font.pixelSize: textStyle.size
    font.weight: textStyle.weight
    font.letterSpacing: textStyle.letterSpacing
    font.features: tabularNumbers ? { "tnum": 1 } : {}
    lineHeight: textStyle.lineHeight
    lineHeightMode: Text.FixedHeight
    textFormat: Text.PlainText
    elide: Text.ElideRight
}
