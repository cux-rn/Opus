# SPDX-License-Identifier: GPL-3.0-or-later
# opus::ffmpeg — the FFmpeg libraries Opus uses, as one imported target.
#
# Why not find_package(FFMPEG): Qt ships its own FindFFmpeg.cmake, and on Windows the module
# lookup is case-insensitive, so it can shadow vcpkg's finder and silently drop libraries such
# as swresample. Locating each library explicitly avoids depending on either.

if(TARGET opus::ffmpeg)
    return()
endif()

include(SelectLibraryConfigurations)

set(_opus_ffmpeg_components avfilter avformat avcodec swresample swscale avutil)

find_path(OPUS_FFMPEG_INCLUDE_DIR libavcodec/avcodec.h REQUIRED)

add_library(opus_ffmpeg INTERFACE)
add_library(opus::ffmpeg ALIAS opus_ffmpeg)
target_include_directories(opus_ffmpeg SYSTEM INTERFACE ${OPUS_FFMPEG_INCLUDE_DIR})

set(_opus_ffmpeg_prefix "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
foreach(component IN LISTS _opus_ffmpeg_components)
    find_library(OPUS_FFMPEG_${component}_LIBRARY_RELEASE NAMES ${component}
        PATHS "${_opus_ffmpeg_prefix}/lib" NO_DEFAULT_PATH)
    find_library(OPUS_FFMPEG_${component}_LIBRARY_DEBUG NAMES ${component}
        PATHS "${_opus_ffmpeg_prefix}/debug/lib" NO_DEFAULT_PATH)
    select_library_configurations(OPUS_FFMPEG_${component})
    if(NOT OPUS_FFMPEG_${component}_LIBRARY)
        message(FATAL_ERROR "FFmpeg library '${component}' not found under ${_opus_ffmpeg_prefix}")
    endif()
    target_link_libraries(opus_ffmpeg INTERFACE ${OPUS_FFMPEG_${component}_LIBRARY})
endforeach()
