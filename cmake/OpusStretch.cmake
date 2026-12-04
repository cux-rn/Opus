# SPDX-License-Identifier: GPL-3.0-or-later
# Speed / pitch libraries as imported targets (technical spike B, ARCHITECTURE §9):
#   opus::rubberband   Rubber Band Library (GPL-2.0-or-later)
#   opus::soxr         libsoxr (LGPL-2.1-or-later)
#   opus::signalsmith  Signalsmith Stretch + Signalsmith DSP (MIT, header-only)
# vcpkg ships rubberband and soxr with pkg-config files only, so locate them like opus::ffmpeg.

include(SelectLibraryConfigurations)

set(_opus_vcpkg_prefix "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")

function(opus_import_vcpkg_library name library header)
    string(TOUPPER "${name}" upper)
    find_path(OPUS_${upper}_INCLUDE_DIR "${header}" PATHS "${_opus_vcpkg_prefix}/include" NO_DEFAULT_PATH REQUIRED)
    add_library(opus_${name} INTERFACE)
    add_library(opus::${name} ALIAS opus_${name})
    target_include_directories(opus_${name} SYSTEM INTERFACE "${OPUS_${upper}_INCLUDE_DIR}")
    if(library)
        find_library(OPUS_${upper}_LIBRARY_RELEASE NAMES ${library} PATHS "${_opus_vcpkg_prefix}/lib" NO_DEFAULT_PATH)
        find_library(OPUS_${upper}_LIBRARY_DEBUG NAMES ${library} PATHS "${_opus_vcpkg_prefix}/debug/lib" NO_DEFAULT_PATH)
        select_library_configurations(OPUS_${upper})
        if(NOT OPUS_${upper}_LIBRARY)
            message(FATAL_ERROR "library '${library}' not found under ${_opus_vcpkg_prefix}")
        endif()
        target_link_libraries(opus_${name} INTERFACE ${OPUS_${upper}_LIBRARY})
    endif()
endfunction()

if(NOT TARGET opus::rubberband)
    opus_import_vcpkg_library(rubberband rubberband rubberband/RubberBandStretcher.h)
    opus_import_vcpkg_library(soxr soxr soxr.h)
    opus_import_vcpkg_library(signalsmith "" signalsmith-stretch/signalsmith-stretch.h)
endif()
