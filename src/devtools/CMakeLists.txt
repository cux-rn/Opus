# SPDX-License-Identifier: GPL-3.0-or-later
# Developer tools. Not shipped.

add_executable(opus-libscan libscan/main.cpp)
target_link_libraries(opus-libscan PRIVATE opus::library opus::sources opus_warnings)

add_executable(opus-play play/main.cpp)
target_link_libraries(opus-play PRIVATE opus::audio opus_warnings)

# Renders resources/brand/opus-app-icon.svg into the .ico embedded in Opus.exe.
find_package(Qt6 6.11 REQUIRED COMPONENTS Svg)
add_executable(opus-icongen icongen/main.cpp)
target_link_libraries(opus-icongen PRIVATE Qt6::Gui Qt6::Svg opus_warnings)

# Technical spike B: speed-change methods side by side (CPU, latency, WAVs for listening).
include(OpusStretch)
add_executable(opus-stretch stretch/main.cpp)
target_link_libraries(opus-stretch PRIVATE opus::audio opus::rubberband opus::soxr opus::signalsmith opus_warnings)
