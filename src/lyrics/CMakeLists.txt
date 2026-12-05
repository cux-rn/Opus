# SPDX-License-Identifier: GPL-3.0-or-later
# opus_lyrics: pure C++ lyrics data model and parsers (LRC, enhanced LRC, plain text). No Qt.

add_library(opus_lyrics STATIC
    include/opus/lyrics/Lyrics.h
    include/opus/lyrics/LrcParser.h
    include/opus/lyrics/LrcFormatter.h
    include/opus/lyrics/JapaneseRomaji.h
    LrcParser.cpp
    LrcFormatter.cpp
    JapaneseRomaji.cpp)
add_library(opus::lyrics ALIAS opus_lyrics)

target_include_directories(opus_lyrics PUBLIC include)
target_link_libraries(opus_lyrics PUBLIC opus::core PRIVATE opus_warnings)
if(WIN32)
    target_link_libraries(opus_lyrics PRIVATE ole32 oleaut32)
endif()
