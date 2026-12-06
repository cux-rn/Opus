// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/audio/AudioOutput.h"
#include "opus/audio/Convolver.h"
#include "opus/audio/Crossfeed.h"
#include "opus/audio/Decoder.h"
#include "opus/audio/Dither.h"
#include "opus/audio/DsdModulator.h"
#include "opus/audio/HdcdProcessor.h"
#include "opus/audio/HitsoundSynth.h"
#include "opus/audio/Limiter.h"
#include "opus/audio/ParametricEq.h"
#include "opus/audio/PlaybackClock.h"
#include "opus/audio/Resampler.h"
#include "opus/audio/SilenceTrimmer.h"
#include "opus/audio/TimeStretcher.h"
#include "opus/core/Result.h"
#include "opus/core/SpscRingBuffer.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <thread>
#include <vector>

namespace opus::audio {

struct PlayerOptions {
    ShareMode mode = ShareMode::Shared;
    std::string deviceId; ///< Empty = system default output device.
    /// Optional simultaneous secondary output device ID (e.g. headphones + speakers).
    /// Empty disables dual output with zero overhead on the primary path.
    std::string secondaryDeviceId;
    /// Independent relative volume for the secondary output in [0.0, 1.0].
    double secondaryVolume = 1.0;
    /// Acoustic/Bluetooth delay compensation on the secondary output in [-50, +300] ms (0 = auto-aligned).
    int secondaryDelayMs = 0;
    int bufferMilliseconds = 40;
    /// Output sample rate target: 0 = native (bit-perfect bypass), -2 = 2x integer oversampling,
    /// or an explicit rate in Hz (e.g. 48000, 88200, 96000, 192000).
    int targetSampleRate = 0;
    /// Real-time PCM -> 1-bit DSD DoP modulation (requires Exclusive mode + DoP DAC).
    DsdRate dsdOutputMode = DsdRate::Off;
    /// Automatic 20-bit HDCD detection & decoding on eligible 16-bit 44.1/48 kHz lossless streams.
    /// Standard non-HDCD 16-bit CDs stay bit-for-bit untouched.
    bool hdcdDecode = true;
    /// Optional HTTP proxy (`http://host:port`) forwarded to FFmpeg for live radio streams.
    std::string httpProxyUrl;
    /// Optional custom HTTP headers (`Referer`, `Cookie`, `Authorization`, `User-Agent`, etc.)
    /// forwarded to FFmpeg for protected multi-platform audio streams.
    std::vector<std::pair<std::string, std::string>> streamHeaders;
    /// Hint whether the upcoming HTTP(S) stream is an infinite live radio stream (enables ICY metadata).
    bool streamLiveHint = false;
};

/// Playback pipeline (ARCHITECTURE §4.1): decoder → processing thread → lock-free ring →
/// real-time output.
///
/// - Queued tracks with the same format continue in the same stream, sample for sample, so
///   albums play without gaps.
/// - Every change of volume, pause, stop and seek is a 10 ms ramp, so nothing ever clicks.
/// - Positions come from the device clock through a device-frame → source-frame map that the
///   real-time thread keeps exact across track changes, seeks and underruns (§4.2).
///
/// [thread: ui] for the public API (one thread; the tests' main thread counts as the UI).
class Player final : public RenderSource {
public:
    explicit Player(std::unique_ptr<AudioOutput> output, PlayerOptions options = {});
    ~Player() override;
    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;

    /// Opens the first track and the output stream in its format. Clears the queue.
    [[nodiscard]] Result<void> open(const std::filesystem::path& path);
    /// Appends a track. One in a different format ends playback for now (reopening the device
    /// mid-queue is a later step).
    void enqueue(const std::filesystem::path& path);
    /// Tracks the processing thread has started on (or passed): they can no longer be replaced.
    [[nodiscard]] int claimedTracks() const;
    /// Replaces every track from index `keep` on with `paths` (shuffle or repeat changed while
    /// playing). Fails, changing nothing, if the processing thread has meanwhile claimed track
    /// `keep` or later: ask claimedTracks() again and retry.
    [[nodiscard]] bool replaceUpcoming(int keep, const std::vector<std::filesystem::path>& paths);

    /// Starts, or resumes exactly where pause() faded out.
    [[nodiscard]] Result<void> play();
    /// Fades out, stops the device and remembers the position. Safe when not playing.
    void pause();
    /// pause(), then rewinds to the start of the queue.
    void stop();

    /// Jumps within the track being heard: the old audio fades out, is dropped, and the new
    /// position fades in, sample-accurate. Works while paused as well.
    void seek(double seconds);
    /// Jumps to a queued track (0 = the one passed to open()).
    void seekTrack(int track, double seconds = 0.0);

    /// Playback speed (0.25-4.00, 2-decimal fine tuning). Exactly 1 leaves the signal untouched
    /// (bit-perfect path); anything else runs it through either the soxr resampler (Nightcore) or
    /// the pitch-preserving time-stretcher, followed by the true-peak limiter (ARCHITECTURE §4.5).
    /// Changes within the active chain glide smoothly; entering/leaving 1 or switching mode/engine
    /// re-plumbs the chain with the same 10 ms fade as a seek.
    void setSpeed(double speed);
    [[nodiscard]] double speed() const { return m_speed.load(std::memory_order_relaxed); }
    /// Independent pitch shift in semitones [-12, +12]. 0 leaves the signal untouched; non-zero
    /// routes through TimeStretcher (even at 1.00x speed) so pitch shifts without changing tempo.
    void setPitchSemitones(double semitones);
    [[nodiscard]] double pitchSemitones() const { return m_pitchSemitones.load(std::memory_order_relaxed); }
    void setSpeedMode(SpeedMode mode);
    [[nodiscard]] SpeedMode speedMode() const { return m_speedMode.load(std::memory_order_relaxed); }
    void setStretchAlgorithm(StretchAlgorithm algorithm);
    [[nodiscard]] StretchAlgorithm stretchAlgorithm() const {
        return m_stretchAlgorithm.load(std::memory_order_relaxed);
    }

    /// 64-bit parametric EQ. Inactive or flat EQ leaves the bit-perfect path untouched; enabling
    /// active bands routes audio through ParametricEq and the true-peak Limiter. Live tweaks
    /// update coefficients seamlessly without seeking.
    void setEqualizer(const EqSettings& settings);
    [[nodiscard]] bool equalizerActive() const { return m_eqRequestedActive.load(std::memory_order_relaxed); }

    /// ReplayGain loudness adjustment in dB (-24..+24). 0 dB leaves bit-perfect path untouched;
    /// non-zero gain applies 64-bit linear scaling before speed/EQ and engages the Limiter.
    void setReplayGainDb(double gainDb);
    [[nodiscard]] double replayGainDb() const { return m_replayGainDb.load(std::memory_order_relaxed); }

    /// Brick-wall 8x true-peak limiter ceiling in dBTP [-6.0, -0.05] (default -1.0 dBTP).
    void setLimiterCeilingDb(double ceilingDb) noexcept {
        m_limiterCeilingDb.store(std::clamp(ceilingDb, -6.0, -0.05), std::memory_order_relaxed);
    }
    [[nodiscard]] double limiterCeilingDb() const noexcept {
        return m_limiterCeilingDb.load(std::memory_order_relaxed);
    }

    /// 64-bit headphone crossfeed (bs2b) and stereo channel balance. Off + 0 balance leaves the
    /// bit-perfect path untouched; active settings engage Crossfeed + Limiter with seamless updates.
    void setSpatial(const SpatialSettings& settings);
    [[nodiscard]] bool spatialActive() const {
        return m_spatialRequestedActive.load(std::memory_order_relaxed);
    }
    /// 64-bit partitioned FFT convolution engine for room / headphone impulse responses.
    /// Off or empty IR path leaves the bit-perfect path untouched.
    void setConvolver(const ConvolverSettings& settings);
    [[nodiscard]] bool convolverActive() const {
        return m_convolverRequestedActive.load(std::memory_order_relaxed);
    }
    /// Optional osu! hitsound preview mixer (prioritizes beatmap custom samples when present and
    /// enabled, falling back to zero-copyright procedural transients; runs on processing thread in
    /// source time so it stays locked across seeks and speed changes).
    /// Off or empty event timeline leaves the bit-perfect path untouched.
    void setHitsoundEnabled(bool enabled);
    [[nodiscard]] bool hitsoundEnabled() const { return m_hitsoundEnabled.load(std::memory_order_relaxed); }
    void setHitsoundGain(double gain);
    [[nodiscard]] double hitsoundGain() const { return m_hitsoundGain.load(std::memory_order_relaxed); }
    void setHitsoundUseCustomSamples(bool use);
    [[nodiscard]] bool hitsoundUseCustomSamples() const {
        return m_hitsoundUseCustom.load(std::memory_order_relaxed);
    }
    void setHitsoundEvents(std::vector<HitsoundSynth::Event> events);
    void setHitsoundBank(std::vector<HitsoundSynth::Event> events,
                         std::vector<HitsoundSynth::SampleBuffer> samples);
    [[nodiscard]] bool hitsoundActive() const {
        return m_hitsoundEnabled.load(std::memory_order_relaxed) &&
               m_hitsoundHasEvents.load(std::memory_order_relaxed);
    }

    /// 64-bit Auto Silence Trimmer / Dead-Air Skipper (Off = bit-perfect bypass).
    void setSilenceSkipMode(SilenceSkipMode mode) {
        m_silenceSkipMode.store(mode, std::memory_order_relaxed);
    }
    [[nodiscard]] SilenceSkipMode silenceSkipMode() const {
        return m_silenceSkipMode.load(std::memory_order_relaxed);
    }

    /// Wait-free copy of the latest rendered mono samples for real-time spectrum analysis.
    /// Returns how many samples were written (0 if playback is not active).
    [[nodiscard]] std::size_t copyRecentMonoSamples(std::span<float> dst) const noexcept;
    /// Instantaneous wait-free stereo output peak, RMS, and phase correlation levels.
    struct OutputLevels {
        float leftPeak = 0.0f;
        float rightPeak = 0.0f;
        float leftRms = 0.0f;
        float rightRms = 0.0f;
        /// Stereo L/R Pearson phase correlation in [-1.0, +1.0] (+1 = mono/in-phase, 0 = wide, -1 =
        /// inverted).
        float correlation = 0.0f;
    };
    [[nodiscard]] OutputLevels outputLevels() const noexcept;
    [[nodiscard]] int sampleRate() const noexcept { return m_outputSampleRate; }
    [[nodiscard]] int sourceSampleRate() const noexcept { return m_sampleRate; }
    [[nodiscard]] int outputSampleRate() const noexcept { return m_outputSampleRate; }

    /// 0..1, applied with a 10 ms ramp so changes never click.
    void setVolume(double volume);
    /// Renders exact zeros while keeping the whole pipeline running (unattended tests).
    void setSilent(bool silent);

    [[nodiscard]] bool playing() const { return m_started; }
    [[nodiscard]] int trackCount() const;
    /// Format of the track being heard.
    [[nodiscard]] SourceFormat format() const;
    /// Duration of the track being heard; 0 when unknown.
    [[nodiscard]] double durationSeconds() const;
    /// Index of the track being heard (0 = the one passed to open()).
    [[nodiscard]] int currentTrack() const;
    /// Position inside the track being heard. Right after seek() this is already the target.
    [[nodiscard]] double positionSeconds() const;
    /// Wait-free seqlock playback clock for high-refresh extrapolation (ARCHITECTURE §4.2).
    [[nodiscard]] const PlaybackClock& clock() const noexcept { return m_clock; }
    /// Returns a fresh consistent snapshot of the playback clock.
    [[nodiscard]] ClockSnapshot clockSnapshot() const;
    /// The last queued track has been decoded and handed to the device.
    [[nodiscard]] bool finished() const;
    /// Times the real-time thread found the ring empty mid-stream (should stay 0).
    [[nodiscard]] std::uint64_t underruns() const { return m_underruns.load(std::memory_order_relaxed); }
    [[nodiscard]] std::string deviceName() const { return m_output->deviceName(); }
    /// True when the active audio backend stalled (e.g. WASAPI Exclusive DMA event stopped firing)
    /// or lost the endpoint unexpectedly while playing; callers can reopen the stream to recover.
    [[nodiscard]] bool outputStalled() const noexcept { return m_started && m_output && m_output->stalled(); }
    /// Sample format the device stream was opened with (always Float32 in shared mode).
    [[nodiscard]] DeviceSampleType deviceSampleType() const { return m_output->sampleType(); }
    [[nodiscard]] ShareMode shareMode() const { return m_options.mode; }
    /// Actual share mode the currently open stream is running in (may fall back to Shared if the
    /// device rejects Exclusive mode for this stream format).
    [[nodiscard]] ShareMode activeShareMode() const noexcept { return m_activeShareMode; }
    /// Takes effect on the next open().
    void setShareMode(ShareMode mode) { m_options.mode = mode; }
    [[nodiscard]] std::string outputDeviceId() const { return m_options.deviceId; }
    /// Takes effect on the next open(). Empty selects the system default device.
    void setOutputDeviceId(std::string deviceId) { m_options.deviceId = std::move(deviceId); }
    /// Simultaneous secondary output device ID (empty = disabled). Takes effect on next open().
    [[nodiscard]] std::string secondaryDeviceId() const { return m_options.secondaryDeviceId; }
    void setSecondaryDeviceId(std::string deviceId) { m_options.secondaryDeviceId = std::move(deviceId); }
    /// Independent relative gain for the secondary output in [0.0, 1.0] (applies live without reopening).
    void setSecondaryVolume(double gain);
    [[nodiscard]] double secondaryVolume() const noexcept {
        return m_secondaryVolume.load(std::memory_order_relaxed);
    }
    /// Secondary output acoustic delay compensation in [-50, +300] ms (0 = auto-aligned, applies live).
    void setSecondaryDelayMs(int delayMs);
    [[nodiscard]] int secondaryDelayMs() const noexcept {
        return m_secondaryDelayMs.load(std::memory_order_relaxed);
    }
    /// Optional factory for creating the secondary AudioOutput (defaults to AudioOutput::createDefault()).
    void setSecondaryOutputFactory(std::function<std::unique_ptr<AudioOutput>()> factory) {
        m_secondaryFactory = std::move(factory);
    }
    /// True when the secondary mirror device is currently open and active.
    [[nodiscard]] bool secondaryOutputActive() const noexcept;
    /// Human-readable friendly name of the open secondary device (empty when inactive).
    [[nodiscard]] std::string secondaryDeviceName() const;
    /// Non-empty when dual output was requested but failed to open (primary playback still runs).
    [[nodiscard]] std::string secondaryOutputError() const { return m_secondaryError; }
    /// Diagnostic underrun count on the secondary mirror output.
    [[nodiscard]] std::uint64_t secondaryUnderruns() const noexcept;
    [[nodiscard]] int bufferMilliseconds() const { return m_options.bufferMilliseconds; }
    /// Takes effect on the next open(). Clamped to [15, 250] ms.
    void setBufferMilliseconds(int ms) { m_options.bufferMilliseconds = std::clamp(ms, 15, 250); }
    [[nodiscard]] int targetSampleRate() const { return m_options.targetSampleRate; }
    /// Takes effect on the next open(). 0 = native, -2 = 2x integer, or explicit Hz.
    void setTargetSampleRate(int rate) { m_options.targetSampleRate = rate; }
    [[nodiscard]] DsdRate dsdOutputMode() const { return m_options.dsdOutputMode; }
    /// Takes effect on the next open(). Active only in ShareMode::Exclusive.
    void setDsdOutputMode(DsdRate rate) { m_options.dsdOutputMode = rate; }
    [[nodiscard]] bool dsdDopActive() const noexcept { return m_dsdActive; }
    [[nodiscard]] bool hdcdDecode() const noexcept { return m_options.hdcdDecode; }
    void setHdcdDecode(bool enabled) noexcept { m_options.hdcdDecode = enabled; }
    /// True once authentic HDCD packets have been detected in the currently playing 16-bit stream.
    [[nodiscard]] bool hdcdDetected() const noexcept {
        return m_hdcdDetected.load(std::memory_order_relaxed);
    }
    /// True when the currently open source is a live HTTP(S) radio stream.
    [[nodiscard]] bool isLiveStream() const noexcept { return m_isLiveStream; }
    /// Latest ICY/Shoutcast `StreamTitle` metadata reported by a live HTTP(S) radio stream.
    [[nodiscard]] std::string liveStreamTitle() const;
    void setHttpProxyUrl(std::string proxyUrl) { m_options.httpProxyUrl = std::move(proxyUrl); }
    void setStreamHeaders(std::vector<std::pair<std::string, std::string>> headers) {
        m_options.streamHeaders = std::move(headers);
    }
    void setStreamLiveHint(bool isLive) noexcept { m_options.streamLiveHint = isLive; }
    void setOpenCancelFlag(std::shared_ptr<std::atomic_bool> flag) {
        m_openCancelFlag = std::move(flag);
    }
    /// Non-empty if the active stream aborted mid-playback due to a network/decode I/O error.
    [[nodiscard]] std::string lastDecodeError() const {
        const std::lock_guard lock(m_streamMetaMutex);
        return m_lastDecodeError;
    }
    /// Output TPDF / noise-shaped dithering (Off preserves bit-perfect passthrough).
    /// `bits`: 0 = auto from device format, 16, or 24.
    void setDither(DitherMode mode, int bits = 0);
    [[nodiscard]] DitherMode ditherMode() const noexcept {
        return m_ditherMode.load(std::memory_order_relaxed);
    }
    [[nodiscard]] int ditherBits() const noexcept { return m_ditherBits.load(std::memory_order_relaxed); }
    /// Equal-power crossfade duration between queued same-format tracks in seconds [0..8].
    /// 0 = gapless bit-perfect transition.
    void setCrossfadeSeconds(double seconds);
    [[nodiscard]] double crossfadeSeconds() const noexcept {
        return m_crossfadeSeconds.load(std::memory_order_relaxed);
    }

    void render(std::span<float> out) noexcept override; // [thread: audio-rt]

private:
    struct Point {
        int track = 0;
        std::int64_t frame = 0; ///< Source frame inside the track.
    };
    struct TrackInfo {
        std::filesystem::path path;
        SourceFormat format;
        std::int64_t durationFrames = -1;
    };
    /// Where the source position jumps in the stream (a track change or a seek). The processing
    /// thread queues it before the audio it describes.
    struct Marker {
        std::int64_t ringFrame;   ///< Stream frame (frames written to the ring) it applies from.
        std::int64_t sourceFrame; ///< Source frame of the track at that point.
        std::int32_t track;
        std::uint32_t seekGeneration; ///< The seek that caused it; 0 for track changes.
        double speed;                 ///< Source frames per stream frame from here on.
    };
    /// The same point placed on the device timeline by the real-time thread, for the UI.
    struct Segment {
        std::int64_t deviceFrame;
        std::int64_t sourceFrame;
        std::int32_t track;
        std::uint32_t seekGeneration;
        double speed;
    };
    enum class Opened {
        Ok,
        Unreadable,
        OtherFormat,
        NoSuchTrack
    };

    // [thread: ui]
    [[nodiscard]] int trackSampleRate(int track) const;
    [[nodiscard]] Point heardPoint() const;
    void publishClock(Point pt, double rate, double hostTimeSeconds, bool playing,
                      bool bumpGeneration = false) const noexcept;
    void drainSegments() const;
    void requestSeek(Point target);

    // [thread: audio-proc]
    void processLoop(Point start);
    void reconfigureSourceSampleRate(int newSampleRate);
    Opened openTrack(int track);
    bool advanceToNextTrack();
    void jumpTo(Point target, std::uint32_t seekGeneration);
    void writeMarker(const Marker& marker);
    /// Sends decoded frames through the speed chain (when active) into the ring.
    void writeAudio(std::span<double> frames);
    /// Converts processed 64-bit frames to float32 and writes them into the ring.
    void writeToRing(std::span<const double> frames);
    /// Pushes out what the speed processor and limiter still hold, at the end of the queue.
    void drainChain();
    /// Stream frames between a frame entering the chain and it reaching the ring.
    [[nodiscard]] std::int64_t chainDelay() const;

    // [thread: audio-rt]
    bool discardUntilSeekMarker(std::uint32_t minGeneration, std::size_t& readable) noexcept;
    void publish(const Marker& marker, std::int64_t deviceFrame) noexcept;
    /// Source frame of the next frame the ring hands out, from the current segment.
    [[nodiscard]] std::int64_t sourceAtRingPosition() const noexcept;
    void applyRamp(float* samples, std::size_t frames, double target) noexcept;

    std::unique_ptr<AudioOutput> m_output;
    class SecondaryMirror;
    std::function<std::unique_ptr<AudioOutput>()> m_secondaryFactory;
    std::unique_ptr<SecondaryMirror> m_mirror;
    std::string m_secondaryError;
    std::atomic<double> m_secondaryVolume{1.0};
    std::atomic<int> m_secondaryDelayMs{0};
    PlayerOptions m_options;
    int m_channels = 2;             ///< Set in open(), read-only while playing.
    int m_sampleRate = 48000;       ///< Source stream sample rate.
    int m_outputSampleRate = 48000; ///< Device stream sample rate (equals m_sampleRate when native).

    mutable std::mutex m_tracksMutex; ///< Guards m_tracks and m_claimedTracks (never in render()).
    std::vector<TrackInfo> m_tracks;
    /// One past the track the processing thread is decoding; set when it reads that track's path.
    int m_claimedTracks = 1;

    std::unique_ptr<core::SpscRingBuffer<float>> m_ring;     ///< audio-proc → audio-rt
    std::unique_ptr<core::SpscRingBuffer<Marker>> m_markers; ///< audio-proc → audio-rt
    std::unique_ptr<core::SpscRingBuffer<Segment>> m_heard;  ///< audio-rt → ui
    std::thread m_processThread;

    // UI thread.
    bool m_started = false;
    Point m_resume;    ///< Where play() starts.
    Point m_requested; ///< Target of the latest seek while playing.
    std::uint32_t m_requestedGeneration = 0;
    mutable std::vector<Segment> m_segments;
    mutable std::uint32_t m_heardSeekGeneration = 0;
    mutable std::uint64_t m_clockGeneration = 0;
    mutable PlaybackClock m_clock;

    // Seek requests: guarded by m_seekMutex (ui/engine <-> audio-proc only, never touched in render()).
    std::atomic<std::uint32_t> m_seekGeneration{0};
    mutable std::mutex m_seekMutex;
    int m_seekTrack = 0;
    std::int64_t m_seekFrame = 0;
    std::atomic<std::uint32_t> m_seekHandled{0}; ///< Latest generation the processing thread acted on.

    std::atomic_bool m_processing{false};
    std::atomic_bool m_decodeDone{false};
    std::atomic_bool m_stopRequested{false};
    std::atomic_bool m_fadedOut{false};
    std::atomic<int> m_fadeTrack{0};          ///< Where the pause fade reached silence.
    std::atomic<std::int64_t> m_fadeFrame{0}; ///< (written before m_fadedOut)
    std::atomic<double> m_targetVolume{1.0};
    std::atomic<double> m_speed{1.0};
    std::atomic<double> m_pitchSemitones{0.0};
    std::atomic<SpeedMode> m_speedMode{SpeedMode::Nightcore};
    std::atomic<StretchAlgorithm> m_stretchAlgorithm{StretchAlgorithm::RubberBandR3};
    std::atomic_bool m_eqRequestedActive{false};
    std::atomic<std::uint32_t> m_eqGeneration{0};
    mutable std::mutex m_eqMutex; ///< Guards m_eqSettings (ui ↔ audio-proc only, never in render()).
    EqSettings m_eqSettings;
    std::atomic_bool m_spatialRequestedActive{false};
    std::atomic<std::uint32_t> m_spatialGeneration{0};
    mutable std::mutex m_spatialMutex; ///< Guards m_spatialSettings (never in render()).
    SpatialSettings m_spatialSettings;
    std::atomic_bool m_convolverRequestedActive{false};
    std::atomic_bool m_convolverActuallyActive{false};
    std::atomic<std::uint32_t> m_convolverGeneration{0};
    mutable std::mutex m_convolverMutex; ///< Guards m_convolverSettings (never in render()).
    ConvolverSettings m_convolverSettings;
    std::atomic_bool m_hitsoundEnabled{false};
    std::atomic_bool m_hitsoundHasEvents{false};
    std::atomic_bool m_hitsoundUseCustom{true};
    std::atomic<double> m_hitsoundGain{0.35};
    std::atomic<std::uint32_t> m_hitsoundGeneration{0};
    mutable std::mutex m_hitsoundMutex; ///< Guards m_hitsoundPending* (never in render()).
    std::vector<HitsoundSynth::Event> m_hitsoundPendingEvents;
    std::vector<HitsoundSynth::SampleBuffer> m_hitsoundPendingSamples;
    std::atomic<double> m_replayGainDb{0.0};
    std::atomic_bool m_silent{false};
    std::atomic<std::uint64_t> m_underruns{0};

    // Wait-free mono tap for spectrum visualization (written on audio-rt, read on playback/UI thread).
    static constexpr std::size_t kScopeSize = 2048;
    std::array<float, kScopeSize> m_scopeRing{};
    std::atomic<std::uint64_t> m_scopeWritePos{0};
    // Wait-free stereo peak/RMS level meter (written on audio-rt, read on playback/UI thread).
    std::atomic<float> m_levelPeakL{0.0f};
    std::atomic<float> m_levelPeakR{0.0f};
    std::atomic<float> m_levelRmsL{0.0f};
    std::atomic<float> m_levelRmsR{0.0f};
    std::atomic<float> m_levelCorrelation{0.0f};
    std::atomic<DitherMode> m_ditherMode{DitherMode::Off};
    std::atomic<int> m_ditherBits{0};
    std::atomic<double> m_crossfadeSeconds{0.0};
    std::atomic<SilenceSkipMode> m_silenceSkipMode{SilenceSkipMode::Off};
    std::atomic_bool m_hdcdDetected{false};

    // Processing thread.
    SilenceTrimmer m_silenceTrimmer;
    std::unique_ptr<Decoder> m_decoder;
    int m_decodingTrack = 0;
    std::int64_t m_decodePosition = 0; ///< Source frame the next read() returns.
    std::int64_t m_framesWritten = 0;
    std::uint32_t m_seekGenerationDone = 0;
    // DSP chain: decoder → (replaygain) → (speed) → (eq) → (crossfeed/balance) → limiter → ring.
    bool m_chainActive = false;
    bool m_speedActive = false;
    bool m_eqActive = false;
    bool m_convolverActive = false;
    bool m_spatialActive = false;
    bool m_upsampleActive = false;
    bool m_dsdActive = false;
    ShareMode m_activeShareMode = ShareMode::Shared;
    bool m_rgActive = false;
    bool m_hitsoundActive = false;
    std::uint32_t m_hitsoundGenerationApplied = 0;
    double m_rgLinear = 1.0;
    double m_chainSpeed = 1.0;
    double m_chainPitch = 0.0;
    SpeedMode m_chainMode = SpeedMode::Nightcore;
    std::uint32_t m_eqGenerationApplied = 0;
    std::uint32_t m_convolverGenerationApplied = 0;
    std::uint32_t m_spatialGenerationApplied = 0;
    std::filesystem::path m_loadedIrPath;
    double m_convolverWetMix = 1.0;
    double m_convolverGainLinear = 1.0;
    std::unique_ptr<Resampler> m_resampler;
    std::unique_ptr<TimeStretcher> m_stretcher;
    std::unique_ptr<ParametricEq> m_eq;
    std::unique_ptr<Convolver> m_convolver;
    std::unique_ptr<Crossfeed> m_crossfeed;
    std::unique_ptr<FixedResampler> m_upsampler;
    std::unique_ptr<Limiter> m_limiter;
    std::atomic<double> m_limiterCeilingDb{-1.0};
    double m_appliedLimiterCeilingDb = -1.0;
    std::unique_ptr<Dither> m_dither;
    std::unique_ptr<DsdModulator> m_dsdModulator;
    std::unique_ptr<HdcdProcessor> m_hdcdProcessor;
    std::unique_ptr<HitsoundSynth> m_hitsound;
    std::unique_ptr<Decoder> m_xfadeDecoder;
    int m_xfadeTrack = -1;
    std::int64_t m_xfadeTotalFrames = 0;
    std::int64_t m_xfadeProgress = 0;
    bool m_xfadeMarkerSent = false;
    std::vector<double> m_xfadeBuf;
    std::vector<double> m_ditherBuf;
    std::vector<double> m_chainOut;
    std::vector<double> m_upsampleOut;
    std::vector<float> m_converted;
    bool m_isLiveStream = false;
    std::shared_ptr<std::atomic_bool> m_openCancelFlag;
    mutable std::mutex m_streamMetaMutex;
    std::string m_liveStreamTitle;
    std::string m_lastDecodeError;
    int m_streamMetaTick = 0;

    // Real-time thread.
    double m_currentVolume = 0.0; ///< Starts at 0 for a fade-in.
    std::int64_t m_ringConsumed = 0;
    std::int64_t m_deviceFrames = 0;
    std::uint32_t m_seekGenerationRendered = 0;
    bool m_discarding = false;
    bool m_resync = false;                  ///< Publish a fresh segment once audio returns after an underrun.
    bool m_dopSilenceOdd = false;           ///< Alternating 0x05/0xFA DoP mute marker state.
    Marker m_segmentStart{0, 0, 0, 0, 1.0}; ///< Marker of the segment being rendered.
};

} // namespace opus::audio
