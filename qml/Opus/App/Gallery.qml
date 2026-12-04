// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import Opus.Design

/// Design-system gallery (DESIGN_SYSTEM §13): every token and component, in both appearances.
/// It is also the place to check translations and motion by eye. Toggle with Ctrl+Shift+G.
Item {
    id: gallery

    property real bottomInset: 0

    readonly property list<string> colorTokens: ["bgWindow", "surfaceSidebar", "surfaceContent", "surfaceRaised",
        "surfaceSunken", "labelPrimary", "labelSecondary", "labelTertiary", "labelQuaternary", "fillHover",
        "fillPressed", "fillSelected", "fillTrack", "accent", "accentFill", "success", "warning", "danger"]
    readonly property list<string> typeTokens: ["display", "largeTitle", "title1", "title2", "headline", "body",
        "callout", "calloutStrong", "caption", "captionStrong", "micro"]
    readonly property list<string> springTokens: ["snappy", "smooth", "bouncy", "gentle", "lyric", "interactive"]

    Flickable {
        id: flick
        anchors.fill: parent
        contentWidth: width
        contentHeight: content.implicitHeight + gallery.bottomInset + Theme.spacing.s48
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        Column {
            id: content
            x: Theme.spacing.s32
            y: Theme.spacing.s32
            width: flick.width - 2 * Theme.spacing.s32
            spacing: Theme.spacing.s32

            Column {
                spacing: Theme.spacing.s4

                Label {
                    text: qsTr("Design Gallery")
                    textStyle: Theme.typography.largeTitle
                }
                Label {
                    text: qsTr("Every token and component in every state. Press Ctrl+Shift+G to come back here.")
                    textStyle: Theme.typography.callout
                    color: Theme.color.labelSecondary
                }
            }

            Row {
                spacing: Theme.spacing.s32

                Column {
                    spacing: Theme.spacing.s8

                    Label {
                        text: qsTr("Appearance")
                        textStyle: Theme.typography.captionStrong
                        color: Theme.color.labelSecondary
                    }
                    SegmentedControl {
                        options: [qsTr("System"), qsTr("Light"), qsTr("Dark")]
                        currentIndex: ["system", "light", "dark"].indexOf(AppSettings.theme)
                        onActivated: index => AppSettings.theme = ["system", "light", "dark"][index]
                    }
                }

                Column {
                    spacing: Theme.spacing.s8

                    Label {
                        text: qsTr("Language")
                        textStyle: Theme.typography.captionStrong
                        color: Theme.color.labelSecondary
                    }
                    SegmentedControl {
                        segmentWidth: 96
                        options: LanguageManager.languageNames
                        currentIndex: LanguageManager.languageCodes.indexOf(LanguageManager.language)
                        onActivated: index => LanguageManager.language = LanguageManager.languageCodes[index]
                    }
                }
            }

            // Colors
            Column {
                width: parent.width
                spacing: Theme.spacing.s12

                Label {
                    text: qsTr("Colors")
                    textStyle: Theme.typography.title2
                }
                Grid {
                    columns: Math.max(1, Math.floor(parent.width / 220))
                    columnSpacing: Theme.spacing.s16
                    rowSpacing: Theme.spacing.s12

                    Repeater {
                        model: gallery.colorTokens

                        delegate: Row {
                            id: swatch
                            required property string modelData
                            width: 204
                            spacing: Theme.spacing.s12

                            Rectangle {
                                width: 36
                                height: 36
                                radius: Theme.radius.r8
                                color: Theme.color[swatch.modelData]
                                border.width: 1
                                border.color: Theme.color.separator
                            }
                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                width: 156
                                text: swatch.modelData
                                textStyle: Theme.typography.caption
                            }
                        }
                    }
                }
            }

            // Typography
            Column {
                width: parent.width
                spacing: Theme.spacing.s8

                Label {
                    text: qsTr("Type scale")
                    textStyle: Theme.typography.title2
                }
                Repeater {
                    model: gallery.typeTokens

                    delegate: Row {
                        id: typeRow
                        required property string modelData
                        spacing: Theme.spacing.s16

                        Label {
                            anchors.verticalCenter: parent.verticalCenter
                            width: 120
                            text: typeRow.modelData
                            textStyle: Theme.typography.caption
                            color: Theme.color.labelSecondary
                        }
                        Label {
                            anchors.verticalCenter: parent.verticalCenter
                            width: content.width - 136
                            // A fixed specimen, deliberately not translated. It has kana, so the
                            // Japanese face sets the whole line (Fonts.familyFor).
                            content: true
                            text: "Afterglow Overture · 余晖序曲 · 夕映えの序曲"
                            textStyle: Theme.typography[typeRow.modelData]
                        }
                    }
                }
            }

            // Buttons
            Column {
                spacing: Theme.spacing.s12

                Label {
                    text: qsTr("Buttons")
                    textStyle: Theme.typography.title2
                }
                Row {
                    spacing: Theme.spacing.s12

                    Button {
                        variant: "primary"
                        iconName: "play"
                        text: qsTr("Play")
                    }
                    Button {
                        variant: "secondary"
                        iconName: "shuffle"
                        text: qsTr("Shuffle")
                    }
                    Button {
                        variant: "plain"
                        text: qsTr("Show All")
                    }
                    Button {
                        variant: "primary"
                        text: qsTr("Disabled")
                        enabled: false
                    }
                    IconButton {
                        iconName: "heart"
                        accessibleName: qsTr("Love")
                    }
                    IconButton {
                        iconName: "heart"
                        accessibleName: qsTr("Loved")
                        highlighted: true
                    }
                    IconButton {
                        iconName: "eq"
                        accessibleName: qsTr("Equalizer")
                    }
                    IconButton {
                        iconName: "signal"
                        accessibleName: qsTr("Signal Path")
                    }
                    IconButton {
                        iconName: "queue"
                        accessibleName: qsTr("Up Next")
                    }
                    LoveButton {
                        anchors.verticalCenter: parent.verticalCenter
                        property bool sampleLoved: true
                        loved: sampleLoved
                        onToggled: sampleLoved = !sampleLoved
                    }
                    Toggle {
                        anchors.verticalCenter: parent.verticalCenter
                        checked: true
                        accessibleName: qsTr("Toggle")
                    }
                }
                Label {
                    text: qsTr("Hover any icon button to inspect its Tooltip label.")
                    textStyle: Theme.typography.caption
                    color: Theme.color.labelSecondary
                }
            }

            // Sliders, artwork, song rows and the brand mark
            Column {
                width: parent.width
                spacing: Theme.spacing.s12

                Label {
                    text: qsTr("Lists and media")
                    textStyle: Theme.typography.title2
                }
                Row {
                    spacing: Theme.spacing.s24

                    Slider {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 160
                        value: 0.6
                        accessibleName: qsTr("Volume")
                        onMoved: v => value = v
                    }
                    Slider {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 160
                        value: 0.3
                        restThickness: 3
                        hoverThickness: 5
                        fillColor: Theme.color.accent
                        accessibleName: qsTr("Seek")
                    }
                    Artwork {
                        width: 44
                        height: 44
                        radius: Theme.radius.r8
                    }
                    BrandMark {
                        anchors.verticalCenter: parent.verticalCenter
                        size: 32
                    }
                }
                Row {
                    spacing: Theme.spacing.s24

                    GridTile {
                        width: 140
                        title: qsTr("Album")
                        subtitle: qsTr("Artist")
                    }
                    GridTile {
                        width: 140
                        round: true
                        title: qsTr("Artist")
                        subtitle: qsTr("%n songs", "", 12)
                    }
                }
                TrackRow {
                    width: Math.min(parent.width, 720)
                    title: "夜に駆ける"
                    artist: "YOASOBI"
                    detail: "osu! · Mapper"
                    duration: 261
                    versions: 2
                }
                TrackRow {
                    width: Math.min(parent.width, 720)
                    title: qsTr("Selected song")
                    artist: qsTr("Artist")
                    detail: qsTr("Album")
                    duration: 185
                    selected: true
                }
                TrackRow {
                    width: Math.min(parent.width, 720)
                    title: qsTr("Playing now")
                    artist: qsTr("Artist")
                    detail: qsTr("Album")
                    current: true
                }
            }

            // Icons
            Column {
                width: parent.width
                spacing: Theme.spacing.s12

                Label {
                    text: qsTr("Icons")
                    textStyle: Theme.typography.title2
                }
                Flow {
                    width: parent.width
                    spacing: Theme.spacing.s16

                    Repeater {
                        model: Icons.names

                        delegate: Column {
                            id: iconCell
                            required property string modelData
                            width: 84
                            spacing: Theme.spacing.s4

                            Icon {
                                anchors.horizontalCenter: parent.horizontalCenter
                                name: iconCell.modelData
                                size: 24
                            }
                            Label {
                                width: parent.width
                                horizontalAlignment: Text.AlignHCenter
                                text: iconCell.modelData
                                textStyle: Theme.typography.caption
                                color: Theme.color.labelSecondary
                            }
                        }
                    }
                }
            }

            // Springs
            Column {
                id: springSection
                width: parent.width
                spacing: Theme.spacing.s12

                signal replay()

                Row {
                    spacing: Theme.spacing.s16

                    Label {
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Springs")
                        textStyle: Theme.typography.title2
                    }
                    Button {
                        anchors.verticalCenter: parent.verticalCenter
                        variant: "secondary"
                        iconName: "repeat"
                        text: qsTr("Replay")
                        onClicked: springSection.replay()
                    }
                }

                Repeater {
                    model: gallery.springTokens

                    delegate: Row {
                        id: springRow
                        required property string modelData
                        readonly property SpringSpec spec: Motion[modelData]
                        spacing: Theme.spacing.s16

                        Spring {
                            id: spring
                            spec: springRow.spec
                            target: 1
                        }

                        Connections {
                            target: springSection
                            function onReplay() {
                                spring.snap(0);
                                spring.target = 1;
                            }
                        }

                        Column {
                            width: 200
                            anchors.verticalCenter: parent.verticalCenter

                            Label {
                                text: springRow.modelData
                                textStyle: Theme.typography.calloutStrong
                            }
                            Label {
                                text: qsTr("response %1 s · damping %2").arg(springRow.spec.response.toFixed(2)).arg(springRow.spec.dampingRatio.toFixed(2))
                                textStyle: Theme.typography.caption
                                tabularNumbers: true
                                color: Theme.color.labelSecondary
                            }
                        }

                        Item {
                            anchors.verticalCenter: parent.verticalCenter
                            width: 320
                            height: 20

                            Rectangle {
                                anchors.verticalCenter: parent.verticalCenter
                                width: parent.width
                                height: 2
                                radius: 1
                                color: Theme.color.fillTrack
                            }
                            Rectangle {
                                anchors.verticalCenter: parent.verticalCenter
                                x: spring.value * (parent.width - width)
                                width: 16
                                height: 16
                                radius: 8
                                color: Theme.color.accentFill
                            }
                        }
                    }
                }
            }

            // Materials
            Column {
                width: parent.width
                spacing: Theme.spacing.s12

                Label {
                    text: qsTr("Materials")
                    textStyle: Theme.typography.title2
                }

                Item {
                    width: Math.min(parent.width, 720)
                    height: 200

                    Item {
                        id: specimenBackdrop
                        anchors.fill: parent

                        Rectangle {
                            anchors.fill: parent
                            radius: Theme.radius.r16
                            color: "#1E1B4B"
                        }
                        Rectangle { x: 20; y: -10; width: 220; height: 220; radius: 110; color: "#F97362" }
                        Rectangle { x: 260; y: 40; width: 200; height: 200; radius: 100; color: "#7C5CFF" }
                        Rectangle { x: 470; y: -40; width: 220; height: 180; radius: 90; color: "#F5B841" }
                    }

                    Row {
                        anchors.centerIn: parent
                        spacing: Theme.spacing.s16

                        Repeater {
                            model: ["thin", "regular", "thick", "chrome"]

                            delegate: Item {
                                id: materialCell
                                required property string modelData
                                width: 150
                                height: 120

                                Material {
                                    anchors.fill: parent
                                    backdrop: specimenBackdrop
                                    spec: Theme.material[materialCell.modelData]
                                    radius: Theme.radius.r16
                                }
                                Label {
                                    anchors.left: parent.left
                                    anchors.bottom: parent.bottom
                                    anchors.margins: Theme.spacing.s12
                                    text: materialCell.modelData
                                    textStyle: Theme.typography.calloutStrong
                                }
                            }
                        }
                    }
                }
            }

            // Fluid background & Lyrics view specimen (DESIGN_SYSTEM §9.3 / §9.4 / §13)
            Column {
                id: lyricsSection
                property int sampleLine: 1
                width: parent.width
                spacing: Theme.spacing.s12

                Row {
                    spacing: Theme.spacing.s16

                    Label {
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Lyrics and fluid background")
                        textStyle: Theme.typography.title2
                    }
                    Button {
                        anchors.verticalCenter: parent.verticalCenter
                        variant: "secondary"
                        text: qsTr("Next line")
                        onClicked: lyricsSection.sampleLine = (lyricsSection.sampleLine + 1) % sampleLyrics.count
                    }
                }

                Item {
                    width: Math.min(parent.width, 720)
                    height: 300
                    clip: true

                    FluidBackground {
                        anchors.fill: parent
                        active: gallery.visible
                    }

                    ListModel {
                        id: sampleLyrics
                        ListElement { text: "Afterglow over the quiet street"; translation: "晚霞漫过安静的街角"; textFont: ""; translationFont: ""; startSeconds: 0; endSeconds: 4; isInterlude: false }
                        ListElement { text: "夕映えの序曲が鳴り響く"; translation: "余晖的序曲悄然响起"; textFont: ""; translationFont: ""; startSeconds: 4; endSeconds: 8; isInterlude: false }
                        ListElement { text: "Hold the rhythm in the fading light"; translation: "在渐暗的光里留住这段旋律"; textFont: ""; translationFont: ""; startSeconds: 8; endSeconds: 12; isInterlude: false }
                        ListElement { text: "Every note finds its way back home"; translation: "每个音符终会回到原点"; textFont: ""; translationFont: ""; startSeconds: 12; endSeconds: 16; isInterlude: false }
                    }

                    LyricsView {
                        anchors.fill: parent
                        model: sampleLyrics
                        activeIndex: lyricsSection.sampleLine
                        position: lyricsSection.sampleLine * 4 + 1
                        synced: true
                        active: gallery.visible
                        onSeekRequested: seconds => lyricsSection.sampleLine = Math.round(seconds / 4)
                    }
                }
            }
        }
    }
}
