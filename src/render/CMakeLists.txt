# SPDX-License-Identifier: GPL-3.0-or-later
# opus_render: video & visual decoding/rendering support (ARCHITECTURE §4).

include(OpusFFmpeg)

add_library(opus_render STATIC
    include/opus/render/VideoDecoder.h
    VideoDecoder.cpp)
add_library(opus::render ALIAS opus_render)

target_include_directories(opus_render PUBLIC include)
target_link_libraries(opus_render
    PUBLIC opus::core
    PRIVATE opus::ffmpeg opus_warnings)
