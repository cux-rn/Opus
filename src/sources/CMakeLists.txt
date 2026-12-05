# SPDX-License-Identifier: GPL-3.0-or-later
# opus_sources: adapters that turn library folders (osu!, Malody, plain folders) into records.
# Pure C++, no Qt. Read-only by design: nothing here may write to a source folder.

find_package(nlohmann_json CONFIG REQUIRED)

add_library(opus_sources STATIC
    include/opus/sources/Chart.h
    include/opus/sources/ChartNotesParser.h
    include/opus/sources/CueSheetParser.h
    include/opus/sources/OsuFileParser.h
    include/opus/sources/OsuHitsoundParser.h
    include/opus/sources/OsuCollectionParser.h
    include/opus/sources/OsuDbParser.h
    include/opus/sources/OsuLazerScanner.h
    include/opus/sources/MalodyChartParser.h
    include/opus/sources/StepManiaParser.h
    include/opus/sources/QuaverChartParser.h
    include/opus/sources/TaikoChartParser.h
    include/opus/sources/GeometryDashMetadata.h
    include/opus/sources/SongsFolderScanner.h
    include/opus/sources/Text.h
    Text.cpp
    ChartNotesParser.cpp
    CueSheetParser.cpp
    GeometryDashMetadata.cpp
    OsuFileParser.cpp
    OsuHitsoundParser.cpp
    OsuCollectionParser.cpp
    OsuDbParser.cpp
    OsuLazerScanner.cpp
    MalodyChartParser.cpp
    StepManiaParser.cpp
    QuaverChartParser.cpp
    TaikoChartParser.cpp
    SongsFolderScanner.cpp)
add_library(opus::sources ALIAS opus_sources)

target_include_directories(opus_sources PUBLIC include)
target_link_libraries(opus_sources
    PUBLIC opus::core
    PRIVATE nlohmann_json::nlohmann_json opus_warnings)
