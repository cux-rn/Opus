// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Shapes

/// Cover art (DESIGN_SYSTEM §10 "Artwork"): loads asynchronously at exactly the pixel size it is
/// shown at and cross-fades in over a placeholder. Covers from "image://cover/" come with their
/// corners already rounded by the provider, so a long list of them costs the renderer nothing
/// beyond plain images. Set `crossfade: true` on hero covers (PlayerBar / NowPlayingView) to
/// smoothly cross-dissolve between tracks without flashing the placeholder.
Item {
    id: art

    property url source
    property real radius: Theme.radius.r6
    property string placeholderIcon: "songs"
    property bool crossfade: false
    /// Forces the dark obsidian Opus default cover on always-dark stages (e.g. Now Playing / Beat Orb / Vinyl).
    property bool forceDarkPlaceholder: false
    readonly property bool loaded: image.status === Image.Ready
    readonly property string resolvedUrl: {
        const url = art.source.toString();
        return url.startsWith("image://cover/")
            ? url + "/r" + Math.round(art.radius * Screen.devicePixelRatio)
            : url;
    }

    property string previousUrl: ""
    property string committedUrl: ""

    implicitWidth: 36
    implicitHeight: 36

    function applySource(): void {
        const next = art.resolvedUrl;
        if (next === image.source.toString())
            return;
        if (art.crossfade && art.committedUrl !== "" && next !== "") {
            art.previousUrl = art.committedUrl;
            crossfadeAnim.stop();
            image.source = next;
            if (image.status === Image.Ready) {
                image.opacity = 0;
                crossfadeAnim.restart();
            } else {
                image.opacity = 0;
            }
        } else {
            art.previousUrl = "";
            crossfadeAnim.stop();
            image.source = next;
            image.opacity = image.status === Image.Ready ? 1 : 0;
        }
    }

    Component.onCompleted: {
        image.source = art.resolvedUrl;
        if (image.status === Image.Ready) {
            art.committedUrl = art.resolvedUrl;
            image.opacity = 1;
        }
    }
    onResolvedUrlChanged: art.applySource()

    // Bespoke Opus Brand Default Cover when a track has no embedded/folder cover art
    // (or while artwork fails to load). Uses the official Opus dual-ring + pulse vector mark.
    Rectangle {
        id: brandPlaceholder
        readonly property bool darkLook: art.forceDarkPlaceholder || Theme.dark
        readonly property color fgColor: darkLook ? Theme.darkPalette.labelPrimary : Theme.lightPalette.labelPrimary
        readonly property color accentTone: darkLook ? Theme.darkPalette.accent : Theme.lightPalette.accent
        anchors.fill: parent
        radius: art.radius
        visible: !art.loaded && art.previousUrl === ""
        antialiasing: true
        gradient: Gradient {
            orientation: Gradient.Vertical
            GradientStop {
                position: 0.0
                color: Qt.tint(
                    brandPlaceholder.darkLook ? "#1f1e2a" : "#eef0f6",
                    Qt.rgba(brandPlaceholder.accentTone.r, brandPlaceholder.accentTone.g, brandPlaceholder.accentTone.b,
                        brandPlaceholder.darkLook ? 0.24 : 0.14))
            }
            GradientStop {
                position: 1.0
                color: brandPlaceholder.darkLook ? "#121218" : "#dde1ec"
            }
        }

        // Official Opus vector mark (two concentric acoustic rings + crisp heartbeat pulse line)
        Item {
            id: opusMarkBox
            readonly property real markSize: Math.max(18, Math.min(parent.width, parent.height) * (art.width >= 96 ? 0.48 : 0.56))
            readonly property real unit: markSize / 62.0
            anchors.centerIn: parent
            anchors.verticalCenterOffset: art.width >= 180 ? -Math.round(parent.height * 0.05) : 0
            width: 66 * unit
            height: markSize

            Shape {
                width: 66
                height: 62
                scale: opusMarkBox.unit
                transformOrigin: Item.TopLeft
                preferredRendererType: Shape.CurveRenderer

                ShapePath {
                    strokeWidth: Math.max(1.2, 1.4 * opusMarkBox.unit) / opusMarkBox.unit
                    strokeColor: Qt.rgba(brandPlaceholder.fgColor.r, brandPlaceholder.fgColor.g, brandPlaceholder.fgColor.b, 0.28)
                    fillColor: "transparent"
                    PathAngleArc { centerX: 33; centerY: 31; radiusX: 30; radiusY: 30; startAngle: 0; sweepAngle: 360 }
                }
                ShapePath {
                    strokeWidth: Math.max(1.3, 1.6 * opusMarkBox.unit) / opusMarkBox.unit
                    strokeColor: Qt.rgba(brandPlaceholder.accentTone.r, brandPlaceholder.accentTone.g, brandPlaceholder.accentTone.b, 0.78)
                    fillColor: "transparent"
                    PathAngleArc { centerX: 33; centerY: 31; radiusX: 23; radiusY: 23; startAngle: 0; sweepAngle: 360 }
                }
                ShapePath {
                    strokeWidth: Math.max(1.8, 2.5 * opusMarkBox.unit) / opusMarkBox.unit
                    strokeColor: brandPlaceholder.fgColor
                    fillColor: "transparent"
                    joinStyle: ShapePath.RoundJoin
                    capStyle: ShapePath.RoundCap
                    PathSvg { path: "M0 31 H16 L24 16 L34 48 L44 21 L52 31 H66" }
                }
            }
        }

        // Subtle "OPUS" studio wordmark on large hero default covers (Now Playing / Beat Orb / Vinyl)
        Label {
            visible: art.width >= 180
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: Math.round(parent.height * 0.12)
            text: "OPUS"
            textStyle: Theme.typography.captionStrong
            font.letterSpacing: 5.0
            color: Qt.rgba(brandPlaceholder.fgColor.r, brandPlaceholder.fgColor.g, brandPlaceholder.fgColor.b, 0.56)
        }
    }

    Image {
        id: prevImage
        anchors.fill: parent
        visible: art.crossfade && art.previousUrl !== ""
        source: visible ? art.previousUrl : ""
        asynchronous: false
        cache: true
        fillMode: Image.PreserveAspectCrop
        sourceSize.width: Math.ceil(art.width)
        sourceSize.height: Math.ceil(art.height)
    }

    Image {
        id: image
        anchors.fill: parent
        asynchronous: true
        cache: true
        fillMode: Image.PreserveAspectCrop
        // In logical pixels: Image asks the provider for sourceSize × devicePixelRatio itself.
        // The radius in the URL is in the requested image's pixels, so it is scaled above.
        sourceSize.width: Math.ceil(art.width)
        sourceSize.height: Math.ceil(art.height)
        opacity: 0

        onStatusChanged: {
            if (status === Image.Ready) {
                art.committedUrl = source.toString();
                if (Motion.reduceMotion) {
                    opacity = 1;
                    art.previousUrl = "";
                } else {
                    crossfadeAnim.restart();
                }
            } else if (status === Image.Null || status === Image.Error) {
                art.committedUrl = "";
                art.previousUrl = "";
                opacity = 0;
            }
        }
    }

    NumberAnimation {
        id: crossfadeAnim
        target: image
        property: "opacity"
        from: 0
        to: 1
        duration: art.crossfade ? Motion.durationMedium : Motion.durationShort
        easing.type: Easing.BezierSpline
        easing.bezierCurve: Motion.easeStandard
        onFinished: art.previousUrl = ""
    }
}
