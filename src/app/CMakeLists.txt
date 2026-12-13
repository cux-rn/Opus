# SPDX-License-Identifier: GPL-3.0-or-later
# The Opus executable: process entry, platform integration and service wiring.

qt_add_executable(Opus WIN32
    main.cpp
    StartupProbe.h
    StartupProbe.cpp
    WindowChromeBinder.h
    WindowChromeBinder.cpp
    MediaControlsBinder.h
    MediaControlsBinder.cpp
    GlobalHotkeyBinder.h
    GlobalHotkeyBinder.cpp
    TrayBinder.h
    TrayBinder.cpp
    Diagnostics.h
    Diagnostics.cpp
    platform/ProcessTime.h
    platform/WindowChrome.h
    platform/MediaControls.h
    platform/SystemTray.h
    platform/CrashDumps.h)

if(WIN32)
    target_sources(Opus PRIVATE
        platform/win/ProcessTime.cpp
        platform/win/WindowChrome.cpp
        platform/win/MediaControls.cpp
        platform/win/SystemTray.cpp
        platform/win/CrashDumps.cpp
        ${CMAKE_SOURCE_DIR}/resources/brand/opus.rc)
    # windowsapp: C++/WinRT activation (SMTC); shlwapi/shcore: memory streams for the cover; shell32: tray icon;
    # dbghelp: crash minidumps.
    target_link_libraries(Opus PRIVATE dwmapi windowsapp shlwapi shcore shell32 dbghelp)
endif()

target_compile_definitions(Opus PRIVATE OPUS_VERSION="${PROJECT_VERSION}")
target_link_libraries(Opus PRIVATE
    opus_warnings
    opus::core
    opus_ui
    opus_uiplugin
    opus_design
    opus_designplugin
    Qt6::Network
    Qt6::Quick)

qt_add_resources(Opus "fonts"
    PREFIX "/fonts"
    BASE "${CMAKE_SOURCE_DIR}/resources/fonts"
    FILES
        ${CMAKE_SOURCE_DIR}/resources/fonts/Inter-Regular.ttf
        ${CMAKE_SOURCE_DIR}/resources/fonts/Inter-Medium.ttf
        ${CMAKE_SOURCE_DIR}/resources/fonts/Inter-SemiBold.ttf
        ${CMAKE_SOURCE_DIR}/resources/fonts/Inter-Bold.ttf)

qt_add_translations(Opus
    TS_FILE_BASE opus
    TS_FILE_DIR ${CMAKE_SOURCE_DIR}/i18n
    RESOURCE_PREFIX /i18n
    SOURCE_TARGETS Opus opus_ui opus_design
    LUPDATE_OPTIONS -no-obsolete -locations none)
