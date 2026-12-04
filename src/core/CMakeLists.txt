# SPDX-License-Identifier: GPL-3.0-or-later
# opus_core: infrastructure shared by every module. Pure C++, no Qt.

find_package(tl-expected CONFIG REQUIRED)

add_library(opus_core STATIC
    include/opus/core/Result.h
    include/opus/core/Spring.h
    Spring.cpp)
add_library(opus::core ALIAS opus_core)

target_include_directories(opus_core PUBLIC include)
target_link_libraries(opus_core
    PUBLIC tl::expected
    PRIVATE opus_warnings)
