# SPDX-License-Identifier: GPL-3.0-or-later
find_package(GTest CONFIG REQUIRED)
include(GoogleTest)

add_executable(opus_core_tests
    unit/core/SpringTest.cpp
    unit/core/SpscRingBufferTest.cpp)
target_link_libraries(opus_core_tests PRIVATE opus::core GTest::gtest_main opus_warnings)
gtest_discover_tests(opus_core_tests DISCOVERY_MODE PRE_TEST)

add_executable(opus_sources_tests
    unit/sources/ChartNotesParserTest.cpp
    unit/sources/CueSheetParserTest.cpp
    unit/sources/OsuFileParserTest.cpp
    unit/sources/OsuHitsoundParserTest.cpp
    unit/sources/OsuCollectionParserTest.cpp
    unit/sources/OsuDbParserTest.cpp
    unit/sources/OsuLazerScannerTest.cpp
    unit/sources/MalodyChartParserTest.cpp
    unit/sources/StepManiaParserTest.cpp
    unit/sources/QuaverChartParserTest.cpp
    unit/sources/TaikoChartParserTest.cpp
    unit/sources/GeometryDashMetadataTest.cpp
    unit/sources/SongsFolderScannerTest.cpp)
target_link_libraries(opus_sources_tests PRIVATE opus::sources GTest::gtest_main opus_warnings)
gtest_discover_tests(opus_sources_tests DISCOVERY_MODE PRE_TEST)

add_executable(opus_library_tests
    unit/library/RateTokensTest.cpp
    unit/library/AutoMixPlannerTest.cpp
    unit/library/ChartSetAnalyzerTest.cpp
    unit/library/CatalogTest.cpp
    unit/library/HealthReportExporterTest.cpp
    unit/library/SearchTextTest.cpp
    unit/library/SmartQueryTest.cpp
    unit/library/TapTempoTest.cpp
    unit/library/LibraryDatabaseTest.cpp
    unit/library/M3uPlaylistTest.cpp
    unit/library/ThirdPartyImportTest.cpp)
target_link_libraries(opus_library_tests PRIVATE opus::library GTest::gtest_main opus_warnings)
gtest_discover_tests(opus_library_tests DISCOVERY_MODE PRE_TEST)

add_executable(opus_lyrics_tests
    unit/lyrics/LrcParserTest.cpp)
target_link_libraries(opus_lyrics_tests PRIVATE opus::lyrics GTest::gtest_main opus_warnings)
gtest_discover_tests(opus_lyrics_tests DISCOVERY_MODE PRE_TEST)

add_executable(opus_storyboard_tests
    unit/storyboard/StoryboardTest.cpp)
target_link_libraries(opus_storyboard_tests PRIVATE opus::storyboard GTest::gtest_main opus_warnings)
gtest_discover_tests(opus_storyboard_tests DISCOVERY_MODE PRE_TEST)

add_executable(opus_render_tests
    unit/render/VideoDecoderTest.cpp)
target_link_libraries(opus_render_tests PRIVATE opus::render GTest::gtest_main opus_warnings)
gtest_discover_tests(opus_render_tests DISCOVERY_MODE PRE_TEST)

add_library(opus_test_xor_container MODULE
    unit/audio/TestXorContainerPlugin.cpp)
target_include_directories(opus_test_xor_container PRIVATE ${CMAKE_SOURCE_DIR}/src/audio/include)
target_link_libraries(opus_test_xor_container PRIVATE opus_warnings)

add_executable(opus_audio_tests
    unit/audio/ToneWav.h
    unit/audio/AbxSessionTest.cpp
    unit/audio/AudioClipExporterTest.cpp
    unit/audio/AudioHashTest.cpp
    unit/audio/BeatGridEstimatorTest.cpp
    unit/audio/ContainerPluginTest.cpp
    unit/audio/DecoderTest.cpp
    unit/audio/DsdModulatorTest.cpp
    unit/audio/HdcdProcessorTest.cpp
    unit/audio/HeadphoneDatabaseTest.cpp
    unit/audio/HitsoundSynthTest.cpp
    unit/audio/LimiterTest.cpp
    unit/audio/LoudnessAnalyzerTest.cpp
    unit/audio/ParametricEqTest.cpp
    unit/audio/PlaybackClockTest.cpp
    unit/audio/PlayerTest.cpp
    unit/audio/TagWriterTest.cpp
    unit/audio/TestSignalGeneratorTest.cpp
    unit/audio/PlayOrderTest.cpp
    unit/audio/SampleConvertTest.cpp
    unit/audio/SpectrumAndCrossfeedTest.cpp)
target_compile_definitions(opus_audio_tests PRIVATE
    OPUS_TEST_XOR_PLUGIN_PATH="$<TARGET_FILE:opus_test_xor_container>")
add_dependencies(opus_audio_tests opus_test_xor_container)
target_link_libraries(opus_audio_tests PRIVATE opus::audio opus::ffmpeg GTest::gtest_main opus_warnings)
gtest_discover_tests(opus_audio_tests DISCOVERY_MODE PRE_TEST)

add_executable(opus_design_tests
    unit/design/SpringValueTest.cpp)
target_link_libraries(opus_design_tests PRIVATE opus_design GTest::gtest_main opus_warnings)
gtest_discover_tests(opus_design_tests DISCOVERY_MODE PRE_TEST
    PROPERTIES ENVIRONMENT "PATH=$<TARGET_FILE_DIR:Qt6::Core>;$ENV{PATH}")

add_executable(opus_ui_tests
    unit/app/AppSettingsTest.cpp
    unit/app/CoverAccentTest.cpp
    unit/app/CoverImageProviderTest.cpp
    unit/app/DlnaCastControllerTest.cpp
    unit/app/ListenBrainzScrobblerTest.cpp
    unit/app/MusicBrainzClientTest.cpp
    unit/app/NetworkLibraryClientTest.cpp
    unit/app/OnlineEnrichmentClientTest.cpp
    unit/app/OverlayServerTest.cpp
    unit/app/PluginCatalogTest.cpp
    unit/app/PluginManagerTest.cpp
    unit/app/PodcastClientTest.cpp
    unit/app/RadioStreamTest.cpp
    unit/app/UpdateCheckerTest.cpp
    unit/app/UserLibraryTest.cpp)
target_link_libraries(opus_ui_tests PRIVATE opus_ui opus::audio opus::lyrics GTest::gtest_main opus_warnings)
gtest_discover_tests(opus_ui_tests DISCOVERY_MODE PRE_TEST
    PROPERTIES ENVIRONMENT "PATH=$<TARGET_FILE_DIR:Qt6::Core>;$ENV{PATH}")
