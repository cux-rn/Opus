# SPDX-License-Identifier: GPL-3.0-or-later
# opus_library: turns charts and files into songs and versions (docs/LIBRARY_MODEL.md).
# Pure C++, no Qt.

find_package(unofficial-sqlite3 CONFIG REQUIRED)

add_library(opus_library STATIC
    include/opus/library/RateTokens.h
    include/opus/library/AutoMixPlanner.h
    include/opus/library/ChartSetAnalyzer.h
    include/opus/library/Catalog.h
    include/opus/library/HealthReportExporter.h
    include/opus/library/SearchText.h
    include/opus/library/SmartQuery.h
    include/opus/library/TapTempo.h
    include/opus/library/LibraryDatabase.h
    include/opus/library/M3uPlaylist.h
    include/opus/library/ThirdPartyImport.h
    include/opus/library/UserDatabase.h
    RateTokens.cpp
    AutoMixPlanner.cpp
    ChartSetAnalyzer.cpp
    Catalog.cpp
    HealthReportExporter.cpp
    SearchText.cpp
    SmartQuery.cpp
    TapTempo.cpp
    LibraryDatabase.cpp
    M3uPlaylist.cpp
    ThirdPartyImport.cpp
    UserDatabase.cpp)
add_library(opus::library ALIAS opus_library)

target_include_directories(opus_library PUBLIC include)
# opus::audio only for reading tags (ARCHITECTURE §2: library may probe through audio).
target_link_libraries(opus_library
    PUBLIC opus::core opus::sources
    PRIVATE opus::audio unofficial::sqlite3::sqlite3 opus_warnings)
