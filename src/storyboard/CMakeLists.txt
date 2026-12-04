# SPDX-License-Identifier: GPL-3.0-or-later
# opus_storyboard: pure C++ osu! storyboard (.osu / .osb) parser & evaluator (ARCHITECTURE §4).
# No Qt dependency (see docs/ARCHITECTURE.md).

add_library(opus_storyboard STATIC
    include/opus/storyboard/Storyboard.h
    include/opus/storyboard/StoryboardParser.h
    include/opus/storyboard/StoryboardEvaluator.h
    StoryboardParser.cpp
    StoryboardEvaluator.cpp)
add_library(opus::storyboard ALIAS opus_storyboard)

target_include_directories(opus_storyboard PUBLIC include)
target_link_libraries(opus_storyboard
    PUBLIC opus::core
    PRIVATE opus_warnings)
