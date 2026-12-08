// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Effects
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
    function encodeRemoteUrl(url: string): string {
        return Qt.btoa(encodeURIComponent(url))
            .replace(/\+/g, "-")
            .replace(/\//g, "_")
            .replace(/=+$/, "");
    }

    readonly property bool isCircle: art.radius >= Math.min(art.layoutW, art.layoutH) * 0.49
    readonly property string radiusSuffix: art.isCircle ? "/rc" : ("/r" + Math.round(art.radius * art.dpr))

    readonly property string resolvedUrl: {
        const url = art.source.toString();
        if (url.startsWith("image://cover/"))
            return url + art.radiusSuffix;
        if (url.startsWith("http://") || url.startsWith("https://"))
            return "image://cover/u:" + art.encodeRemoteUrl(url) + art.radiusSuffix;
        return url;
    }
    readonly property bool isProviderUrl: art.resolvedUrl.startsWith("image://cover/")
    readonly property real dpr: Math.max(1.0, Screen.devicePixelRatio || 1.0)
    readonly property real layoutW: art.width > 1 ? art.width : art.implicitWidth
    readonly property real layoutH: art.height > 1 ? art.height : art.implicitHeight
    readonly property int physWidth: Math.max(1, Math.ceil(art.layoutW * art.dpr))
    readonly property int physHeight: Math.max(1, Math.ceil(art.layoutH * art.dpr))
    // QQuickAsyncImageProvider multiplies sourceSize by devicePixelRatio automatically;
    // passing physWidth to image://cover/ would double-scale by dpr*dpr and shrink rounded corners!
    readonly property int decodeWidth: art.isProviderUrl ? Math.max(1, Math.ceil(art.layoutW)) : art.physWidth
    readonly property int decodeHeight: art.isProviderUrl ? Math.max(1, Math.ceil(art.layoutH)) : art.physHeight

    property bool activeIsA: true
    property string committedUrl: ""
    property bool hasReadyBuffer: false
    property int retryCount: 0
    readonly property bool loaded: art.crossfade
        ? art.hasReadyBuffer
        : (imgA.status === Image.Ready && imgA.implicitWidth > 0 && imgA.implicitHeight > 0)
    // Covers from "image://cover/" arrive pre-rounded; remote HTTP/HTTPS or raw file URLs need
    // a GPU rounded/circular mask (e.g. Beat Orb circle, Now Playing rounded square, PlayerBar).
    // Pre-arm based on URL (not image opacity) so MultiEffect & FBO are ready BEFORE the image
    // finishes loading, avoiding invisible-FBO stalls on BeatOrb / NowPlayingView.
    readonly property bool needsClientMask: art.radius > 0.5 && art.resolvedUrl !== "" && !art.isProviderUrl
    readonly property bool maskReady: art.needsClientMask && clientMaskLoader.status === Loader.Ready

    implicitWidth: 36
    implicitHeight: 36

    function activeImg(): Image { return art.activeIsA ? imgA : imgB; }
    function standbyImg(): Image { return art.activeIsA ? imgB : imgA; }

    function applySource(): void {
        const next = art.resolvedUrl;
        if (!art.crossfade) {
            if (next === imgA.source.toString())
                return;
            crossfadeAnim.stop();
            simpleFadeAnim.stop();
            imgB.source = "";
            imgB.opacity = 0;
            imgA.opacity = 0;
            imgA.source = next;
            if (imgA.status === Image.Ready && imgA.implicitWidth > 0 && imgA.implicitHeight > 0) {
                art.committedUrl = next;
                art.hasReadyBuffer = true;
                imgA.opacity = 1;
            } else if (next === "") {
                art.committedUrl = "";
                art.hasReadyBuffer = false;
            }
            return;
        }

        const cur = activeImg();
        if (next === cur.source.toString() && cur.status === Image.Ready)
            return;
        if (next === "") {
            crossfadeAnim.stop();
            simpleFadeAnim.stop();
            imgA.source = "";
            imgB.source = "";
            imgA.opacity = 0;
            imgB.opacity = 0;
            art.committedUrl = "";
            art.hasReadyBuffer = false;
            return;
        }

        // True double-buffered ping-pong crossfade: keep the currently visible GPU texture intact
        // while the standby Image decodes the new cover, eliminating any 1-frame blank flicker.
        crossfadeAnim.stop();
        simpleFadeAnim.stop();
        crossfadeAnim.outgoing = null;
        if (art.hasReadyBuffer && cur.status === Image.Ready && cur.source.toString() === art.committedUrl) {
            cur.opacity = 1.0;
        } else {
            cur.opacity = 0.0;
        }
        const nextBuf = standbyImg();
        nextBuf.z = 2;
        cur.z = 1;
        nextBuf.opacity = 0;
        // Clear first if assigning a brand-new URL so a previously cached Image never flashes stale.
        if (nextBuf.source.toString() !== next) {
            nextBuf.source = next;
        }
        if (nextBuf.status === Image.Ready && nextBuf.source.toString() === next) {
            art.commitStandby();
        }
    }

    function commitStandby(): void {
        const prevBuf = activeImg();
        const nextBuf = standbyImg();
        art.activeIsA = !art.activeIsA;
        art.committedUrl = nextBuf.source.toString();
        art.hasReadyBuffer = true;
        nextBuf.z = 2;
        prevBuf.z = 1;
        crossfadeAnim.stop();
        simpleFadeAnim.stop();
        if (Motion.reduceMotion) {
            nextBuf.opacity = 1.0;
            prevBuf.opacity = 0.0;
            return;
        }
        if (prevBuf.opacity < 0.05) {
            prevBuf.opacity = 0.0;
            simpleFadeAnim.target = nextBuf;
            simpleFadeAnim.restart();
            return;
        }
        // Keep prevBuf at full opacity underneath while nextBuf fades 0 -> 1 on top so
        // Porter-Duff compositing produces an exact lerp(prev, next, t) with zero mid-fade dim.
        prevBuf.opacity = 1.0;
        crossfadeAnim.outgoing = prevBuf;
        crossfadeAnim.target = nextBuf;
        crossfadeAnim.restart();
    }

    function handleBufferStatus(buf: Image, isA: bool): void {
        if (!art.crossfade) {
            if (!isA)
                return;
            if (buf.source.toString() !== art.resolvedUrl) {
                buf.opacity = 0.0;
                return;
            }
            if (buf.status === Image.Ready && buf.implicitWidth > 0 && buf.implicitHeight > 0) {
                retryTimer.stop();
                art.committedUrl = buf.source.toString();
                art.hasReadyBuffer = true;
                if (Motion.reduceMotion) {
                    buf.opacity = 1.0;
                } else {
                    simpleFadeAnim.target = buf;
                    simpleFadeAnim.restart();
                }
            } else if (buf.status === Image.Null || buf.status === Image.Error
                       || (buf.status === Image.Ready && (buf.implicitWidth <= 0 || buf.implicitHeight <= 0))) {
                art.committedUrl = "";
                art.hasReadyBuffer = false;
                buf.opacity = 0.0;
                if (buf.status === Image.Error && art.retryCount < 1 && art.resolvedUrl.startsWith("image://cover/u:")) {
                    retryTimer.restart();
                }
            }
            return;
        }

        if (isA === art.activeIsA) {
            if (buf.source.toString() !== art.resolvedUrl) {
                if (buf.status === Image.Error || buf.status === Image.Null) {
                    buf.opacity = 0.0;
                }
                return;
            }
            if (buf.status === Image.Ready && buf.implicitWidth > 0 && buf.implicitHeight > 0) {
                retryTimer.stop();
                art.committedUrl = buf.source.toString();
                art.hasReadyBuffer = true;
                if (Motion.reduceMotion) {
                    buf.opacity = 1.0;
                } else {
                    simpleFadeAnim.target = buf;
                    simpleFadeAnim.restart();
                }
            } else if (buf.status === Image.Null || buf.status === Image.Error
                       || (buf.status === Image.Ready && (buf.implicitWidth <= 0 || buf.implicitHeight <= 0))) {
                art.committedUrl = "";
                art.hasReadyBuffer = false;
                buf.opacity = 0.0;
                if (buf.status === Image.Error && art.retryCount < 1 && art.resolvedUrl.startsWith("image://cover/u:")) {
                    retryTimer.restart();
                }
            }
        } else {
            if (buf.source.toString() !== art.resolvedUrl)
                return;
            if (buf.status === Image.Ready && buf.implicitWidth > 0 && buf.implicitHeight > 0) {
                retryTimer.stop();
                art.commitStandby();
            } else if (buf.status === Image.Error
                       || (buf.status === Image.Ready && (buf.implicitWidth <= 0 || buf.implicitHeight <= 0))) {
                crossfadeAnim.stop();
                simpleFadeAnim.stop();
                const cur = activeImg();
                cur.opacity = 0.0;
                buf.opacity = 0.0;
                art.committedUrl = "";
                art.hasReadyBuffer = false;
                if (buf.status === Image.Error && art.retryCount < 1 && art.resolvedUrl.startsWith("image://cover/u:")) {
                    retryTimer.restart();
                }
            }
        }
    }

    Component.onCompleted: {
        imgA.source = art.resolvedUrl;
        if (imgA.status === Image.Ready && imgA.implicitWidth > 0 && imgA.implicitHeight > 0) {
            art.committedUrl = art.resolvedUrl;
            art.hasReadyBuffer = true;
            imgA.opacity = 1;
        }
    }
    onResolvedUrlChanged: {
        retryTimer.stop();
        art.retryCount = 0;
        art.applySource();
    }

    Timer {
        id: retryTimer
        interval: 1400
        repeat: false
        onTriggered: {
            if (art.retryCount >= 1 || !art.resolvedUrl.startsWith("image://cover/u:"))
                return;
            art.retryCount += 1;
            const target = art.crossfade ? art.standbyImg() : imgA;
            const url = art.resolvedUrl;
            target.source = "";
            target.source = url;
        }
    }

    // Bespoke Opus Brand Default Cover when a track has no embedded/folder cover art
    // (or while artwork fails to load). Uses the official Opus dual-ring + pulse vector mark.
    Rectangle {
        id: brandPlaceholder
        readonly property bool darkLook: art.forceDarkPlaceholder || Theme.dark
        readonly property color fgColor: darkLook ? Theme.darkPalette.labelPrimary : Theme.lightPalette.labelPrimary
        readonly property color accentTone: darkLook ? Theme.darkPalette.accent : Theme.lightPalette.accent
        anchors.fill: parent
        radius: art.radius
        visible: !art.loaded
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

    Item {
        id: artImages
        anchors.fill: parent
        visible: !art.maskReady
        layer.enabled: art.maskReady
        layer.smooth: true
        layer.mipmap: true
        layer.textureSize: art.maskReady ? Qt.size(art.physWidth, art.physHeight) : Qt.size(0, 0)

        Image {
            id: imgA
            anchors.fill: parent
            asynchronous: true
            cache: true
            smooth: true
            mipmap: !art.isProviderUrl
            fillMode: Image.PreserveAspectCrop
            // image://cover/ multiplies sourceSize by devicePixelRatio inside QQuickImageProvider;
            // remote HTTP/HTTPS covers decode at exact sourceSize pixels, so scale to full HiDPI.
            sourceSize.width: art.decodeWidth
            sourceSize.height: art.decodeHeight
            opacity: 0
            onStatusChanged: art.handleBufferStatus(imgA, true)
        }

        Image {
            id: imgB
            anchors.fill: parent
            visible: art.crossfade
            asynchronous: true
            cache: true
            smooth: true
            mipmap: !art.isProviderUrl
            fillMode: Image.PreserveAspectCrop
            sourceSize.width: art.decodeWidth
            sourceSize.height: art.decodeHeight
            opacity: 0
            onStatusChanged: art.handleBufferStatus(imgB, false)
        }
    }

    // Lazy GPU rounded/circular mask instantiated ONLY for remote/non-provider URLs so local
    // 10,000-row lists incur zero MultiEffect / FBO overhead.
    Loader {
        id: clientMaskLoader
        anchors.fill: parent
        active: art.needsClientMask
        visible: active

        sourceComponent: Item {
            anchors.fill: parent

            Item {
                id: roundMask
                anchors.fill: parent
                visible: false
                layer.enabled: true
                layer.smooth: true
                layer.textureSize: Qt.size(art.physWidth, art.physHeight)

                Rectangle {
                    anchors.fill: parent
                    radius: art.radius
                    antialiasing: true
                }
            }

            MultiEffect {
                anchors.fill: parent
                source: artImages
                autoPaddingEnabled: false
                maskEnabled: true
                maskSource: roundMask
                maskThresholdMin: 0.5
                maskSpreadAtMin: 1.0
            }
        }
    }

    NumberAnimation {
        id: simpleFadeAnim
        target: imgA
        property: "opacity"
        from: 0
        to: 1
        duration: art.crossfade ? Motion.durationMedium : Motion.durationShort
        easing.type: Easing.BezierSpline
        easing.bezierCurve: Motion.easeStandard
    }

    NumberAnimation {
        id: crossfadeAnim
        property Image outgoing: null
        target: imgB
        property: "opacity"
        from: 0.0
        to: 1.0
        duration: 340
        easing.type: Easing.BezierSpline
        easing.bezierCurve: Motion.easeStandard
        onFinished: {
            if (outgoing)
                outgoing.opacity = 0.0;
        }
    }
}
