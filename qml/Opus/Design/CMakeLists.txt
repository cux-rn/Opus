# SPDX-License-Identifier: GPL-3.0-or-later
# Opus.Design: the design system. Tokens, motion and every visual building block.
# Pages may only use what this module exposes (DESIGN_SYSTEM §0).

qt_add_library(opus_design STATIC)

set_source_files_properties(Theme.qml Motion.qml Icons.qml
    PROPERTIES QT_QML_SINGLETON_TYPE TRUE)

qt_add_qml_module(opus_design
    URI Opus.Design
    VERSION 1.0
    QML_FILES
        Theme.qml
        ColorPalette.qml
        TypeStyle.qml
        Typography.qml
        Spacing.qml
        Radii.qml
        MaterialSpec.qml
        Materials.qml
        Motion.qml
        SpringSpec.qml
        Spring.qml
        Icons.qml
        Icon.qml
        Label.qml
        FocusRing.qml
        Tooltip.qml
        Button.qml
        IconButton.qml
        LoveButton.qml
        Toggle.qml
        SegmentedControl.qml
        SearchField.qml
        SidebarItem.qml
        Material.qml
        MaterialBlur.qml
        Slider.qml
        Artwork.qml
        TrackRow.qml
        OpusListView.qml
        WheelScroller.qml
        GridTile.qml
        FluidBackground.qml
        LyricsView.qml
    SOURCES
        SpringValue.h
        SpringValue.cpp
        InputModality.h
        InputModality.cpp
        Fonts.h
        Fonts.cpp)

target_include_directories(opus_design PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(opus_design
    PUBLIC opus::core Qt6::Quick
    PRIVATE opus_warnings)
