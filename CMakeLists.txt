# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.28)

project(Opus
    VERSION 0.1.0
    DESCRIPTION "A fast, beautiful, deeply configurable music player"
    HOMEPAGE_URL "https://github.com/cux-rn/Opus"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(OPUS_BUILD_TESTS "Build unit tests" ON)
option(OPUS_BUILD_DEVTOOLS "Build developer tools (opus-libscan, ...)" ON)
option(OPUS_ENABLE_ASAN "Build with AddressSanitizer" OFF)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(OpusWarnings)

find_package(Qt6 6.11 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickEffects ShaderTools LinguistTools)
qt_standard_project_setup(
    REQUIRES 6.11
    I18N_SOURCE_LANGUAGE en
    I18N_TRANSLATED_LANGUAGES zh_CN ja)

# QML modules are built into <build>/qml so that tooling (qmllint, qmlls) finds them by URI.
set(QT_QML_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/qml")

add_subdirectory(src/core)
add_subdirectory(src/audio)
add_subdirectory(src/sources)
add_subdirectory(src/library)
add_subdirectory(src/lyrics)
add_subdirectory(src/storyboard)
add_subdirectory(src/render)
add_subdirectory(qml/Opus/Design)
add_subdirectory(qml/Opus/App)
add_subdirectory(src/app)

if(OPUS_BUILD_DEVTOOLS)
    add_subdirectory(src/devtools)
endif()

if(OPUS_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
