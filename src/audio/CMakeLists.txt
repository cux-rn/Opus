# SPDX-License-Identifier: GPL-3.0-or-later
# opus_audio: the audio engine (ARCHITECTURE §4). Pure C++, no Qt.

include(OpusFFmpeg)
include(OpusStretch)
find_package(nlohmann_json CONFIG REQUIRED)

add_library(opus_audio STATIC
    include/opus/audio/AbxSession.h
    include/opus/audio/AudioClipExporter.h
    include/opus/audio/AudioHash.h
    include/opus/audio/AudioMetrics.h
    include/opus/audio/AudioOutput.h
    include/opus/audio/BeatGridEstimator.h
    include/opus/audio/ContainerPluginApi.h
    include/opus/audio/ContainerPluginRegistry.h
    include/opus/audio/Convolver.h
    include/opus/audio/Crossfeed.h
    include/opus/audio/Decoder.h
    include/opus/audio/Dither.h
    include/opus/audio/DsdModulator.h
    include/opus/audio/DynamicCompressor.h
    include/opus/audio/HdcdProcessor.h
    include/opus/audio/HeadphoneDatabase.h
    include/opus/audio/HitsoundSynth.h
    include/opus/audio/Limiter.h
    include/opus/audio/LoudnessAnalyzer.h
    include/opus/audio/ParametricEq.h
    include/opus/audio/PlaybackClock.h
    include/opus/audio/Player.h
    include/opus/audio/PlayOrder.h
    include/opus/audio/Resampler.h
    include/opus/audio/SampleConvert.h
    include/opus/audio/SilenceTrimmer.h
    include/opus/audio/SpectrumAnalyzer.h
    include/opus/audio/Tags.h
    include/opus/audio/TagWriter.h
    include/opus/audio/TestSignalGenerator.h
    include/opus/audio/TimeStretcher.h
    include/opus/audio/TubeWarmth.h
    include/opus/audio/WaveformExtractor.h
    FfmpegUtil.h
    AudioClipExporter.cpp
    ContainerPluginRegistry.cpp
    FfmpegDecoder.cpp
    FfmpegTags.cpp
    TagWriter.cpp
    PlaybackClock.cpp
    Player.cpp
    PlayOrder.cpp
    analysis/AbxSession.cpp
    analysis/AudioHash.cpp
    analysis/AudioMetrics.cpp
    analysis/BeatGridEstimator.cpp
    analysis/LoudnessAnalyzer.cpp
    analysis/TestSignalGenerator.cpp
    analysis/WaveformExtractor.cpp
    dsp/Convolver.cpp
    dsp/Crossfeed.cpp
    dsp/Dither.cpp
    dsp/DsdModulator.cpp
    dsp/DynamicCompressor.cpp
    dsp/HdcdProcessor.cpp
    dsp/HeadphoneDatabase.cpp
    dsp/HitsoundSynth.cpp
    dsp/Limiter.cpp
    dsp/ParametricEq.cpp
    dsp/Resampler.cpp
    dsp/SilenceTrimmer.cpp
    dsp/SpectrumAnalyzer.cpp
    dsp/TimeStretcher.cpp
    dsp/TubeWarmth.cpp)
add_library(opus::audio ALIAS opus_audio)

if(WIN32)
    target_sources(opus_audio PRIVATE output/win/WasapiOutput.cpp)
    target_link_libraries(opus_audio PRIVATE ole32 avrt)
endif()

target_include_directories(opus_audio PUBLIC include)
target_link_libraries(opus_audio
    PUBLIC opus::core
    PRIVATE opus::ffmpeg opus::soxr opus::rubberband opus::signalsmith nlohmann_json::nlohmann_json opus_warnings)
