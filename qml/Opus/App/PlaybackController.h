// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtCore/QHash>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtCore/QVariantList>
#include <QtCore/QVariantMap>
#include <QtGui/QColor>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <memory>
#include <vector>

class QNetworkAccessManager;
class QNetworkReply;

namespace opus::audio {
class AbxSession;
class AudioOutput;
class ClockSmoother;
class PlaybackClock;
struct EqSettings;
struct OpraHeadphoneProfile;
struct SpatialSettings;
} // namespace opus::audio

namespace opus::library {
class TapTempo;
} // namespace opus::library

namespace opus::ui {

class LibraryModel;
class PlaybackEngine;

/// What the player bar and the song list bind to. The audio Player itself lives on a playback
/// thread (opening files and devices is disk and driver work, never done on the UI thread):
/// commands go there queued, and a state snapshot comes back 30 times a second while playing.
/// [thread: ui]
class PlaybackController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(bool playing READ playing NOTIFY stateChanged)
    Q_PROPERTY(bool hasTrack READ hasTrack NOTIFY trackChanged)
    Q_PROPERTY(QString title READ title NOTIFY trackChanged)
    Q_PROPERTY(QString artist READ artist NOTIFY trackChanged)
    Q_PROPERTY(QString album READ album NOTIFY trackChanged)
    Q_PROPERTY(QString titleFont READ titleFont NOTIFY trackChanged)
    Q_PROPERTY(QString artistFont READ artistFont NOTIFY trackChanged)
    Q_PROPERTY(QUrl artwork READ artwork NOTIFY trackChanged)
    Q_PROPERTY(QString currentPath READ currentPath NOTIFY trackChanged)
    Q_PROPERTY(QString videoPath READ videoPath NOTIFY trackChanged)
    Q_PROPERTY(int videoOffsetMs READ videoOffsetMs NOTIFY trackChanged)
    Q_PROPERTY(bool hasVideo READ hasVideo NOTIFY trackChanged)
    Q_PROPERTY(bool videoBackdropEnabled READ videoBackdropEnabled WRITE setVideoBackdropEnabled NOTIFY
                   videoBackdropEnabledChanged)
    Q_PROPERTY(QString storyboardPath READ storyboardPath NOTIFY trackChanged)
    Q_PROPERTY(int storyboardOffsetMs READ storyboardOffsetMs NOTIFY trackChanged)
    Q_PROPERTY(bool hasStoryboard READ hasStoryboard NOTIFY trackChanged)
    Q_PROPERTY(bool storyboardEnabled READ storyboardEnabled WRITE setStoryboardEnabled NOTIFY
                   storyboardEnabledChanged)
    Q_PROPERTY(QString formatText READ formatText NOTIFY stateChanged)
    Q_PROPERTY(QString outputDevice READ outputDevice NOTIFY stateChanged)
    Q_PROPERTY(QVariantList outputDevices READ outputDevices NOTIFY outputChanged)
    Q_PROPERTY(QString outputDeviceId READ outputDeviceId WRITE setOutputDeviceId NOTIFY outputChanged)
    /// Simultaneous secondary output mirror (e.g. headphones + speakers).
    Q_PROPERTY(bool dualOutputEnabled READ dualOutputEnabled WRITE setDualOutputEnabled NOTIFY outputChanged)
    Q_PROPERTY(QString secondaryOutputDeviceId READ secondaryOutputDeviceId WRITE setSecondaryOutputDeviceId
                   NOTIFY outputChanged)
    Q_PROPERTY(QString secondaryOutputDevice READ secondaryOutputDevice NOTIFY stateChanged)
    Q_PROPERTY(QString secondaryOutputError READ secondaryOutputError NOTIFY stateChanged)
    Q_PROPERTY(double secondaryVolume READ secondaryVolume WRITE setSecondaryVolume NOTIFY outputChanged)
    Q_PROPERTY(int secondaryDelayMs READ secondaryDelayMs WRITE setSecondaryDelayMs NOTIFY outputChanged)
    Q_PROPERTY(bool exclusiveMode READ exclusiveMode WRITE setExclusiveMode NOTIFY outputChanged)
    /// WASAPI output buffer duration in ms (20 / 40 / 80 / 160 ms).
    Q_PROPERTY(int bufferMs READ bufferMs WRITE setBufferMs NOTIFY outputChanged)
    /// High-quality soxr VHQ output resampling target: 0 = native, -2 = 2x integer, or Hz
    /// (48000/96000/192000).
    Q_PROPERTY(int targetSampleRate READ targetSampleRate WRITE setTargetSampleRate NOTIFY outputChanged)
    /// Real-time 5th-order 1-bit PCM -> DSD DoP modulation: "off", "dsd64", or "dsd128"
    /// (requires WASAPI Exclusive mode and a DoP-capable DAC).
    Q_PROPERTY(QString dsdMode READ dsdMode WRITE setDsdMode NOTIFY outputChanged)
    /// Output quantization dithering: "off", "tpdf", or "shaped" (noise-shaped TPDF).
    Q_PROPERTY(QString ditherMode READ ditherMode WRITE setDitherMode NOTIFY outputChanged)
    /// Target dither bit depth: 0 = auto from device, 16, or 24.
    Q_PROPERTY(int ditherBits READ ditherBits WRITE setDitherBits NOTIFY outputChanged)
    /// Equal-power crossfade duration between queued same-format tracks in seconds [0..8] (0 = off).
    Q_PROPERTY(double crossfadeSeconds READ crossfadeSeconds WRITE setCrossfadeSeconds NOTIFY outputChanged)
    /// Beat- and album-aware Smart Crossfade (automatically computes overlap per adjacent pair).
    Q_PROPERTY(bool smartCrossfade READ smartCrossfade WRITE setSmartCrossfade NOTIFY outputChanged)
    /// "off", "track" or "album".
    Q_PROPERTY(QString replayGainMode READ replayGainMode WRITE setReplayGainMode NOTIFY outputChanged)
    /// ReplayGain reference target loudness in LUFS (-23, -18, -16, -14; default -18).
    Q_PROPERTY(double replayGainTargetLufs READ replayGainTargetLufs WRITE setReplayGainTargetLufs NOTIFY
                   outputChanged)
    /// 8x True-Peak brick-wall limiter ceiling in dBTP (-1.0, -0.3, -0.1; default -1.0 dBTP).
    Q_PROPERTY(double limiterCeilingDb READ limiterCeilingDb WRITE setLimiterCeilingDb NOTIFY outputChanged)
    /// Headphone crossfeed (bs2b): "off", "default", "chumoy", "janmeier".
    Q_PROPERTY(QString crossfeedPreset READ crossfeedPreset WRITE setCrossfeedPreset NOTIFY spatialChanged)
    /// Stereo channel balance in [-1.0, +1.0].
    Q_PROPERTY(double balance READ balance WRITE setBalance NOTIFY spatialChanged)
    Q_PROPERTY(bool monoDownmix READ monoDownmix WRITE setMonoDownmix NOTIFY spatialChanged)
    Q_PROPERTY(bool swapChannels READ swapChannels WRITE setSwapChannels NOTIFY spatialChanged)
    /// Mid/Side stereo width multiplier in [0.0, 2.0] (1.0 = natural bypass).
    Q_PROPERTY(double stereoWidth READ stereoWidth WRITE setStereoWidth NOTIFY spatialChanged)
    /// Bass-protected Karaoke vocal remover (>140 Hz center suppression, <140 Hz bass preserved).
    Q_PROPERTY(bool vocalRemover READ vocalRemover WRITE setVocalRemover NOTIFY spatialChanged)
    /// Continuous Apple Music Sing-style vocal reduction in [0.0, 1.0] (0.0 = original vocals, 1.0 =
    /// karaoke).
    Q_PROPERTY(double vocalReduction READ vocalReduction WRITE setVocalReduction NOTIFY spatialChanged)
    /// 64-bit stereo-linked soft-knee Night Mode dynamics compressor: "off", "gentle", "night".
    Q_PROPERTY(QString nightDynamics READ nightDynamics WRITE setNightDynamics NOTIFY spatialChanged)
    /// 64-bit Class-A triode analog warmth / even-harmonic exciter in [0.0, 1.0] (0.0 = bypass).
    Q_PROPERTY(double tubeWarmth READ tubeWarmth WRITE setTubeWarmth NOTIFY spatialChanged)
    /// Mastering-console monitor matrix: "stereo", "invert", "mid", "side", "left", "right".
    Q_PROPERTY(QString monitorMode READ monitorMode WRITE setMonitorMode NOTIFY spatialChanged)
    /// Sub-Bass Mono Maker cutoff in Hz (0 = off, 80, 120, 160).
    Q_PROPERTY(int monoBassHz READ monoBassHz WRITE setMonoBassHz NOTIFY spatialChanged)
    /// Sub-millisecond L/R channel time alignment in [-2.0, +2.0] ms (+ delays R, - delays L).
    Q_PROPERTY(double channelDelayMs READ channelDelayMs WRITE setChannelDelayMs NOTIFY spatialChanged)
    /// ISO 226 Fletcher-Munson volume-linked equal-loudness compensation (bit-perfect at 100% volume).
    Q_PROPERTY(bool loudnessCompensation READ loudnessCompensation WRITE setLoudnessCompensation NOTIFY
                   spatialChanged)
    /// 64-bit Auto Silence Trimmer / Dead-Air Skipper: "off" (bit-perfect), "edges", "all".
    Q_PROPERTY(QString silenceSkipMode READ silenceSkipMode WRITE setSilenceSkipMode NOTIFY spatialChanged)
    /// 64-bit 20 Hz Butterworth subsonic rumble & DC offset blocker (false = bit-perfect bypass).
    Q_PROPERTY(bool subsonicFilter READ subsonicFilter WRITE setSubsonicFilter NOTIFY spatialChanged)
    /// 64-bit Quad-style single-knob Tilt EQ in [-6.0, +6.0] dB pivoted at 1 kHz (0.0 = bypass).
    Q_PROPERTY(double tiltDb READ tiltDb WRITE setTiltDb NOTIFY spatialChanged)
    /// Precision L/R channel trim in [-3.0, +3.0] dB (0.1 dB steps, pure attenuation, 0.0 = bypass).
    Q_PROPERTY(double channelTrimDb READ channelTrimDb WRITE setChannelTrimDb NOTIFY spatialChanged)
    /// 64-bit IEC 60908 Red Book CD 50/15 us De-Emphasis filter (false = bit-perfect bypass).
    Q_PROPERTY(bool cdDeEmphasis READ cdDeEmphasis WRITE setCdDeEmphasis NOTIFY spatialChanged)
    /// 64-bit partitioned FFT convolution (room / headphone Impulse Response correction).
    Q_PROPERTY(bool convolverEnabled READ convolverEnabled WRITE setConvolverEnabled NOTIFY convolverChanged)
    Q_PROPERTY(QString convolverIrPath READ convolverIrPath NOTIFY convolverChanged)
    Q_PROPERTY(QString convolverIrName READ convolverIrName NOTIFY convolverChanged)
    Q_PROPERTY(double convolverWetMix READ convolverWetMix WRITE setConvolverWetMix NOTIFY convolverChanged)
    Q_PROPERTY(bool bitPerfect READ bitPerfect NOTIFY stateChanged)
    /// Real-time 32-band normalized [0, 1] spectrum bars for Now Playing visualizer.
    Q_PROPERTY(QVariantList spectrum READ spectrum NOTIFY spectrumChanged)
    /// Real-time trigger-stabilized 64-point time-domain oscilloscope waveform in [-1, 1].
    Q_PROPERTY(QVariantList oscilloscope READ oscilloscope NOTIFY spectrumChanged)
    /// Full-track 96-bar normalized [0, 1] peak waveform for the Now Playing progress scrubber.
    Q_PROPERTY(QVariantList trackWaveform READ trackWaveform NOTIFY trackWaveformChanged)
    Q_PROPERTY(
        bool spectrumEnabled READ spectrumEnabled WRITE setSpectrumEnabled NOTIFY spectrumEnabledChanged)
    /// Real-time stereo output level meter (normalized 0..1 over -60..0 dBFS, plus peak dBFS).
    Q_PROPERTY(double meterLeftPeak READ meterLeftPeak NOTIFY meterChanged)
    Q_PROPERTY(double meterRightPeak READ meterRightPeak NOTIFY meterChanged)
    Q_PROPERTY(double meterLeftRms READ meterLeftRms NOTIFY meterChanged)
    Q_PROPERTY(double meterRightRms READ meterRightRms NOTIFY meterChanged)
    Q_PROPERTY(double meterPeakDb READ meterPeakDb NOTIFY meterChanged)
    /// Real-time stereo L/R phase correlation in [-1.0, +1.0] (+1 = mono/in-phase, 0 = wide, -1 = inverted).
    Q_PROPERTY(double meterCorrelation READ meterCorrelation NOTIFY meterChanged)
    /// Real-time dynamic crest factor (Peak - RMS in dB, 0..30).
    Q_PROPERTY(double meterCrestDb READ meterCrestDb NOTIFY meterChanged)
    /// OKLab vivid accent color extracted asynchronously from the current track's cover art.
    Q_PROPERTY(QColor coverAccent READ coverAccent NOTIFY coverAccentChanged)
    /// True while playing inside an active Kiai Time climax section (custom, beatmap, or auto-detected).
    Q_PROPERTY(bool kiaiActive READ kiaiActive NOTIFY kiaiChanged)
    Q_PROPERTY(bool hasKiai READ hasKiai NOTIFY kiaiChanged)
    /// Merged active Kiai Time intervals as maps `{ start, end }` in seconds.
    Q_PROPERTY(QVariantList kiaiIntervals READ kiaiIntervals NOTIFY kiaiChanged)
    /// Origin of active Kiai intervals: "custom", "beatmap", "auto", or "" when none.
    Q_PROPERTY(QString kiaiSource READ kiaiSource NOTIFY kiaiChanged)
    /// Start timestamp (seconds) while user is actively marking a custom Kiai section, or -1 when idle.
    Q_PROPERTY(double kiaiMarkStart READ kiaiMarkStart NOTIFY kiaiChanged)
    /// Beat timing control points as maps `{ timeMs, beatLengthMs, meter }` (exact osu! [TimingPoints]
    /// for chart tracks, or auto-estimated beat grid for local audio files).
    Q_PROPERTY(QVariantList beatTimingPoints READ beatTimingPoints NOTIFY beatTimingPointsChanged)
    /// True when the active track has a user-calibrated manual Tap Tempo / beat grid override.
    Q_PROPERTY(bool hasManualBeatOverride READ hasManualBeatOverride NOTIFY beatTimingPointsChanged)
    /// Non-empty when a local lossless/music file is enriched by a matching osu!/Malody companion chart.
    Q_PROPERTY(QString companionLabel READ companionLabel NOTIFY trackChanged)
    Q_PROPERTY(QString companionAudioPath READ companionAudioPath NOTIFY trackChanged)
    Q_PROPERTY(int companionChartOffsetMs READ companionChartOffsetMs NOTIFY trackChanged)
    /// Optional osu! hitsound preview mixer (beatmap custom samples prioritized, with procedural fallback).
    Q_PROPERTY(bool hasHitsounds READ hasHitsounds NOTIFY hitsoundChanged)
    Q_PROPERTY(bool hasBeatmapHitsoundSamples READ hasBeatmapHitsoundSamples NOTIFY hitsoundChanged)
    Q_PROPERTY(bool hitsoundEnabled READ hitsoundEnabled WRITE setHitsoundEnabled NOTIFY hitsoundChanged)
    Q_PROPERTY(double hitsoundGain READ hitsoundGain WRITE setHitsoundGain NOTIFY hitsoundChanged)
    Q_PROPERTY(bool hitsoundUseBeatmapSamples READ hitsoundUseBeatmapSamples WRITE
                   setHitsoundUseBeatmapSamples NOTIFY hitsoundChanged)
    Q_PROPERTY(bool hasCoverAccent READ hasCoverAccent NOTIFY coverAccentChanged)
    /// Sleep timer: remaining seconds (>0), or 0 when inactive; sleepAfterTrack pauses on track end.
    Q_PROPERTY(int sleepTimerRemaining READ sleepTimerRemaining NOTIFY sleepTimerChanged)
    Q_PROPERTY(bool sleepAfterTrack READ sleepAfterTrack NOTIFY sleepTimerChanged)
    /// A-B loop points in seconds (-1 when unset).
    Q_PROPERTY(double loopA READ loopA NOTIFY loopChanged)
    Q_PROPERTY(double loopB READ loopB NOTIFY loopChanged)
    Q_PROPERTY(bool loopAutoStep READ loopAutoStep WRITE setLoopAutoStep NOTIFY loopChanged)
    Q_PROPERTY(double loopStepIncrement READ loopStepIncrement WRITE setLoopStepIncrement NOTIFY loopChanged)
    Q_PROPERTY(
        double loopStepTargetSpeed READ loopStepTargetSpeed WRITE setLoopStepTargetSpeed NOTIFY loopChanged)
    Q_PROPERTY(int loopPassCount READ loopPassCount NOTIFY loopChanged)
    Q_PROPERTY(bool exportingClip READ exportingClip NOTIFY clipExportChanged)
    Q_PROPERTY(QString clipExportStatus READ clipExportStatus NOTIFY clipExportChanged)
    /// Async File Info snapshot for TrackInfoPanel (populated via inspectFile()).
    /// Live ABX blind listening test state (active, mode, trial, choice, finished, score, pValue, trials).
    Q_PROPERTY(QVariantMap abxState READ abxState NOTIFY abxStateChanged)
    Q_PROPERTY(QVariantMap inspectedFile READ inspectedFile NOTIFY inspectedFileChanged)
    Q_PROPERTY(bool inspectingFile READ inspectingFile NOTIFY inspectedFileChanged)
    Q_PROPERTY(bool analyzingInspectedLoudness READ analyzingInspectedLoudness NOTIFY inspectedFileChanged)
    /// Vertical signal chain nodes for SignalPathPanel (DESIGN_SYSTEM §9.7):
    /// { kind ("source"|"decoder"|"speed"|"limiter"|"volume"|"output"), detail, active }.
    Q_PROPERTY(QVariantList signalPath READ signalPath NOTIFY stateChanged)
    Q_PROPERTY(double position READ position NOTIFY positionChanged)
    Q_PROPERTY(double duration READ duration NOTIFY stateChanged)
    Q_PROPERTY(bool buffering READ buffering NOTIFY stateChanged)
    Q_PROPERTY(bool liveStream READ liveStream NOTIFY stateChanged)
    Q_PROPERTY(QString sourcePlatform READ sourcePlatform NOTIFY trackChanged)
    Q_PROPERTY(bool isOnlineStreamCached READ isOnlineStreamCached NOTIFY trackChanged)
    Q_PROPERTY(double volume READ volume WRITE setVolume NOTIFY volumeChanged)
    Q_PROPERTY(double speed READ speed WRITE setSpeed NOTIFY speedChanged)
    /// Independent pitch shift in semitones [-12.0, +12.0] without changing tempo.
    Q_PROPERTY(double pitchSemitones READ pitchSemitones WRITE setPitchSemitones NOTIFY speedChanged)
    /// True = pitch-preserving time-stretch; false = Nightcore (pitch follows speed).
    Q_PROPERTY(bool preservePitch READ preservePitch WRITE setPreservePitch NOTIFY speedChanged)
    /// Pitch-preserving engine: "rubberband" (R3 Finer) or "signalsmith".
    Q_PROPERTY(QString stretchAlgorithm READ stretchAlgorithm WRITE setStretchAlgorithm NOTIFY speedChanged)
    /// When true, saves & restores speed + pitch shift independently per song in user.db.
    Q_PROPERTY(
        bool rememberTrackSpeed READ rememberTrackSpeed WRITE setRememberTrackSpeed NOTIFY speedChanged)
    Q_PROPERTY(bool eqEnabled READ eqEnabled WRITE setEqEnabled NOTIFY eqChanged)
    Q_PROPERTY(bool eqActive READ eqActive NOTIFY eqChanged)
    Q_PROPERTY(double eqPreampDb READ eqPreampDb WRITE setEqPreampDb NOTIFY eqChanged)
    Q_PROPERTY(QString eqPreset READ eqPreset NOTIFY eqChanged)
    Q_PROPERTY(int opraProfileCount READ opraProfileCount NOTIFY opraCatalogChanged)
    Q_PROPERTY(bool opraSyncing READ opraSyncing NOTIFY opraCatalogChanged)
    Q_PROPERTY(QString opraStatus READ opraStatus NOTIFY opraCatalogChanged)
    Q_PROPERTY(QVariantList eqBands READ eqBands NOTIFY eqChanged)
    /// FabFilter-style Band Solo audition index (`-1` = off, `0..9` = bandpass solo that band).
    Q_PROPERTY(int eqSoloBand READ eqSoloBand WRITE setEqSoloBand NOTIFY eqChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)
    Q_PROPERTY(bool shuffle READ shuffle WRITE setShuffle NOTIFY modesChanged)
    /// 0 = off, 1 = repeat all, 2 = repeat one.
    Q_PROPERTY(int repeatMode READ repeatMode WRITE setRepeatMode NOTIFY modesChanged)
    /// When true, automatically continues playing a similar-tempo Auto-Mix radio when queue ends.
    Q_PROPERTY(bool autoContinue READ autoContinue WRITE setAutoContinue NOTIFY modesChanged)
    /// The songs that follow, in play order: maps with entry, title, artist, fonts, artwork, duration.
    Q_PROPERTY(QVariantList upNext READ upNext NOTIFY upNextChanged)
    /// Total duration in seconds of all tracks currently queued in Up Next.
    Q_PROPERTY(double upNextDurationSeconds READ upNextDurationSeconds NOTIFY upNextChanged)

public:
    struct Track {
        QString path;
        QString title;
        QString artist;
        QUrl artwork;
        QString artworkFile; ///< Image file, or the audio file when the picture is embedded.
        bool artworkEmbedded = false;
        double cueStart = 0.0;
        double cueEnd = -1.0;
        QString videoPath;
        int videoOffsetMs = 0;
        QString storyboardPath;
        double duration = 0.0;
        int previewTimeMs = -1;
        double hintBpm = 0.0; ///< Optional authoritative BPM hint (e.g. NetEase Music Wiki).
        QString album;
    };
    struct State {
        int generation = 0;        ///< Which queue the snapshot belongs to.
        std::uint64_t seekSeq = 0; ///< Latest UI seek sequence applied by PlaybackEngine.
        int index = -1;            ///< Queue entry being heard.
        bool playing = false;
        bool queueEnded = false;
        double position = 0.0;
        double duration = 0.0;
        double clockHostSeconds = 0.0;
        double clockRate = 1.0;
        std::uint64_t clockGeneration = 0;
        QString formatText;
        QString liveStreamTitle;
        bool liveStream = false;
        QString outputDevice;
        QString secondaryOutputDevice;
        QString secondaryOutputError;
        bool bitPerfect = false;
        QVariantList signalPath;
        QString error;
        bool shuffle = false;
        int repeat = 0;
        std::vector<int> upNext;
        std::vector<float> spectrum;
        std::vector<float> oscilloscope;
        float levelPeakL = 0.0f;
        float levelPeakR = 0.0f;
        float levelRmsL = 0.0f;
        float levelRmsR = 0.0f;
        float levelCorrelation = 0.0f;
    };

    explicit PlaybackController(QObject* parent = nullptr);
    ~PlaybackController() override;

    /// Developer option (--silent): run the whole pipeline but send silence to the device, for
    /// unattended end-to-end checks. Call before QML loads.
    static void setSilentOutput(bool silent);

    [[nodiscard]] bool playing() const { return m_state.playing; }
    [[nodiscard]] bool buffering() const { return m_buffering; }
    [[nodiscard]] bool liveStream() const { return m_state.liveStream; }
    [[nodiscard]] QString sourcePlatform() const { return m_sourcePlatform; }
    [[nodiscard]] bool isOnlineStreamCached() const { return m_isOnlineStreamCached; }
    [[nodiscard]] bool hasTrack() const { return current() != nullptr; }
    [[nodiscard]] QString title() const;
    [[nodiscard]] QString artist() const;
    [[nodiscard]] QString album() const;
    [[nodiscard]] double currentBpm() const;
    [[nodiscard]] QString titleFont() const;
    [[nodiscard]] QString artistFont() const;
    [[nodiscard]] QUrl artwork() const;
    [[nodiscard]] QString currentPath() const;
    [[nodiscard]] QString videoPath() const;
    [[nodiscard]] int videoOffsetMs() const;
    [[nodiscard]] bool hasVideo() const;
    [[nodiscard]] bool videoBackdropEnabled() const { return m_videoBackdropEnabled; }
    void setVideoBackdropEnabled(bool enabled);
    /// Binds an online-fetched MV file as the video backdrop for the specified active track path.
    void setOnlineMvVideoPath(const QString& trackPath, const QString& videoFilePath);
    /// Resets the in-flight deferred-online resume guard after a failed resolve so Play can retry.
    void resetDeferredOnlineResolving() { m_deferredOnlineResolving = false; }
    [[nodiscard]] QString storyboardPath() const;
    [[nodiscard]] int storyboardOffsetMs() const;
    [[nodiscard]] bool hasStoryboard() const;
    [[nodiscard]] bool storyboardEnabled() const { return m_storyboardEnabled; }
    void setStoryboardEnabled(bool enabled);
    [[nodiscard]] bool hasHitsounds() const { return m_hasHitsounds; }
    [[nodiscard]] bool hasBeatmapHitsoundSamples() const { return m_hasBeatmapHitsoundSamples; }
    [[nodiscard]] bool hitsoundEnabled() const { return m_hitsoundEnabled; }
    void setHitsoundEnabled(bool enabled);
    [[nodiscard]] double hitsoundGain() const { return m_hitsoundGain; }
    void setHitsoundGain(double gain);
    [[nodiscard]] bool hitsoundUseBeatmapSamples() const { return m_hitsoundUseBeatmapSamples; }
    void setHitsoundUseBeatmapSamples(bool use);
    [[nodiscard]] QString formatText() const { return m_state.formatText; }
    [[nodiscard]] QString outputDevice() const { return m_state.outputDevice; }
    [[nodiscard]] QVariantList outputDevices() const { return m_outputDevices; }
    [[nodiscard]] QString outputDeviceId() const { return m_outputDeviceId; }
    void setOutputDeviceId(const QString& deviceId);
    [[nodiscard]] bool dualOutputEnabled() const { return m_dualOutputEnabled; }
    void setDualOutputEnabled(bool enabled);
    [[nodiscard]] QString secondaryOutputDeviceId() const { return m_secondaryOutputDeviceId; }
    void setSecondaryOutputDeviceId(const QString& deviceId);
    [[nodiscard]] QString secondaryOutputDevice() const { return m_state.secondaryOutputDevice; }
    [[nodiscard]] QString secondaryOutputError() const { return m_state.secondaryOutputError; }
    [[nodiscard]] double secondaryVolume() const { return m_secondaryVolume; }
    void setSecondaryVolume(double volume);
    [[nodiscard]] int secondaryDelayMs() const { return m_secondaryDelayMs; }
    void setSecondaryDelayMs(int delayMs);
    [[nodiscard]] bool exclusiveMode() const { return m_exclusiveMode; }
    void setExclusiveMode(bool exclusive);
    [[nodiscard]] int bufferMs() const { return m_bufferMs; }
    void setBufferMs(int ms);
    [[nodiscard]] int targetSampleRate() const { return m_targetSampleRate; }
    void setTargetSampleRate(int rate);
    [[nodiscard]] QString dsdMode() const { return m_dsdMode; }
    void setDsdMode(const QString& mode);
    [[nodiscard]] QString ditherMode() const { return m_ditherMode; }
    void setDitherMode(const QString& mode);
    [[nodiscard]] int ditherBits() const { return m_ditherBits; }
    void setDitherBits(int bits);
    [[nodiscard]] double crossfadeSeconds() const { return m_crossfadeSeconds; }
    void setCrossfadeSeconds(double seconds);
    [[nodiscard]] bool smartCrossfade() const { return m_smartCrossfade; }
    void setSmartCrossfade(bool enabled);
    /// Returns true if `rawPath` supports lossless stream-copy tag write-back.
    Q_INVOKABLE [[nodiscard]] bool canWriteTags(const QString& rawPath) const;
    /// Generates a 24-bit/48 kHz calibration test signal ("sine1k", "lr", "polarity", "pink", "sweep")
    /// inside Opus's own cache directory and plays it through the full Hi-Fi audio pipeline.
    Q_INVOKABLE bool playTestSignal(const QString& kind);
    /// Applies a curated one-click listening scene ("bitperfect", "latenight", "practice", "karaoke")
    /// coordinating DSP, speed, crossfade, and ReplayGain settings in a single action.
    Q_INVOKABLE void applyListeningScene(const QString& sceneId);
    /// Resets all tonal/spatial/time DSP stages to bit-perfect neutral without altering volume or
    /// the selected output device.
    Q_INVOKABLE void resetAllDsp();

    /// Explicitly writes edited metadata back into the audio file via FFmpeg stream-copy remux
    /// after creating a mandatory timestamped `.opus.bak` backup (Golden Rule #6).
    Q_INVOKABLE [[nodiscard]] QVariantMap writeTagsToFile(const QString& rawPath, const QString& title,
                                                          const QString& artist, const QString& album,
                                                          double bpm);
    [[nodiscard]] QString replayGainMode() const { return m_replayGainMode; }
    void setReplayGainMode(const QString& mode);
    [[nodiscard]] double replayGainTargetLufs() const { return m_replayGainTargetLufs; }
    void setReplayGainTargetLufs(double lufs);
    [[nodiscard]] double limiterCeilingDb() const { return m_limiterCeilingDb; }
    void setLimiterCeilingDb(double ceilingDb);
    [[nodiscard]] QString crossfeedPreset() const { return m_crossfeedPreset; }
    void setCrossfeedPreset(const QString& preset);
    [[nodiscard]] double balance() const { return m_balance; }
    void setBalance(double balance);
    [[nodiscard]] bool monoDownmix() const { return m_monoDownmix; }
    void setMonoDownmix(bool mono);
    [[nodiscard]] bool swapChannels() const { return m_swapChannels; }
    void setSwapChannels(bool swap);
    [[nodiscard]] double stereoWidth() const { return m_stereoWidth; }
    void setStereoWidth(double width);
    [[nodiscard]] bool vocalRemover() const { return m_vocalRemover; }
    void setVocalRemover(bool enabled);
    [[nodiscard]] double vocalReduction() const { return m_vocalReduction; }
    void setVocalReduction(double amount);
    [[nodiscard]] QString nightDynamics() const { return m_nightDynamics; }
    void setNightDynamics(const QString& mode);
    [[nodiscard]] double tubeWarmth() const { return m_tubeWarmth; }
    void setTubeWarmth(double warmth);
    [[nodiscard]] QString monitorMode() const { return m_monitorMode; }
    void setMonitorMode(const QString& mode);
    [[nodiscard]] int monoBassHz() const { return m_monoBassHz; }
    void setMonoBassHz(int hz);
    [[nodiscard]] double channelDelayMs() const { return m_channelDelayMs; }
    void setChannelDelayMs(double ms);
    [[nodiscard]] bool loudnessCompensation() const { return m_loudnessCompensation; }
    void setLoudnessCompensation(bool enabled);
    [[nodiscard]] QString silenceSkipMode() const { return m_silenceSkipMode; }
    void setSilenceSkipMode(const QString& mode);
    [[nodiscard]] bool subsonicFilter() const { return m_subsonicFilter; }
    void setSubsonicFilter(bool enabled);
    [[nodiscard]] double tiltDb() const { return m_tiltDb; }
    void setTiltDb(double db);
    [[nodiscard]] double channelTrimDb() const { return m_channelTrimDb; }
    void setChannelTrimDb(double db);
    [[nodiscard]] bool cdDeEmphasis() const { return m_cdDeEmphasis; }
    void setCdDeEmphasis(bool enabled);
    [[nodiscard]] bool convolverEnabled() const { return m_convolverEnabled; }
    void setConvolverEnabled(bool enabled);
    [[nodiscard]] QString convolverIrPath() const { return m_convolverIrPath; }
    [[nodiscard]] QString convolverIrName() const;
    [[nodiscard]] double convolverWetMix() const { return m_convolverWetMix; }
    void setConvolverWetMix(double wetMix);
    Q_INVOKABLE void setConvolverIrUrl(const QUrl& fileUrl);
    Q_INVOKABLE void clearConvolverIr();
    [[nodiscard]] bool bitPerfect() const { return m_state.bitPerfect; }
    [[nodiscard]] QVariantList spectrum() const { return m_spectrum; }
    [[nodiscard]] QVariantList oscilloscope() const { return m_oscilloscope; }
    [[nodiscard]] QVariantList trackWaveform() const { return m_trackWaveform; }
    [[nodiscard]] bool spectrumEnabled() const { return m_spectrumEnabled; }
    void setSpectrumEnabled(bool enabled);
    [[nodiscard]] double meterLeftPeak() const { return m_meterLeftPeak; }
    [[nodiscard]] double meterRightPeak() const { return m_meterRightPeak; }
    [[nodiscard]] double meterLeftRms() const { return m_meterLeftRms; }
    [[nodiscard]] double meterRightRms() const { return m_meterRightRms; }
    [[nodiscard]] double meterPeakDb() const { return m_meterPeakDb; }
    [[nodiscard]] double meterCorrelation() const { return m_meterCorrelation; }
    [[nodiscard]] double meterCrestDb() const { return m_meterCrestDb; }
    [[nodiscard]] QColor coverAccent() const { return m_coverAccent; }
    [[nodiscard]] bool kiaiActive() const { return m_kiaiActive; }
    [[nodiscard]] bool hasKiai() const { return !m_kiaiIntervals.empty(); }
    [[nodiscard]] QVariantList kiaiIntervals() const;
    [[nodiscard]] QString kiaiSource() const { return m_kiaiSource; }
    [[nodiscard]] double kiaiMarkStart() const { return m_kiaiMarkStart; }
    /// Associates a stable `online://<pluginId>/<trackId>` key with the active online stream so
    /// per-track custom Kiai intervals persist reliably across sessions.
    void setCanonicalOnlineTrackKey(const QString& key);
    /// Attaches the LibraryModel singleton for read-only cross-source rhythm-game companion enrichment.
    void setCompanionLibrary(LibraryModel* library);
    [[nodiscard]] QVariantList beatTimingPoints() const { return m_beatTimingPoints; }
    [[nodiscard]] bool hasManualBeatOverride() const { return m_hasManualBeatOverride; }
    [[nodiscard]] QString companionLabel() const;
    [[nodiscard]] QString companionAudioPath() const { return m_companionAudioPath; }
    [[nodiscard]] int companionChartOffsetMs() const { return m_companionStoryboardOffsetMs; }
    [[nodiscard]] bool hasCoverAccent() const { return m_coverAccent.isValid(); }
    [[nodiscard]] int sleepTimerRemaining() const { return m_sleepTimerRemaining; }
    [[nodiscard]] bool sleepAfterTrack() const { return m_sleepAfterTrack; }
    [[nodiscard]] double loopA() const { return m_loopA; }
    [[nodiscard]] double loopB() const { return m_loopB; }
    [[nodiscard]] bool loopAutoStep() const { return m_loopAutoStep; }
    void setLoopAutoStep(bool enabled);
    [[nodiscard]] double loopStepIncrement() const { return m_loopStepIncrement; }
    void setLoopStepIncrement(double increment);
    [[nodiscard]] double loopStepTargetSpeed() const { return m_loopStepTargetSpeed; }
    void setLoopStepTargetSpeed(double target);
    [[nodiscard]] int loopPassCount() const { return m_loopPassCount; }
    [[nodiscard]] bool exportingClip() const { return m_exportingClip; }
    [[nodiscard]] QString clipExportStatus() const { return m_clipExportStatus; }
    /// Offline renders the current track (or active A-B loop range) through the live 64-bit DSP
    /// chain (speed/pitch/EQ/Mid-Side/Vocal Remover/Night Dynamics + limiter) to a 24-bit WAV file.
    Q_INVOKABLE void exportCurrentClipToWav(const QUrl& outputUrl);
    /// Pure helper: computes the next 0.01x-quantized speed for A-B Practice Mode without overshooting
    /// target.
    [[nodiscard]] static double nextPracticeSpeed(double currentSpeed, double stepIncrement,
                                                  double targetSpeed) noexcept;
    [[nodiscard]] QVariantMap abxState() const;
    Q_INVOKABLE void startAbx(const QString& mode, int totalTrials = 10);
    Q_INVOKABLE void selectAbxChoice(const QString& choice);
    Q_INVOKABLE void submitAbxGuess(bool guessedB);
    Q_INVOKABLE void stopAbx();
    Q_INVOKABLE [[nodiscard]] QString formatAbxReport() const;
    Q_INVOKABLE void copyAbxReport() const;

    [[nodiscard]] QVariantMap inspectedFile() const { return m_inspectedFile; }
    [[nodiscard]] bool inspectingFile() const { return m_inspectingFile; }
    [[nodiscard]] bool analyzingInspectedLoudness() const { return m_analyzingInspectedLoudness; }
    [[nodiscard]] QVariantList signalPath() const { return m_state.signalPath; }
    [[nodiscard]] double position() const { return m_state.position; }
    /// High-precision QPC-extrapolated position for 60-240 Hz lyrics/video/storyboard sync.
    Q_INVOKABLE [[nodiscard]] double extrapolatedPosition() const;
    [[nodiscard]] double duration() const { return m_state.duration; }
    [[nodiscard]] double volume() const { return m_volume; }
    void setVolume(double volume);
    [[nodiscard]] double speed() const { return m_speed; }
    void setSpeed(double speed);
    [[nodiscard]] double pitchSemitones() const { return m_pitchSemitones; }
    void setPitchSemitones(double semitones);
    [[nodiscard]] bool preservePitch() const { return m_preservePitch; }
    void setPreservePitch(bool preserve);
    [[nodiscard]] QString stretchAlgorithm() const { return m_stretchAlgorithm; }
    void setStretchAlgorithm(const QString& algorithm);
    [[nodiscard]] bool rememberTrackSpeed() const { return m_rememberTrackSpeed; }
    void setRememberTrackSpeed(bool remember);
    [[nodiscard]] bool eqEnabled() const;
    void setEqEnabled(bool enabled);
    [[nodiscard]] bool eqActive() const;
    [[nodiscard]] double eqPreampDb() const;
    void setEqPreampDb(double preampDb);
    /// Analytically computes and applies the exact anti-clipping preamp across 20 Hz..20 kHz.
    Q_INVOKABLE double autoLevelEqPreamp();
    [[nodiscard]] QString eqPreset() const { return m_eqPreset; }
    [[nodiscard]] QVariantList eqBands() const;
    [[nodiscard]] int eqSoloBand() const;
    void setEqSoloBand(int bandIndex);
    [[nodiscard]] bool autoContinue() const { return m_autoContinue; }
    void setAutoContinue(bool enabled);
    [[nodiscard]] QString error() const { return m_state.error; }
    Q_INVOKABLE void clearError();
    [[nodiscard]] bool shuffle() const { return m_state.shuffle; }
    void setShuffle(bool shuffle);
    [[nodiscard]] int repeatMode() const { return m_state.repeat; }
    void setRepeatMode(int mode);
    [[nodiscard]] QVariantList upNext() const;
    [[nodiscard]] double upNextDurationSeconds() const;
    /// Returns the play-ordered track paths starting with the current track followed by Up Next
    /// (deduplicated by queue index so Repeat All never duplicates tracks), ready to save as a playlist.
    Q_INVOKABLE [[nodiscard]] QStringList queueTrackPaths() const;
    /// The song being heard, for C++ consumers such as the system media controls.
    [[nodiscard]] const Track* currentTrack() const { return current(); }

    /// Plays `row` of the library's current (filtered) list; the rest of the list follows.
    Q_INVOKABLE void playFromLibrary(opus::ui::LibraryModel* library, int row);
    /// Turns shuffle on and starts playback from a random song in the library's current visible list.
    Q_INVOKABLE void playShuffledFromLibrary(opus::ui::LibraryModel* library);
    /// Picks one uniformly random visible song from `library` and starts playing it (Lucky Pick).
    Q_INVOKABLE void playRandomTrackFromLibrary(opus::ui::LibraryModel* library);
    /// Plans and starts an Opus-exclusive beat-matched Auto-Mix DJ set ("steady", "rampup", "cooldown")
    /// from the visible library entries, enabling Smart Crossfade automatically. Returns chosen count.
    Q_INVOKABLE int startAutoMix(opus::ui::LibraryModel* library, const QString& curve = {},
                                 int targetMinutes = 30);
    /// Builds and starts a Discovery Shuffle queue prioritizing unheard (0-play) and least-played
    /// tracks from the visible library with artist diversity. Returns chosen count.
    Q_INVOKABLE int startDiscoveryShuffle(opus::ui::LibraryModel* library, int maxTracks = 50);
    /// Plays (or enqueues) local audio files and folders dropped onto the window (strictly read-only).
    Q_INVOKABLE int playDroppedUrls(const QList<QUrl>& urls, opus::ui::LibraryModel* library = nullptr,
                                    bool enqueueOnly = false);
    /// Tunes into a live HTTP(S) Internet Radio stream through Opus's full 64-bit Hi-Fi DSP chain.
    Q_INVOKABLE void playRadioStream(const QString& url, const QString& stationName = {},
                                     const QString& genre = {}, const QString& proxyUrl = {});
    /// Plays an online audio stream track with full title, artist, cover artwork URL, and duration
    /// metadata through Opus's 64-bit Hi-Fi DSP chain, Beat Orb, and synced lyrics pipeline.
    Q_INVOKABLE void playOnlineTrack(const QString& url, const QString& title, const QString& artist = {},
                                     const QString& coverUrl = {}, double durationSec = 0.0,
                                     const QString& proxyUrl = {}, double hintBpm = 0.0,
                                     const QString& album = {}, const QVariantMap& streamHeaders = {},
                                     const QString& sourcePlatform = {}, bool isLiveHint = false,
                                     bool isPluginManaged = false, double startPosition = 0.0);
    /// Plays a matched local library/downloaded/cached file while keeping an active cloud playlist
    /// queue (Next/Prev and end-of-track advance continue through PluginManager's cloud queue).
    /// Falls back to `fallbackCoverUrl` / metadata if the local file lacks embedded artwork or tags.
    void playLocalTrackInCloudQueue(LibraryModel* library, const QString& localPath,
                                    const QString& fallbackTitle = {}, const QString& fallbackArtist = {},
                                    const QString& fallbackCoverUrl = {}, double fallbackDuration = 0.0,
                                    const QString& fallbackAlbum = {}, const QString& sourcePlatform = {},
                                    bool fromStreamCache = false, double startPosition = 0.0,
                                    bool startPaused = false);
    /// Restores an uncached online track in paused UI state (artwork, title, artist, duration,
    /// saved position) with zero startup network traffic; hitting Play triggers
    /// `deferredOnlinePlayRequested`.
    void prepareDeferredOnlineTrack(const QString& trackKey, const QString& title, const QString& artist,
                                    const QString& coverUrl, double durationSec, double positionSec,
                                    const QString& album, const QString& sourcePlatform);
    /// Called when the background stream cache commits a verified SSD file for the currently playing
    /// online track: extracts waveform and beat grid locally with zero extra HTTP requests.
    Q_INVOKABLE void onOnlineStreamCached(const QString& localPath);
    /// Marks whether an external online playlist/search queue owns Next/Previous navigation.
    void setOnlineQueueActive(bool active);
    [[nodiscard]] int latestGeneration() const noexcept {
        return m_generation.load(std::memory_order_acquire);
    }
    [[nodiscard]] int takePendingLocalSteps() noexcept {
        return m_pendingLocalSteps.exchange(0, std::memory_order_acq_rel);
    }
    /// Extracts the 96-bar waveform scrubber for the active track from a freshly downloaded local file.
    Q_INVOKABLE void loadWaveformFromLocalFile(const QString& localPath);
    /// Synchronously stops playback and releases the audio file handle if `path` is currently open
    /// or pre-queued, so Windows `moveToTrash` / file deletion never hits a sharing violation.
    Q_INVOKABLE void stopIfPlayingPath(const QString& path);
    /// Plays one song directly by its entry index in `library->entries()` (used by CommandPalette).
    Q_INVOKABLE void playLibraryEntry(opus::ui::LibraryModel* library, int entryIndex);
    /// Plays all tracks belonging to one album or artist group directly (for grid hover Play).
    Q_INVOKABLE void playGroup(opus::ui::LibraryModel* library, const QString& kind, const QString& key);
    /// Restores the last played track and position (paused) once the library is populated.
    Q_INVOKABLE void restoreLastSession(opus::ui::LibraryModel* library);
    /// Re-enumerates active WASAPI audio output devices.
    Q_INVOKABLE void refreshOutputDevices();
    /// Asynchronously reads full codec, ReplayGain and tag metadata for File Info panel.
    Q_INVOKABLE void inspectFile(const QString& path, const QString& title, const QString& artist,
                                 const QString& album, const QString& source, const QString& mapper,
                                 double bpm);
    /// Immediately syncs displayed metadata in File Info and active playback queue after an in-app override.
    Q_INVOKABLE void updateInspectedMetadata(const QString& path, const QString& title, const QString& artist,
                                             const QString& album, double bpm);
    /// Immediately syncs displayed cover artwork in active playback queue and re-extracts OKLab accent color.
    Q_INVOKABLE void updateTrackArtwork(const QString& path, const QString& artworkFile,
                                        bool embedded = false);
    /// Runs EBU R128 loudness analysis on the currently inspected file and caches it in library.db.
    Q_INVOKABLE void analyzeInspectedLoudness();
    /// Opens Windows Explorer selecting `path`.
    Q_INVOKABLE void showInExplorer(const QString& path);
    /// Binds a local MV video file (read-only) to the currently playing song.
    Q_INVOKABLE bool bindCustomVideo(const QUrl& fileUrl);
    Q_INVOKABLE void clearCustomVideo();
    Q_INVOKABLE void adjustVideoOffsetMs(int deltaMs);
    /// Appends `row` of the library's current list to the end of the queue (or plays it if idle).
    Q_INVOKABLE void enqueueFromLibrary(opus::ui::LibraryModel* library, int row);
    /// Appends every currently visible song in `library` (up to 500) to the end of Up Next.
    Q_INVOKABLE int enqueueAllFromLibrary(opus::ui::LibraryModel* library);
    /// Inserts `row` of the library's current list right after the current song (or plays it if idle).
    Q_INVOKABLE void playNextFromLibrary(opus::ui::LibraryModel* library, int row);
    /// Jumps to an entry of the current queue (from the Up Next panel).
    Q_INVOKABLE void playQueueEntry(int entry);
    /// Removes an upcoming entry from the current queue (from the Up Next panel).
    Q_INVOKABLE void removeQueueEntry(int entry);
    /// Moves an upcoming entry up (-1) or down (+1) in the play order.
    Q_INVOKABLE void moveQueueEntry(int entry, int delta);
    /// Sorts strictly upcoming queue entries (after the current track) by BPM.
    Q_INVOKABLE void sortUpNextByBpm(bool descending = false);
    /// Shuffles strictly upcoming queue entries in place without changing the current track.
    Q_INVOKABLE void shuffleUpNext();
    /// Reverses strictly upcoming queue entries in place without changing the current track.
    Q_INVOKABLE void reverseUpNext();
    /// Interleaves upcoming queue entries to spread consecutive same-artist tracks apart.
    Q_INVOKABLE void spreadUpNextArtists();
    /// Clears all strictly upcoming queue entries while keeping the current track playing.
    Q_INVOKABLE void clearUpNext();
    /// Removes duplicate file paths from upcoming queue entries (including duplicates of current).
    Q_INVOKABLE void deduplicateUpNext();
    /// Returns metadata maps `{ path, title, artist, duration, bpm }` for current + upcoming tracks.
    Q_INVOKABLE [[nodiscard]] QVariantList queueTrackMetadata() const;
    /// Records one interactive BPM tap and returns `{ bpm, tapCount, stability }`.
    Q_INVOKABLE [[nodiscard]] QVariantMap tapTempo(qint64 timestampMs = 0);
    /// Resets the interactive BPM tap-tempo session.
    Q_INVOKABLE void resetTapTempo();
    /// Persists a user-calibrated single-tempo beat grid (BPM + beat phase in ms) for the current track.
    Q_INVOKABLE void applyManualBeatGrid(double bpm, double offsetMs);
    /// Clears any manual beat override for the current track and restores automatic/chart timing.
    Q_INVOKABLE void clearManualBeatGrid();
    Q_INVOKABLE void togglePlay();
    Q_INVOKABLE void next();
    Q_INVOKABLE void previous();
    Q_INVOKABLE void seek(double seconds);
    /// Sets sleep timer: 0 = off, >0 = countdown minutes, -1 = pause after current track ends.
    Q_INVOKABLE void setSleepTimer(int minutes);
    /// Cycles A-B loop state: off -> set A -> set B (active) -> clear.
    Q_INVOKABLE void toggleLoopAB();
    Q_INVOKABLE void clearLoop();
    /// Jumps straight to the next osu! Kiai climax or loudest chorus drop (40% fallback). Returns target sec.
    Q_INVOKABLE double jumpToChorusPreview();
    /// Live 2-tap Kiai marking: first call pins start at current position, second commits [start, end].
    Q_INVOKABLE void toggleMarkKiai();
    /// Cancels an in-progress Kiai start pin without modifying saved sections.
    Q_INVOKABLE void cancelMarkKiai();
    /// Adds a custom Kiai interval `[startSec, endSec]` for the active track and persists it.
    Q_INVOKABLE void addCustomKiaiInterval(double startSec, double endSec);
    /// Removes the custom Kiai interval starting near `startSec` for the active track.
    Q_INVOKABLE void removeCustomKiaiInterval(double startSec);
    /// Clears all custom Kiai intervals for the active track, falling back to beatmap / auto Kiai.
    Q_INVOKABLE void clearCustomKiaiIntervals();
    /// Promotes the active A-B loop range `[loopA, loopB]` to a saved custom Kiai section.
    Q_INVOKABLE void addLoopAsKiai();
    /// Pure deterministic helper for chorus/Kiai drop selection (unit-tested).
    [[nodiscard]] static double
    pickChorusPreviewSeconds(double duration, double currentPos,
                             const std::vector<std::pair<double, double>>& kiaiIntervals,
                             const std::vector<double>& waveform);
    /// Pure deterministic auto-Kiai climax detector for normal local/online tracks from 96-bar waveform.
    [[nodiscard]] static std::vector<std::pair<double, double>>
    detectAutoKiaiIntervals(double duration, const std::vector<double>& waveform);
    Q_INVOKABLE void setEqBandGain(int index, double gainDb);
    Q_INVOKABLE void setEqBandParams(int index, const QString& type, double frequencyHz, double q,
                                     double gainDb);
    /// Enables or bypasses an individual parametric EQ band without losing its frequency/Q/gain.
    Q_INVOKABLE void setEqBandEnabled(int index, bool enabled);
    Q_INVOKABLE void applyEqPreset(const QString& preset);
    /// Searches both built-in AutoEQ presets and the cached open-source OPRA headphone/IEM catalog.
    Q_INVOKABLE [[nodiscard]] QVariantList searchHeadphonePresets(const QString& query = {}) const;
    /// Applies a built-in or OPRA headphone PEQ profile by ID.
    Q_INVOKABLE bool applyHeadphonePreset(const QString& id);
    /// Lazily loads any previously cached OPRA JSONL file off the UI thread (zero startup cost).
    Q_INVOKABLE void ensureOpraCatalogLoaded();
    /// Explicitly downloads & caches the community OPRA database_v1.jsonl (CC BY-SA 4.0) on user click.
    Q_INVOKABLE void syncOpraCatalog();
    [[nodiscard]] int opraProfileCount() const;
    [[nodiscard]] bool opraSyncing() const { return m_opraSyncing; }
    [[nodiscard]] QString opraStatus() const { return m_opraStatus; }
    Q_INVOKABLE void resetEq();
    Q_INVOKABLE bool importEqualizerApo(const QString& text);
    /// Exports active EQ bands & preamp as a shareable Equalizer APO / AutoEq text preset.
    Q_INVOKABLE [[nodiscard]] QString exportEqualizerApo() const;
    Q_INVOKABLE [[nodiscard]] QVariantList eqCurvePoints(int count) const;

signals:
    void stateChanged();
    void trackChanged();
    void positionChanged();
    void volumeChanged();
    void speedChanged();
    void eqChanged();
    void opraCatalogChanged();
    void modesChanged();
    void upNextChanged();
    void queueEnded();
    void onlineNextRequested();
    void onlinePreviousRequested();
    void outputChanged();
    void spatialChanged();
    void convolverChanged();
    void spectrumChanged();
    void trackWaveformChanged();
    void spectrumEnabledChanged();
    void meterChanged();
    void videoBackdropEnabledChanged();
    void storyboardEnabledChanged();
    void coverAccentChanged();
    void kiaiChanged();
    void beatTimingPointsChanged();
    void hitsoundChanged();
    void sleepTimerChanged();
    void loopChanged();
    void clipExportChanged();
    void inspectedFileChanged();
    void abxStateChanged();
    /// Emitted when an HTTP(S) stream fails to open or aborts mid-playback with an I/O error.
    void streamOpenFailed(const QString& url, const QString& error);
    /// Emitted whenever playback starts from a non-plugin source (Radio/Podcast/Network/Local)
    /// so PluginManager clears any stale online queue and cancels in-flight stream resolves.
    void externalPlaybackStarted(bool isPluginOnlineTrack);
    void deferredOnlinePlayRequested(double startPositionSeconds);

private:
    friend class PlaybackEngine;
    void apply(const State& state);
    void pushEqToEngine();
    void pushSpatialToEngine();
    void clearOnlinePlaybackState(bool emitExternal = true);
    void pushConvolverToEngine();
    void applyAbxAudioChoice();
    void restoreAbxAudioState();
    void updateCoverAccentAsync();
    void updateKiaiIntervalsAsync(bool emitCompanionTrackChanged = true);
    void rebuildEffectiveKiaiIntervals();
    [[nodiscard]] QString kiaiStorageKey() const;
    void updateTrackWaveformAsync();
    std::shared_ptr<std::atomic_bool> resetStreamOpenCancel();
    [[nodiscard]] const Track* current() const;

    QThread m_thread;
    PlaybackEngine* m_engine = nullptr;
    std::vector<Track> m_queue;
    State m_state;
    double m_volume = 0.8;
    double m_speed = 1.0;
    double m_pitchSemitones = 0.0;
    bool m_preservePitch = false;
    QString m_stretchAlgorithm = QStringLiteral("rubberband");
    bool m_rememberTrackSpeed = false;
    bool m_restoringTrackSpeed = false;
    std::unique_ptr<audio::EqSettings> m_eqSettings;
    QString m_eqPreset = QStringLiteral("flat");
    QVariantList m_outputDevices;
    QString m_outputDeviceId;
    bool m_dualOutputEnabled = false;
    QString m_secondaryOutputDeviceId;
    double m_secondaryVolume = 1.0;
    int m_secondaryDelayMs = 0;
    bool m_exclusiveMode = false;
    int m_bufferMs = 40;
    int m_targetSampleRate = 0;
    QString m_dsdMode = QStringLiteral("off");
    QString m_ditherMode = QStringLiteral("off");
    int m_ditherBits = 0;
    double m_crossfadeSeconds = 0.0;
    bool m_smartCrossfade = false;
    bool m_autoContinue = false;
    QString m_replayGainMode = QStringLiteral("off");
    double m_replayGainTargetLufs = -18.0;
    double m_limiterCeilingDb = -1.0;
    QString m_crossfeedPreset = QStringLiteral("off");
    double m_balance = 0.0;
    bool m_monoDownmix = false;
    bool m_swapChannels = false;
    double m_stereoWidth = 1.0;
    bool m_vocalRemover = false;
    double m_vocalReduction = 0.0;
    QString m_nightDynamics = QStringLiteral("off");
    double m_tubeWarmth = 0.0;
    QString m_monitorMode = QStringLiteral("stereo");
    int m_monoBassHz = 0;
    double m_channelDelayMs = 0.0;
    bool m_loudnessCompensation = false;
    QString m_silenceSkipMode = QStringLiteral("off");
    bool m_subsonicFilter = false;
    double m_tiltDb = 0.0;
    double m_channelTrimDb = 0.0;
    bool m_cdDeEmphasis = false;
    bool m_convolverEnabled = false;
    QString m_convolverIrPath;
    double m_convolverWetMix = 1.0;
    bool m_spectrumEnabled = true;
    bool m_videoBackdropEnabled = true;
    bool m_storyboardEnabled = true;
    QVariantList m_spectrum;
    QVariantList m_oscilloscope;
    QVariantList m_trackWaveform;
    std::uint64_t m_waveformGeneration = 0;
    std::shared_ptr<std::atomic_bool> m_waveformCancel;
    QHash<QString, QVariantList> m_waveformCache;
    double m_meterLeftPeak = 0.0;
    double m_meterRightPeak = 0.0;
    double m_meterLeftRms = 0.0;
    double m_meterRightRms = 0.0;
    double m_meterPeakDb = -60.0;
    double m_meterCorrelation = 0.0;
    double m_meterCrestDb = 0.0;
    QColor m_coverAccent;
    std::uint64_t m_accentGeneration = 0;
    QPointer<QNetworkAccessManager> m_accentNam;
    QPointer<QNetworkReply> m_accentReply;
    QHash<QString, QColor> m_remoteAccentCache;
    std::vector<std::pair<double, double>> m_kiaiIntervals;
    std::vector<std::pair<double, double>> m_chartKiaiIntervals;
    QString m_kiaiSource;
    double m_kiaiMarkStart = -1.0;
    QString m_canonicalOnlineTrackKey;
    bool m_kiaiActive = false;
    std::uint64_t m_kiaiGeneration = 0;
    QVariantList m_beatTimingPoints;
    bool m_hasManualBeatOverride = false;
    bool m_onlineQueueActive = false;
    bool m_deferredOnlineTrack = false;
    bool m_deferredOnlineResolving = false;
    double m_deferredOnlinePosition = 0.0;
    double m_pendingSeekOnStreamReady = -1.0;
    int m_pendingSeekGeneration = -1;
    QString m_onlineMvTrackPath;
    QString m_onlineMvPath;
    bool m_buffering = false;
    QString m_sourcePlatform;
    bool m_isOnlineStreamCached = false;
    std::shared_ptr<std::atomic_bool> m_streamOpenCancel;
    QPointer<LibraryModel> m_companionLibrary;
    QString m_companionSource;
    QString m_companionAudioPath;
    QString m_companionVideoPath;
    int m_companionVideoOffsetMs = 0;
    QString m_companionStoryboardPath;
    int m_companionStoryboardOffsetMs = 0;
    struct CompanionAlignEntry {
        bool reliable = false;
        double offsetMs = 0.0;
    };
    QHash<QString, CompanionAlignEntry> m_companionAlignCache;
    std::shared_ptr<std::atomic_bool> m_beatTimingCancel;
    QHash<QString, QVariantList> m_beatTimingCache;
    QString m_streamHttpProxyUrl;
    bool m_hasHitsounds = false;
    bool m_hasBeatmapHitsoundSamples = false;
    bool m_hitsoundEnabled = false;
    bool m_hitsoundUseBeatmapSamples = true;
    double m_hitsoundGain = 0.35;
    QTimer m_sleepTimer;
    QTimer m_deviceChangeDebounce;
    bool m_pendingDefaultDeviceChange = false;
    std::unique_ptr<void, void (*)(void*)> m_deviceWatcher{nullptr, [](void*) {}};
    int m_sleepTimerRemaining = 0;
    bool m_sleepAfterTrack = false;
    double m_loopA = -1.0;
    double m_loopB = -1.0;
    bool m_loopAutoStep = false;
    double m_loopStepIncrement = 0.05;
    double m_loopStepTargetSpeed = 1.0;
    int m_loopPassCount = 0;
    bool m_loopWrapping = false;
    bool m_exportingClip = false;
    QString m_clipExportStatus;
    QString m_lastTrackPath;
    double m_lastPosition = 0.0;
    bool m_sessionRestored = false;
    QVariantMap m_inspectedFile;
    bool m_inspectingFile = false;
    bool m_analyzingInspectedLoudness = false;
    std::uint64_t m_inspectGeneration = 0;
    std::unique_ptr<audio::AbxSession> m_abxSession;
    std::shared_ptr<std::vector<audio::OpraHeadphoneProfile>> m_opraCatalog;
    bool m_opraCacheChecked = false;
    bool m_opraSyncing = false;
    QString m_opraStatus;
    std::unique_ptr<audio::PlaybackClock> m_clock;
    std::unique_ptr<audio::ClockSmoother> m_clockSmoother;
    std::unique_ptr<library::TapTempo> m_tapTempo;
    QString m_abxMode = QStringLiteral("stretch");
    QString m_abxChoice = QStringLiteral("X");
    bool m_abxOverrideActive = false;
    std::atomic_int m_generation{0}; ///< Bumped for every new queue; stale snapshots & opens are dropped.
    std::atomic_int m_pendingLocalSteps{
        0};                             ///< Coalesces rapid local Next/Prev clicks so skipping never stalls.
    std::uint64_t m_pendingSeekSeq = 0; ///< Latest UI seek request; suppresses stale pre-seek snapshots.
    std::uint64_t m_uiClockSeq = 0; ///< Monotonic UI-side clock tag (bit 63 set, never collides with engine).
};

} // namespace opus::ui
