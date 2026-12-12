// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/Player.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>

namespace opus::audio {

namespace {
constexpr double kRingSeconds = 0.5;
constexpr double kNetworkRingSeconds = 3.0; // absorb Wi-Fi / CDN jitter on HTTP(S) streams
constexpr std::size_t kChunkFrames = 2048;
constexpr std::size_t kMarkerCapacity = 64;
constexpr std::size_t kSegmentCapacity = 256;
constexpr double kVolumeRampSeconds = 0.010; // 10 ms: inaudible as a fade, removes clicks
constexpr auto kFadeOutTimeout = std::chrono::milliseconds(200);

/// Builds an audiophile-ordered list of fallback sample rates when a DAC rejects the preferred
/// rate in WASAPI Exclusive mode (e.g. a 192 kHz FLAC on a 96/48 kHz DAC). Prefers same-family
/// integer divisors first (`192 -> 96 -> 48`, `176.4 -> 88.2 -> 44.1`) for clean linear-phase
/// decimation, then same-family multiples, then cross-family standard rates.
std::vector<int> exclusiveFallbackRates(int sourceRate, int triedRate) {
    static constexpr std::array<int, 3> kFamily44{44100, 88200, 176400};
    static constexpr std::array<int, 3> kFamily48{48000, 96000, 192000};
    const bool is44Family =
        (sourceRate > 0) && (sourceRate % 44100 == 0 || sourceRate % 22050 == 0 || sourceRate % 11025 == 0);
    const auto& primary = is44Family ? kFamily44 : kFamily48;
    const auto& secondary = is44Family ? kFamily48 : kFamily44;

    std::vector<int> out;
    out.reserve(6);
    auto pushUnique = [&](int r) {
        if (r != triedRate && std::find(out.begin(), out.end(), r) == out.end()) {
            out.push_back(r);
        }
    };
    // 1. Same family <= sourceRate, highest first (exact 2:1 / 4:1 integer decimation).
    for (auto it = primary.rbegin(); it != primary.rend(); ++it) {
        if (*it <= sourceRate) {
            pushUnique(*it);
        }
    }
    // 2. Same family > sourceRate, lowest first (for low-rate sources like 22.05 / 24 kHz).
    for (int r : primary) {
        if (r > sourceRate) {
            pushUnique(r);
        }
    }
    // 3. Cross-family standard rates, highest first.
    for (auto it = secondary.rbegin(); it != secondary.rend(); ++it) {
        pushUnique(*it);
    }
    return out;
}
} // namespace

/// Wait-free secondary output mirror (e.g. headphones + speakers simultaneous playback).
///
/// The primary real-time thread pushes rendered float frames into a lock-free SPSC ring buffer
/// (`push()`, zero locks, zero allocations). The secondary device's own real-time thread pulls from
/// that ring through a PI clock-drift controller and 4-point Catmull-Rom cubic Hermite interpolator
/// so two devices with independent hardware crystals stay phase-locked indefinitely without underruns
/// or overflows, while supporting live independent volume and acoustic delay compensation.
class Player::SecondaryMirror final : public RenderSource {
public:
    static constexpr int kMaxChannels = 8;
    static constexpr double kMinFloorSeconds = 0.008;   // 8 ms minimum floor above empty
    static constexpr double kRingCapacitySeconds = 1.5; // holds up to 300 ms delay + large Exclusive bursts

    SecondaryMirror(std::unique_ptr<AudioOutput> output, int inputRate, int outputRate, int channels,
                    double primaryBufSec, double secondaryBufSec, bool exclusivePrimary,
                    const std::atomic<double>& targetVolume, const std::atomic<int>& targetDelayMs,
                    const std::atomic_bool& silent)
        : m_output(std::move(output))
        , m_inputRate(std::max(8000, inputRate))
        , m_outputRate(std::max(8000, outputRate))
        , m_channels(std::clamp(channels, 1, kMaxChannels))
        , m_primaryBufSec(std::max(0.0, primaryBufSec))
        , m_secondaryBufSec(std::max(0.0, secondaryBufSec))
        , m_ring(static_cast<std::size_t>(kRingCapacitySeconds * std::max(8000, inputRate)) *
                 static_cast<std::size_t>(std::clamp(channels, 1, kMaxChannels)))
        , m_targetVolume(targetVolume)
        , m_targetDelayMs(targetDelayMs)
        , m_silent(silent) {
        const double initBurstSec = exclusivePrimary ? std::max(0.020, m_primaryBufSec) : 0.010;
        m_primaryBurstFrames.store(
            static_cast<std::size_t>(std::max(64.0, initBurstSec * static_cast<double>(m_inputRate))),
            std::memory_order_relaxed);
    }

    ~SecondaryMirror() override { stop(); }

    void reset() {
        m_ring.reset();
        m_primed = false;
        m_currentVolume = 0.0;
        m_frac = 0.0;
        m_filteredErr = 0.0;
        m_integralErr = 0.0;
        m_lastDelayMs = m_targetDelayMs.load(std::memory_order_relaxed);
        m_h0.fill(0.0f);
        m_h1.fill(0.0f);
        m_h2.fill(0.0f);
        m_h3.fill(0.0f);
    }

    [[nodiscard]] Result<void> start() { return m_output->start(*this); }
    void stop() {
        if (m_output) {
            m_output->stop();
        }
    }
    void close() {
        if (m_output) {
            m_output->close();
        }
    }

    [[nodiscard]] std::string deviceName() const { return m_output ? m_output->deviceName() : std::string{}; }
    [[nodiscard]] std::uint64_t underruns() const noexcept {
        return m_underruns.load(std::memory_order_relaxed);
    }

    /// Wait-free push from primary's audio-rt thread. Never blocks or allocates.
    void push(std::span<const float> interleaved) noexcept {
        if (interleaved.empty()) {
            return;
        }
        const std::size_t pushedFrames = interleaved.size() / static_cast<std::size_t>(m_channels);
        if (pushedFrames >= 64) {
            // Track primary's actual callback burst size (e.g. ~10 ms in Shared mode vs
            // 40/80/160 ms in Exclusive mode) so the mirror cushion adapts automatically.
            m_primaryBurstFrames.store(pushedFrames, std::memory_order_relaxed);
        }
        (void)m_ring.write(interleaved);
    }

    /// [thread: secondary audio-rt]
    void render(std::span<float> out) noexcept override {
        const auto ch = static_cast<std::size_t>(m_channels);
        const std::size_t frames = out.size() / ch;
        if (frames == 0) {
            return;
        }
        const double inRate = static_cast<double>(m_inputRate);
        const double burst =
            std::max<double>(64.0, static_cast<double>(m_primaryBurstFrames.load(std::memory_order_relaxed)));
        // Safe sawtooth floor: guarantees the trough just before primary's next burst never hits 0,
        // even when primary runs in 40-160 ms WASAPI Exclusive event mode.
        const double minFloor = std::max(kMinFloorSeconds * inRate, 0.25 * burst);
        const double safeAvg = minFloor + 0.5 * burst;
        // Exact acoustic auto-alignment: W - S_write = primaryBuf - secondaryBuf puts both devices
        // at 0.0 ms relative offset when primaryBuf >= secondaryBuf + safeAvg.
        const double autoAlignAvg = std::max(0.0, (m_primaryBufSec - m_secondaryBufSec) * inRate);
        const double baseAvg = std::max(safeAvg, autoAlignAvg);

        const int delayMs = std::clamp(m_targetDelayMs.load(std::memory_order_relaxed), -50, 300);
        const double targetAvg = std::max(safeAvg, baseAvg + (static_cast<double>(delayMs) * 0.001) * inRate);
        const double peakTarget = targetAvg + 0.5 * burst;
        const bool delayChanged = (delayMs != m_lastDelayMs);
        m_lastDelayMs = delayMs;

        std::size_t readableFrames = m_ring.readable() / ch;

        // Wait for initial prefill up to the sawtooth peak so the very first burst interval is covered.
        if (!m_primed) {
            if (static_cast<double>(readableFrames) < peakTarget + 4.0) {
                std::fill(out.begin(), out.end(), 0.0f);
                return;
            }
            // Only trim genuinely stale backlog (e.g. primary ran ahead during startup), keeping a full
            // burst of headroom so Exclusive mode never starves on its first cycle.
            const double trimThreshold = peakTarget + std::max(0.020 * inRate, 0.5 * burst);
            if (static_cast<double>(readableFrames) > trimThreshold) {
                const auto excess = static_cast<std::size_t>(
                    std::max(0.0, static_cast<double>(readableFrames) - peakTarget - 4.0));
                if (excess > 0) {
                    m_ring.skip(excess * ch);
                    readableFrames -= excess;
                }
            }
            if (!primeHistory()) {
                std::fill(out.begin(), out.end(), 0.0f);
                return;
            }
            m_primed = true;
            m_currentVolume = 0.0; // smooth 10 ms fade-in
            m_frac = 0.0;
            m_filteredErr = 0.0;
            m_integralErr = 0.0;
            readableFrames = m_ring.readable() / ch;
        }

        // Large excursion guard (user moved delay slider or OS sleep/wake burst).
        const double errFrames = static_cast<double>(readableFrames) - targetAvg;
        const double highLimit = delayChanged ? std::max(0.040 * inRate, burst + 512.0)
                                              : std::max(0.180 * inRate, 2.5 * burst + 4096.0);
        if (errFrames > highLimit) {
            // Trim back to the sawtooth peak (never below one primary burst).
            const auto drop = static_cast<std::size_t>(
                std::max(0.0, static_cast<double>(readableFrames) - peakTarget - 4.0));
            if (drop > 0) {
                m_ring.skip(drop * ch);
            }
            (void)primeHistory();
            m_frac = 0.0;
            m_filteredErr = 0.0;
            m_integralErr = 0.0;
            m_currentVolume = 0.0;
        } else if (delayChanged && errFrames < -std::max(0.040 * inRate, 0.5 * burst + 512.0)) {
            // User increased delay significantly: briefly re-prime to reach the new target delay.
            m_primed = false;
            m_currentVolume = 0.0;
            std::fill(out.begin(), out.end(), 0.0f);
            return;
        }

        // PI clock-drift controller: slow low-pass averages out Exclusive burst sawtooth ripple while
        // smoothly locking independent hardware crystals within +/-0.4% (typically +/-50 ppm).
        m_filteredErr += 0.015 * (errFrames - m_filteredErr);
        const double dt = static_cast<double>(frames) / static_cast<double>(m_outputRate);
        const double errSec = m_filteredErr / inRate;
        m_integralErr = std::clamp(m_integralErr + errSec * 0.12 * dt, -0.0025, 0.0025);
        const double prop = errSec * 0.22;
        const double corr = std::clamp(prop + m_integralErr, -0.004, 0.004);
        const double nominalRatio = inRate / static_cast<double>(m_outputRate);
        const double step = nominalRatio * (1.0 + corr);

        const double targetVol = std::clamp(m_targetVolume.load(std::memory_order_relaxed), 0.0, 1.0);
        const double volStep = 1.0 / (kVolumeRampSeconds * static_cast<double>(m_outputRate));

        bool starved = false;
        std::size_t f = 0;
        for (; f < frames; ++f) {
            if (m_currentVolume != targetVol) {
                m_currentVolume = m_currentVolume < targetVol
                                      ? std::min(targetVol, m_currentVolume + volStep)
                                      : std::max(targetVol, m_currentVolume - volStep);
            }
            const float gain = static_cast<float>(m_currentVolume);
            const float t = static_cast<float>(m_frac);
            float* dst = out.data() + f * ch;
            for (std::size_t c = 0; c < ch; ++c) {
                const float y0 = m_h0[c];
                const float y1 = m_h1[c];
                const float y2 = m_h2[c];
                const float y3 = m_h3[c];
                const float c0 = y1;
                const float c1 = 0.5f * (y2 - y0);
                const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
                const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
                dst[c] = (((c3 * t + c2) * t + c1) * t + c0) * gain;
            }

            m_frac += step;
            while (m_frac >= 1.0) {
                if (!advanceOneFrame()) {
                    starved = true;
                    break;
                }
                m_frac -= 1.0;
            }
            if (starved) {
                ++f;
                break;
            }
        }
        if (starved) {
            std::fill(out.begin() + static_cast<std::ptrdiff_t>(f * ch), out.end(), 0.0f);
            m_underruns.fetch_add(1, std::memory_order_relaxed);
            m_primed = false;
            m_currentVolume = 0.0;
        }
        if (m_silent.load(std::memory_order_relaxed)) {
            std::fill(out.begin(), out.end(), 0.0f);
        }
    }

private:
    bool readOneFrame(std::array<float, kMaxChannels>& dst) noexcept {
        const auto ch = static_cast<std::size_t>(m_channels);
        if (m_ring.readable() < ch) {
            return false;
        }
        (void)m_ring.read(std::span<float>(dst.data(), ch));
        return true;
    }

    bool primeHistory() noexcept {
        return readOneFrame(m_h0) && readOneFrame(m_h1) && readOneFrame(m_h2) && readOneFrame(m_h3);
    }

    bool advanceOneFrame() noexcept {
        std::array<float, kMaxChannels> next{};
        if (!readOneFrame(next)) {
            return false;
        }
        m_h0 = m_h1;
        m_h1 = m_h2;
        m_h2 = m_h3;
        m_h3 = next;
        return true;
    }

    std::unique_ptr<AudioOutput> m_output;
    int m_inputRate = 48000;
    int m_outputRate = 48000;
    int m_channels = 2;
    double m_primaryBufSec = 0.0;
    double m_secondaryBufSec = 0.0;
    core::SpscRingBuffer<float> m_ring;
    const std::atomic<double>& m_targetVolume;
    const std::atomic<int>& m_targetDelayMs;
    const std::atomic_bool& m_silent;
    std::atomic<std::size_t> m_primaryBurstFrames{512};
    std::atomic<std::uint64_t> m_underruns{0};

    // Secondary RT thread state only.
    bool m_primed = false;
    double m_currentVolume = 0.0;
    double m_frac = 0.0;
    double m_filteredErr = 0.0;
    double m_integralErr = 0.0;
    int m_lastDelayMs = 0;
    std::array<float, kMaxChannels> m_h0{};
    std::array<float, kMaxChannels> m_h1{};
    std::array<float, kMaxChannels> m_h2{};
    std::array<float, kMaxChannels> m_h3{};
};

Player::Player(std::unique_ptr<AudioOutput> output, PlayerOptions options)
    : m_output(std::move(output))
    , m_secondaryVolume(std::clamp(options.secondaryVolume, 0.0, 1.0))
    , m_secondaryDelayMs(std::clamp(options.secondaryDelayMs, -50, 300))
    , m_options(std::move(options)) {}

Player::~Player() {
    stop();
}

// ---- UI thread -------------------------------------------------------------------------------

Result<void> Player::open(const std::filesystem::path& path) {
    stop();
    if (m_mirror) {
        m_mirror->close();
        m_mirror.reset();
    }
    m_secondaryError.clear();
    const std::u8string u8 = path.u8string();
    const std::string utf8(reinterpret_cast<const char*>(u8.data()), u8.size());
    const bool isNetworkStream = Decoder::isStreamUrl(utf8);
    StreamOpenOptions streamOpts;
    if (isNetworkStream) {
        streamOpts.httpProxy = m_options.httpProxyUrl;
        streamOpts.headers = m_options.streamHeaders;
        streamOpts.isLiveHint = m_options.streamLiveHint;
        streamOpts.cancelFlag = m_openCancelFlag;
    }
    auto decoder = isNetworkStream ? Decoder::openUrl(utf8, streamOpts) : Decoder::open(path);
    if (!decoder) {
        return tl::unexpected(decoder.error());
    }
    m_isLiveStream = (*decoder)->isLiveStream();
    {
        const std::lock_guard lock(m_streamMetaMutex);
        m_liveStreamTitle = (*decoder)->streamTitle();
        m_lastDecodeError.clear();
        m_streamMetaTick = 0;
    }
    const SourceFormat format = (*decoder)->format();
    m_channels = format.channels;
    m_sampleRate = format.sampleRate;
    m_dsdActive = (m_options.mode == ShareMode::Exclusive && m_options.dsdOutputMode != DsdRate::Off);
    if (m_dsdActive) {
        m_outputSampleRate = DsdModulator::dopPcmRateFor(m_options.dsdOutputMode);
    } else if (m_options.targetSampleRate == -2) {
        m_outputSampleRate = std::min(192000, std::max(format.sampleRate, format.sampleRate * 2));
    } else if (m_options.targetSampleRate >= 44100 && m_options.targetSampleRate <= 384000) {
        m_outputSampleRate = m_options.targetSampleRate;
    } else {
        m_outputSampleRate = format.sampleRate;
    }
    {
        const std::lock_guard lock(m_tracksMutex);
        m_tracks.clear();
        m_tracks.push_back({path, format, (*decoder)->durationFrames()});
        m_claimedTracks = 1;
    }
    m_decoder = std::move(*decoder);
    m_decodingTrack = 0;
    m_decodePosition = 0;
    m_resume = {};
    m_resampler.reset(); // built for the format of the stream, on first use
    m_stretcher.reset();
    m_eq.reset();
    m_upsampler.reset();
    m_limiter.reset();
    m_dsdModulator = m_dsdActive
                         ? std::make_unique<DsdModulator>(m_sampleRate, m_channels, m_options.dsdOutputMode)
                         : nullptr;
    m_hdcdProcessor = (m_options.hdcdDecode && HdcdProcessor::isEligible(format))
                          ? std::make_unique<HdcdProcessor>(format.sampleRate, format.channels)
                          : nullptr;
    m_hdcdDetected.store(false, std::memory_order_relaxed);
    m_chainActive = false;
    m_speedActive = false;
    m_eqActive = false;
    m_upsampleActive = false;
    m_rgActive = false;
    m_rgLinear = 1.0;
    const auto channels = static_cast<std::size_t>(format.channels);
    auto makeOutputOptions = [&](ShareMode mode, int rate) {
        return OutputOptions{.mode = mode,
                             .deviceId = m_options.deviceId,
                             .sampleRate = rate,
                             .channels = format.channels,
                             .sourceBits = m_dsdActive ? 24 : (format.lossless ? format.bitsPerSample : 0),
                             .sourceIsFloat = m_dsdActive ? false : format.floatingPoint,
                             .bufferMilliseconds = m_options.bufferMilliseconds};
    };

    m_activeShareMode = m_options.mode;
    Result<void> opened = m_output->open(makeOutputOptions(m_options.mode, m_outputSampleRate));
    if (!opened && m_options.mode == ShareMode::Exclusive) {
        const ErrorCode errCode = opened.error().code;
        if (errCode == ErrorCode::Unsupported && !m_dsdActive) {
            for (const int fallbackRate : exclusiveFallbackRates(format.sampleRate, m_outputSampleRate)) {
                auto retry = m_output->open(makeOutputOptions(ShareMode::Exclusive, fallbackRate));
                if (retry) {
                    m_outputSampleRate = fallbackRate;
                    m_activeShareMode = ShareMode::Exclusive;
                    opened = {};
                    break;
                }
            }
        }
        if (!opened && (errCode == ErrorCode::Unsupported || errCode == ErrorCode::DeviceUnavailable)) {
            // Device rejected Exclusive mode across all rates (e.g. mono track / BT headset) or
            // is temporarily held by another app (AUDCLNT_E_DEVICE_IN_USE): fall back cleanly to
            // Shared mode so playback continues instead of failing or skipping.
            if (m_dsdActive) {
                m_dsdActive = false;
                m_dsdModulator.reset();
                m_outputSampleRate = format.sampleRate;
            }
            auto sharedTry = m_output->open(makeOutputOptions(ShareMode::Shared, m_outputSampleRate));
            if (sharedTry) {
                m_activeShareMode = ShareMode::Shared;
                opened = {};
            } else {
                opened = sharedTry;
                m_activeShareMode = ShareMode::Shared;
            }
        }
    }
    if (!opened && opened.error().code == ErrorCode::Unsupported && m_activeShareMode == ShareMode::Shared) {
        // Windows Shared AUTOCONVERTPCM can still reject extreme rates (e.g. 384 kHz DXD or
        // exotic 7350 Hz): resample via our 64-bit soxr VHQ engine to a standard rate.
        for (const int fallbackRate : exclusiveFallbackRates(format.sampleRate, m_outputSampleRate)) {
            if (fallbackRate > 96000) {
                continue;
            }
            auto retry = m_output->open(makeOutputOptions(ShareMode::Shared, fallbackRate));
            if (retry) {
                m_outputSampleRate = fallbackRate;
                m_activeShareMode = ShareMode::Shared;
                opened = {};
                break;
            }
        }
    }
    if (!opened) {
        return opened;
    }

    // Optional simultaneous secondary output mirror (e.g. headphones + speakers).
    // Always fail-open: if the secondary device is unavailable or rejected, primary playback continues.
    if (!m_options.secondaryDeviceId.empty()) {
        if (m_dsdActive) {
            m_secondaryError = "Dual output is unavailable during DSD DoP playback";
        } else if (!m_options.deviceId.empty() && m_options.deviceId == m_options.secondaryDeviceId) {
            m_secondaryError = "Secondary device is the same as the primary device";
        } else if (m_channels > SecondaryMirror::kMaxChannels) {
            m_secondaryError = "Unsupported channel count for dual output";
        } else {
            auto secOut = m_secondaryFactory ? m_secondaryFactory() : AudioOutput::createDefault();
            if (secOut) {
                int secRate = m_outputSampleRate;
                auto makeSecOpts = [&](int rate) {
                    return OutputOptions{.mode = ShareMode::Shared,
                                         .deviceId = m_options.secondaryDeviceId,
                                         .sampleRate = rate,
                                         .channels = format.channels,
                                         .sourceBits = 0,
                                         .sourceIsFloat = true,
                                         // Request minimum Windows Shared engine period (~10-20 ms) so
                                         // the secondary device stays aligned with primary without extra
                                         // driver buffering lag.
                                         .bufferMilliseconds = 0};
                };
                Result<void> secOpened = secOut->open(makeSecOpts(secRate));
                if (!secOpened && secOpened.error().code == ErrorCode::Unsupported) {
                    for (const int fallbackRate : exclusiveFallbackRates(m_outputSampleRate, secRate)) {
                        if (fallbackRate > 96000) {
                            continue;
                        }
                        auto retry = secOut->open(makeSecOpts(fallbackRate));
                        if (retry) {
                            secRate = fallbackRate;
                            secOpened = {};
                            break;
                        }
                    }
                }
                if (secOpened) {
                    const double priBufSec = m_output->bufferLatencySeconds();
                    const double secBufSec = secOut->bufferLatencySeconds();
                    m_mirror = std::make_unique<SecondaryMirror>(
                        std::move(secOut), m_outputSampleRate, secRate, format.channels, priBufSec, secBufSec,
                        m_activeShareMode == ShareMode::Exclusive, m_secondaryVolume, m_secondaryDelayMs,
                        m_silent);
                } else {
                    m_secondaryError = secOpened.error().message;
                }
            }
        }
    }

    const double ringSeconds = isNetworkStream ? kNetworkRingSeconds : kRingSeconds;
    m_ring = std::make_unique<core::SpscRingBuffer<float>>(
        static_cast<std::size_t>(ringSeconds * m_outputSampleRate) * channels);
    m_markers = std::make_unique<core::SpscRingBuffer<Marker>>(kMarkerCapacity);
    m_heard = std::make_unique<core::SpscRingBuffer<Segment>>(kSegmentCapacity);
    return {};
}

void Player::enqueue(const std::filesystem::path& path) {
    const std::lock_guard lock(m_tracksMutex);
    m_tracks.push_back({path, {}, -1});
}

int Player::claimedTracks() const {
    const std::lock_guard lock(m_tracksMutex);
    return m_claimedTracks;
}

bool Player::replaceUpcoming(int keep, const std::vector<std::filesystem::path>& paths) {
    const std::lock_guard lock(m_tracksMutex);
    if (keep < m_claimedTracks || keep > static_cast<int>(m_tracks.size())) {
        return false;
    }
    m_tracks.resize(static_cast<std::size_t>(keep));
    for (const auto& path : paths) {
        m_tracks.push_back({path, {}, -1});
    }
    return true;
}

Result<void> Player::play() {
    if (!m_ring) {
        return makeError(ErrorCode::InvalidArgument, "play() before open()");
    }
    if (m_started) {
        return {};
    }
    // Neither the processing nor the real-time thread runs here, so every queue and every
    // counter they own can be reset from this side.
    m_ring->reset();
    m_markers->reset();
    m_heard->reset();
    m_segments.clear();
    m_framesWritten = 0;
    m_ringConsumed = 0;
    m_deviceFrames = 0;
    const std::uint32_t generation = m_seekGeneration.load();
    m_seekGenerationDone = generation;
    m_seekGenerationRendered = generation;
    m_seekHandled.store(generation);
    m_heardSeekGeneration = m_requestedGeneration;
    m_currentVolume = 0.0;
    m_discarding = false;
    m_resync = false;
    m_segmentStart = {0, m_resume.frame, m_resume.track, 0, 1.0};
    m_decodeDone.store(false);
    m_stopRequested.store(false);
    m_fadedOut.store(false);

    m_processing.store(true);
    m_processThread = std::thread([this, start = m_resume] { processLoop(start); });
    // Let the processing thread get ahead before the device starts pulling (bounded so a stalled
    // HTTP stream never deadlocks the playback/shutdown thread).
    const auto prefillDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(600);
    while (m_ring->readable() < m_ring->capacity() / 4 && !m_decodeDone.load(std::memory_order_acquire) &&
           m_processing.load(std::memory_order_acquire) &&
           std::chrono::steady_clock::now() < prefillDeadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (m_mirror) {
        m_mirror->reset();
        if (auto secStarted = m_mirror->start(); !secStarted) {
            m_secondaryError = secStarted.error().message;
            m_mirror->close();
            m_mirror.reset();
        }
    }
    if (auto started = m_output->start(*this); !started) {
        if (m_mirror) {
            m_mirror->stop();
        }
        m_processing.store(false);
        m_processThread.join();
        return started;
    }
    m_started = true;
    publishClock(m_resume, m_speed.load(std::memory_order_relaxed), PlaybackClock::monotonicHostSeconds(),
                 true, true);
    return {};
}

void Player::pause() {
    if (m_started) {
        // Ask the real-time thread to ramp down, so pausing mid-note does not click.
        m_stopRequested.store(true, std::memory_order_release);
        const auto deadline = std::chrono::steady_clock::now() + kFadeOutTimeout;
        while (!m_fadedOut.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const Point heard = heardPoint(); // also tells whether a seek is still on its way
        if (m_heardSeekGeneration < m_requestedGeneration) {
            m_resume = m_requested;
        } else if (m_fadedOut.load(std::memory_order_acquire)) {
            m_resume = {m_fadeTrack.load(std::memory_order_relaxed),
                        m_fadeFrame.load(std::memory_order_relaxed)};
        } else {
            m_resume = heard;
        }
        m_heardSeekGeneration = m_requestedGeneration;
        m_started = false;
    }
    m_output->stop();
    if (m_mirror) {
        m_mirror->stop();
    }
    m_processing.store(false);
    if (m_processThread.joinable()) {
        m_processThread.join();
    }
    publishClock(m_resume, m_speed.load(std::memory_order_relaxed), PlaybackClock::monotonicHostSeconds(),
                 false, true);
}

void Player::stop() {
    pause();
    m_resume = {};
    publishClock(m_resume, m_speed.load(std::memory_order_relaxed), PlaybackClock::monotonicHostSeconds(),
                 false, true);
}

void Player::seek(double seconds) {
    seekTrack(currentTrack(), seconds);
}

void Player::seekTrack(int track, double seconds) {
    if (m_isLiveStream || !std::isfinite(seconds)) {
        return;
    }
    if (track < 0 || track >= trackCount()) {
        return;
    }
    std::int64_t targetFrame = std::llround(std::max(0.0, seconds) * trackSampleRate(track));
    {
        const std::lock_guard lock(m_tracksMutex);
        if (track < static_cast<int>(m_tracks.size())) {
            const std::int64_t dur = m_tracks[static_cast<std::size_t>(track)].durationFrames;
            if (dur > 1 && targetFrame >= dur) {
                targetFrame = dur - 1;
            }
        }
    }
    requestSeek({track, targetFrame});
}

void Player::requestSeek(Point target) {
    if (m_isLiveStream) {
        return;
    }
    if (!m_started) {
        m_resume = target;
        publishClock(m_resume, m_speed.load(std::memory_order_relaxed), PlaybackClock::monotonicHostSeconds(),
                     false, true);
        return;
    }
    m_requested = target;
    {
        const std::lock_guard lock(m_seekMutex);
        m_seekTrack = target.track;
        m_seekFrame = target.frame;
    }
    m_seekGeneration.store(++m_requestedGeneration, std::memory_order_release);
    publishClock(target, m_speed.load(std::memory_order_relaxed), PlaybackClock::monotonicHostSeconds(), true,
                 true);
}

void Player::setSpeed(double speed) {
    speed = std::clamp(speed, 1.0 / Resampler::kMaxSpeed, Resampler::kMaxSpeed);
    if (std::abs(speed - 1.0) < 1e-4) {
        speed = 1.0;
    }
    const double pitch = m_pitchSemitones.load(std::memory_order_relaxed);
    const bool wasActive = m_speed.load(std::memory_order_relaxed) != 1.0 || pitch != 0.0;
    m_speed.store(speed, std::memory_order_relaxed);
    const bool nowActive = speed != 1.0 || pitch != 0.0;
    if (m_started && wasActive != nowActive) {
        // Entering or leaving the bit-perfect path changes the chain's delay: re-plumb it at
        // the point being heard, with a seek's fade, instead of letting the delay jump audibly.
        requestSeek(heardPoint());
    }
}

void Player::setPitchSemitones(double semitones) {
    semitones = std::clamp(semitones, TimeStretcher::kMinPitchSemitones, TimeStretcher::kMaxPitchSemitones);
    if (std::abs(semitones) < 1e-3) {
        semitones = 0.0;
    }
    const double prevPitch = m_pitchSemitones.exchange(semitones, std::memory_order_relaxed);
    if (prevPitch == semitones) {
        return;
    }
    const double speed = m_speed.load(std::memory_order_relaxed);
    const SpeedMode mode = m_speedMode.load(std::memory_order_relaxed);
    const bool wasActive = speed != 1.0 || prevPitch != 0.0;
    const bool nowActive = speed != 1.0 || semitones != 0.0;
    const bool wasStretcher = wasActive && (mode == SpeedMode::PreservePitch || prevPitch != 0.0);
    const bool nowStretcher = nowActive && (mode == SpeedMode::PreservePitch || semitones != 0.0);
    if (m_started && (wasActive != nowActive || wasStretcher != nowStretcher)) {
        requestSeek(heardPoint());
    }
}

void Player::setSpeedMode(SpeedMode mode) {
    const SpeedMode prev = m_speedMode.exchange(mode, std::memory_order_relaxed);
    if (m_started && prev != mode && m_speed.load(std::memory_order_relaxed) != 1.0 &&
        m_pitchSemitones.load(std::memory_order_relaxed) == 0.0) {
        requestSeek(heardPoint());
    }
}

void Player::setStretchAlgorithm(StretchAlgorithm algorithm) {
    const StretchAlgorithm prev = m_stretchAlgorithm.exchange(algorithm, std::memory_order_relaxed);
    const bool pitchActive = m_pitchSemitones.load(std::memory_order_relaxed) != 0.0;
    const bool stretcherActive =
        pitchActive || (m_speed.load(std::memory_order_relaxed) != 1.0 &&
                        m_speedMode.load(std::memory_order_relaxed) == SpeedMode::PreservePitch);
    if (m_started && prev != algorithm && stretcherActive) {
        requestSeek(heardPoint());
    }
}

void Player::setEqualizer(const EqSettings& settings) {
    const bool nextActive = settings.isActive();
    const bool prevActive = m_eqRequestedActive.exchange(nextActive, std::memory_order_relaxed);
    const bool otherActive = m_speed.load(std::memory_order_relaxed) != 1.0 ||
                             std::abs(m_pitchSemitones.load(std::memory_order_relaxed)) > 1e-4 ||
                             std::abs(m_replayGainDb.load(std::memory_order_relaxed)) > 1e-4 ||
                             m_spatialRequestedActive.load(std::memory_order_relaxed) ||
                             m_convolverActuallyActive.load(std::memory_order_relaxed) ||
                             (m_hitsoundEnabled.load(std::memory_order_relaxed) &&
                              m_hitsoundHasEvents.load(std::memory_order_relaxed));
    {
        const std::lock_guard lock(m_eqMutex);
        m_eqSettings = settings;
    }
    m_eqGeneration.fetch_add(1, std::memory_order_release);
    if (m_started && !otherActive && prevActive != nextActive) {
        // Entering or leaving the bit-perfect path changes the limiter's delay: re-plumb with a fade.
        requestSeek(heardPoint());
    }
}

void Player::setReplayGainDb(double gainDb) {
    gainDb = std::clamp(gainDb, -24.0, 24.0);
    if (std::abs(gainDb) < 1e-4) {
        gainDb = 0.0;
    }
    const bool nextActive = gainDb != 0.0;
    const bool prevActive = std::abs(m_replayGainDb.exchange(gainDb, std::memory_order_relaxed)) > 1e-4;
    const bool otherActive = m_speed.load(std::memory_order_relaxed) != 1.0 ||
                             std::abs(m_pitchSemitones.load(std::memory_order_relaxed)) > 1e-4 ||
                             m_eqRequestedActive.load(std::memory_order_relaxed) ||
                             m_spatialRequestedActive.load(std::memory_order_relaxed) ||
                             m_convolverActuallyActive.load(std::memory_order_relaxed) ||
                             (m_hitsoundEnabled.load(std::memory_order_relaxed) &&
                              m_hitsoundHasEvents.load(std::memory_order_relaxed));
    if (m_started && !otherActive && prevActive != nextActive) {
        requestSeek(heardPoint());
    }
}

void Player::setSpatial(const SpatialSettings& settings) {
    const bool nextActive = settings.isActive();
    const bool prevActive = m_spatialRequestedActive.exchange(nextActive, std::memory_order_relaxed);
    const bool otherActive = m_speed.load(std::memory_order_relaxed) != 1.0 ||
                             std::abs(m_pitchSemitones.load(std::memory_order_relaxed)) > 1e-4 ||
                             m_eqRequestedActive.load(std::memory_order_relaxed) ||
                             m_convolverActuallyActive.load(std::memory_order_relaxed) ||
                             std::abs(m_replayGainDb.load(std::memory_order_relaxed)) > 1e-4 ||
                             (m_hitsoundEnabled.load(std::memory_order_relaxed) &&
                              m_hitsoundHasEvents.load(std::memory_order_relaxed));
    {
        const std::lock_guard lock(m_spatialMutex);
        m_spatialSettings = settings;
    }
    m_spatialGeneration.fetch_add(1, std::memory_order_release);
    if (m_started && !otherActive && prevActive != nextActive) {
        requestSeek(heardPoint());
    }
}

void Player::setConvolver(const ConvolverSettings& settings) {
    const bool nextActive = settings.isActive();
    const bool prevActive = m_convolverRequestedActive.exchange(nextActive, std::memory_order_relaxed);
    bool pathChanged = false;
    {
        const std::lock_guard lock(m_convolverMutex);
        pathChanged = (m_convolverSettings.irPath != settings.irPath);
        m_convolverSettings = settings;
    }
    m_convolverGeneration.fetch_add(1, std::memory_order_release);
    if (m_started && (prevActive != nextActive || (nextActive && pathChanged))) {
        requestSeek(heardPoint());
    }
}

void Player::setHitsoundEnabled(bool enabled) {
    const bool prev = m_hitsoundEnabled.exchange(enabled, std::memory_order_relaxed);
    if (prev != enabled && m_started && m_hitsoundHasEvents.load(std::memory_order_relaxed)) {
        requestSeek(heardPoint());
    }
}

void Player::setHitsoundGain(double gain) {
    m_hitsoundGain.store(std::clamp(gain, 0.05, 1.0), std::memory_order_relaxed);
}

void Player::setHitsoundUseCustomSamples(bool use) {
    m_hitsoundUseCustom.store(use, std::memory_order_relaxed);
}

void Player::setHitsoundEvents(std::vector<HitsoundSynth::Event> events) {
    setHitsoundBank(std::move(events), {});
}

void Player::setHitsoundBank(std::vector<HitsoundSynth::Event> events,
                             std::vector<HitsoundSynth::SampleBuffer> samples) {
    const bool hasAny = !events.empty();
    {
        const std::lock_guard lock(m_hitsoundMutex);
        m_hitsoundPendingEvents = std::move(events);
        m_hitsoundPendingSamples = std::move(samples);
    }
    const bool prevHas = m_hitsoundHasEvents.exchange(hasAny, std::memory_order_relaxed);
    m_hitsoundGeneration.fetch_add(1, std::memory_order_release);
    if (m_started && m_hitsoundEnabled.load(std::memory_order_relaxed) && (hasAny || prevHas)) {
        requestSeek(heardPoint());
    }
}

std::size_t Player::copyRecentMonoSamples(std::span<float> dst) const noexcept {
    if (!m_started || dst.empty()) {
        return 0;
    }
    const std::uint64_t wp = m_scopeWritePos.load(std::memory_order_acquire);
    if (wp == 0) {
        return 0;
    }
    const std::size_t count = std::min<std::size_t>(dst.size(), std::min<std::uint64_t>(wp, kScopeSize));
    const std::uint64_t start = wp - count;
    for (std::size_t i = 0; i < count; ++i) {
        dst[i] = m_scopeRing[(start + i) & (kScopeSize - 1)];
    }
    return count;
}

Player::OutputLevels Player::outputLevels() const noexcept {
    if (!m_started) {
        return {};
    }
    return {m_levelPeakL.load(std::memory_order_relaxed), m_levelPeakR.load(std::memory_order_relaxed),
            m_levelRmsL.load(std::memory_order_relaxed), m_levelRmsR.load(std::memory_order_relaxed),
            m_levelCorrelation.load(std::memory_order_relaxed)};
}

void Player::setSecondaryVolume(double gain) {
    const double clamped = std::clamp(gain, 0.0, 1.0);
    m_options.secondaryVolume = clamped;
    m_secondaryVolume.store(clamped, std::memory_order_relaxed);
}

void Player::setSecondaryDelayMs(int delayMs) {
    const int clamped = std::clamp(delayMs, -50, 300);
    m_options.secondaryDelayMs = clamped;
    m_secondaryDelayMs.store(clamped, std::memory_order_relaxed);
}

bool Player::secondaryOutputActive() const noexcept {
    return m_mirror != nullptr;
}

std::string Player::secondaryDeviceName() const {
    return m_mirror ? m_mirror->deviceName() : std::string{};
}

std::uint64_t Player::secondaryUnderruns() const noexcept {
    return m_mirror ? m_mirror->underruns() : 0;
}

void Player::setVolume(double volume) {
    m_targetVolume.store(std::clamp(volume, 0.0, 1.0), std::memory_order_relaxed);
}

void Player::setSilent(bool silent) {
    m_silent.store(silent, std::memory_order_relaxed);
}

void Player::setDither(DitherMode mode, int bits) {
    const int normalized = (bits == 16 || bits == 24) ? bits : 0;
    m_ditherMode.store(mode, std::memory_order_relaxed);
    m_ditherBits.store(normalized, std::memory_order_relaxed);
}

void Player::setCrossfadeSeconds(double seconds) {
    const double clamped = std::clamp(seconds, 0.0, 8.0);
    m_crossfadeSeconds.store(clamped < 0.05 ? 0.0 : clamped, std::memory_order_relaxed);
}

int Player::trackCount() const {
    const std::lock_guard lock(m_tracksMutex);
    return static_cast<int>(m_tracks.size());
}

SourceFormat Player::format() const {
    const auto track = static_cast<std::size_t>(currentTrack());
    const std::lock_guard lock(m_tracksMutex);
    return track < m_tracks.size() ? m_tracks[track].format : SourceFormat{};
}

int Player::trackSampleRate(int track) const {
    const std::lock_guard lock(m_tracksMutex);
    if (track >= 0 && static_cast<std::size_t>(track) < m_tracks.size() &&
        m_tracks[static_cast<std::size_t>(track)].format.sampleRate > 0) {
        return m_tracks[static_cast<std::size_t>(track)].format.sampleRate;
    }
    return m_sampleRate > 0 ? m_sampleRate : 48000;
}

double Player::durationSeconds() const {
    const int idx = currentTrack();
    const auto track = static_cast<std::size_t>(idx);
    const std::lock_guard lock(m_tracksMutex);
    const std::int64_t frames = track < m_tracks.size() ? m_tracks[track].durationFrames : -1;
    const int rate = (track < m_tracks.size() && m_tracks[track].format.sampleRate > 0)
                         ? m_tracks[track].format.sampleRate
                         : m_sampleRate;
    return (frames < 0 || rate <= 0) ? 0.0 : static_cast<double>(frames) / rate;
}

int Player::currentTrack() const {
    return heardPoint().track;
}

double Player::positionSeconds() const {
    const Point pt = heardPoint();
    return static_cast<double>(pt.frame) / trackSampleRate(pt.track);
}

std::string Player::liveStreamTitle() const {
    const std::lock_guard lock(m_streamMetaMutex);
    return m_liveStreamTitle;
}

ClockSnapshot Player::clockSnapshot() const {
    (void)heardPoint();
    return m_clock.snapshot();
}

void Player::publishClock(Point pt, double rate, double hostTimeSeconds, bool playing,
                          bool bumpGeneration) const noexcept {
    if (bumpGeneration) {
        ++m_clockGeneration;
    }
    double dur = 0.0;
    int sr = m_sampleRate;
    {
        const std::lock_guard lock(m_tracksMutex);
        const auto idx = static_cast<std::size_t>(pt.track);
        if (pt.track >= 0 && idx < m_tracks.size()) {
            if (m_tracks[idx].format.sampleRate > 0) {
                sr = m_tracks[idx].format.sampleRate;
            }
            if (m_tracks[idx].durationFrames > 0 && sr > 0) {
                dur = static_cast<double>(m_tracks[idx].durationFrames) / static_cast<double>(sr);
            }
        }
    }
    ClockSnapshot snap;
    snap.trackIndex = pt.track;
    snap.sourceSeconds =
        sr > 0 ? std::max(0.0, static_cast<double>(pt.frame) / static_cast<double>(sr)) : 0.0;
    snap.durationSeconds = dur;
    snap.hostTimeSeconds = hostTimeSeconds > 0.0 ? hostTimeSeconds : PlaybackClock::monotonicHostSeconds();
    snap.rate = rate > 0.0 ? rate : 1.0;
    snap.playing = playing;
    snap.generation = m_clockGeneration;
    m_clock.publish(snap);
}

bool Player::finished() const {
    return m_ring &&
           m_seekHandled.load(std::memory_order_acquire) ==
               m_seekGeneration.load(std::memory_order_acquire) &&
           m_decodeDone.load(std::memory_order_acquire) && m_ring->readable() == 0;
}

void Player::drainSegments() const {
    Segment segment{};
    while (m_heard->read(std::span<Segment>(&segment, 1)) == 1) {
        m_segments.push_back(segment);
    }
}

Player::Point Player::heardPoint() const {
    if (!m_started) {
        return m_resume;
    }
    drainSegments();
    const OutputPosition outPos = m_output->position();
    const std::int64_t heard = outPos.framesPlayed;
    const double hostTime =
        outPos.hostTimeSeconds > 0.0 ? outPos.hostTimeSeconds : PlaybackClock::monotonicHostSeconds();
    const auto after =
        std::upper_bound(m_segments.begin(), m_segments.end(), heard,
                         [](std::int64_t frame, const Segment& s) { return frame < s.deviceFrame; });
    for (auto it = m_segments.begin(); it != after; ++it) {
        m_heardSeekGeneration = std::max(m_heardSeekGeneration, it->seekGeneration);
    }
    if (m_heardSeekGeneration < m_requestedGeneration) {
        publishClock(m_requested, m_speed.load(std::memory_order_relaxed), hostTime, true);
        return m_requested; // the seek is still on its way to the speaker
    }
    if (after == m_segments.begin()) {
        publishClock(m_resume, m_speed.load(std::memory_order_relaxed), hostTime, true);
        return m_resume; // nothing has reached the speaker yet
    }
    const Segment current = *std::prev(after);
    m_segments.erase(m_segments.begin(), std::prev(after));
    std::int64_t frame =
        current.sourceFrame + std::llround(static_cast<double>(heard - current.deviceFrame) * current.speed);
    {
        // The device keeps playing silence after the last track ends: stop the clock at the end.
        const std::lock_guard lock(m_tracksMutex);
        const auto track = static_cast<std::size_t>(current.track);
        if (track < m_tracks.size() && m_tracks[track].durationFrames > 0) {
            frame = std::min(frame, m_tracks[track].durationFrames);
        }
    }
    const int sr = trackSampleRate(current.track);
    const double rate =
        (sr > 0 && m_outputSampleRate > 0)
            ? (current.speed * (static_cast<double>(m_outputSampleRate) / static_cast<double>(sr)))
            : m_speed.load(std::memory_order_relaxed);
    const Point pt{current.track, frame};
    publishClock(pt, rate, hostTime, true);
    return pt;
}

// ---- Processing thread -----------------------------------------------------------------------

void Player::reconfigureSourceSampleRate(int newSampleRate) {
    if (newSampleRate <= 0 || newSampleRate == m_sampleRate) {
        return;
    }
    m_sampleRate = newSampleRate;
    m_upsampleActive = !m_dsdActive && (m_outputSampleRate != m_sampleRate);
    if (m_dsdActive) {
        m_dsdModulator = std::make_unique<DsdModulator>(m_sampleRate, m_channels, m_options.dsdOutputMode);
        m_upsampler.reset();
    } else if (m_upsampleActive) {
        m_upsampler = std::make_unique<FixedResampler>(m_sampleRate, m_outputSampleRate, m_channels);
    } else {
        m_upsampler.reset();
    }
    if (m_stretcher) {
        const auto algo = m_stretcher->algorithm();
        m_stretcher =
            std::make_unique<TimeStretcher>(m_sampleRate, m_channels, algo, m_chainSpeed, m_chainPitch);
    }
    if (m_eq) {
        EqSettings eqSettings;
        {
            const std::lock_guard lock(m_eqMutex);
            eqSettings = m_eqSettings;
        }
        m_eq = std::make_unique<ParametricEq>(m_sampleRate, m_channels);
        m_eq->setSettings(eqSettings);
    }
    if (m_crossfeed) {
        SpatialSettings spatialSettings;
        {
            const std::lock_guard lock(m_spatialMutex);
            spatialSettings = m_spatialSettings;
        }
        m_crossfeed = std::make_unique<Crossfeed>(m_sampleRate, m_channels);
        m_crossfeed->setSettings(spatialSettings);
    }
    if (m_convolver) {
        ConvolverSettings convSettings;
        {
            const std::lock_guard lock(m_convolverMutex);
            convSettings = m_convolverSettings;
        }
        m_convolver = std::make_unique<Convolver>(m_sampleRate, m_channels);
        if (!convSettings.irPath.empty()) {
            (void)m_convolver->loadImpulseResponse(convSettings.irPath);
        }
        m_convolverActive = convSettings.enabled && m_convolver->loaded();
    }
    if (m_hitsound) {
        m_hitsound->prepare(m_sampleRate);
    }
    m_chainActive = m_speedActive || m_eqActive || m_convolverActive || m_spatialActive || m_upsampleActive ||
                    m_rgActive || m_hitsoundActive;
    if (m_chainActive && !m_limiter) {
        LimiterSettings ls{};
        ls.ceilingDb = m_limiterCeilingDb.load(std::memory_order_relaxed);
        m_appliedLimiterCeilingDb = ls.ceilingDb;
        m_limiter = std::make_unique<Limiter>(m_outputSampleRate, m_channels, ls);
    }
}

Player::Opened Player::openTrack(int track) {
    if (track == m_decodingTrack && m_decoder) {
        return Opened::Ok;
    }
    std::filesystem::path path;
    {
        const std::lock_guard lock(m_tracksMutex);
        if (track < 0 || static_cast<std::size_t>(track) >= m_tracks.size()) {
            return Opened::NoSuchTrack;
        }
        path = m_tracks[static_cast<std::size_t>(track)].path;
        m_claimedTracks = track + 1; // from here on this entry is ours: replaceUpcoming keeps it
    }
    const std::u8string nextU8 = path.u8string();
    const std::string nextUtf8(reinterpret_cast<const char*>(nextU8.data()), nextU8.size());
    Result<std::unique_ptr<Decoder>> decoder =
        Decoder::isStreamUrl(nextUtf8)
            ? Decoder::openUrl(nextUtf8, StreamOpenOptions{m_options.httpProxyUrl, m_options.streamHeaders,
                                                           m_options.streamLiveHint, m_openCancelFlag})
            : Decoder::open(path);
    if (!decoder) {
        return Opened::Unreadable;
    }
    const SourceFormat& format = (*decoder)->format();
    if (format.channels != m_channels) {
        return Opened::OtherFormat;
    }
    if (format.sampleRate != m_sampleRate && m_options.targetSampleRate <= 0 &&
        m_activeShareMode == ShareMode::Exclusive) {
        return Opened::OtherFormat; // exclusive native-rate mode reopens device to switch DAC clock
                                    // bit-perfectly
    }
    {
        const std::lock_guard lock(m_tracksMutex);
        TrackInfo& info = m_tracks[static_cast<std::size_t>(track)];
        info.format = format;
        info.durationFrames = (*decoder)->durationFrames();
    }
    m_decoder = std::move(*decoder);
    m_decodingTrack = track;
    m_decodePosition = 0;
    m_silenceTrimmer.reset();
    m_hdcdProcessor = (m_options.hdcdDecode && HdcdProcessor::isEligible(format))
                          ? std::make_unique<HdcdProcessor>(format.sampleRate, format.channels)
                          : nullptr;
    m_hdcdDetected.store(false, std::memory_order_relaxed);
    return Opened::Ok;
}

bool Player::advanceToNextTrack() {
    const int prevRate = m_sampleRate;
    for (int next = m_decodingTrack + 1;; ++next) {
        switch (openTrack(next)) {
        case Opened::Ok: {
            const int nextRate = m_decoder->format().sampleRate;
            if (nextRate != prevRate) {
                // Flush the outgoing track's DSP/resampler tail at the old rate, then switch seamlessly
                // to the new source rate inside the same open fixed-rate output stream.
                drainChain();
                reconfigureSourceSampleRate(nextRate);
            }
            const double rateScale =
                static_cast<double>(m_sampleRate) / static_cast<double>(m_outputSampleRate);
            // The chain still holds the end of the previous track: the new one starts after it.
            writeMarker({m_framesWritten + chainDelay(), 0, next, 0,
                         (m_speedActive ? m_chainSpeed : 1.0) * rateScale});
            return true;
        }
        case Opened::Unreadable:
            continue; // skip it, keep the music going
        case Opened::OtherFormat:
        case Opened::NoSuchTrack:
            return false;
        }
    }
}

void Player::jumpTo(Point target, std::uint32_t seekGeneration) {
    m_decodeDone.store(false, std::memory_order_release);
    m_xfadeDecoder.reset();
    m_xfadeTrack = -1;
    m_xfadeTotalFrames = 0;
    m_xfadeProgress = 0;
    m_xfadeMarkerSent = false;
    if (m_dither) {
        m_dither->reset();
    }
    m_silenceTrimmer.reset();
    if (target.frame > m_sampleRate) {
        m_silenceTrimmer.markAudioSeen();
    }
    // Every jump starts the speed chain afresh, in the shape the current speed asks for. What it
    // held is old audio, and the limiter's first latencyFrames() of silence fall before the
    // marker, where the real-time thread drops them with the rest of the old audio.
    const double speed = m_speed.load(std::memory_order_relaxed);
    const double pitch = m_pitchSemitones.load(std::memory_order_relaxed);
    const SpeedMode requestedMode = m_speedMode.load(std::memory_order_relaxed);
    const SpeedMode mode = pitch != 0.0 ? SpeedMode::PreservePitch : requestedMode;
    const StretchAlgorithm algo = m_stretchAlgorithm.load(std::memory_order_relaxed);
    EqSettings eqSettings;
    {
        const std::lock_guard lock(m_eqMutex);
        eqSettings = m_eqSettings;
    }
    SpatialSettings spatialSettings;
    {
        const std::lock_guard lock(m_spatialMutex);
        spatialSettings = m_spatialSettings;
    }
    ConvolverSettings convolverSettings;
    {
        const std::lock_guard lock(m_convolverMutex);
        convolverSettings = m_convolverSettings;
    }
    const double rgDb = m_replayGainDb.load(std::memory_order_relaxed);
    m_eqGenerationApplied = m_eqGeneration.load(std::memory_order_acquire);
    m_spatialGenerationApplied = m_spatialGeneration.load(std::memory_order_acquire);
    m_convolverGenerationApplied = m_convolverGeneration.load(std::memory_order_acquire);
    m_speedActive = speed != 1.0 || pitch != 0.0;
    m_eqActive = eqSettings.isActive();
    m_convolverActive = convolverSettings.isActive();
    m_convolverWetMix = std::clamp(convolverSettings.wetMix, 0.0, 1.0);
    m_convolverGainLinear = std::pow(10.0, std::clamp(convolverSettings.gainDb, -18.0, 12.0) / 20.0);
    if (m_convolverActive) {
        if (!m_convolver || m_convolver->sampleRate() != m_sampleRate ||
            m_convolver->channels() != m_channels) {
            m_convolver = std::make_unique<Convolver>(m_sampleRate, m_channels);
            m_loadedIrPath.clear();
        }
        if (m_loadedIrPath != convolverSettings.irPath) {
            if (m_convolver->loadImpulseResponse(convolverSettings.irPath)) {
                m_loadedIrPath = convolverSettings.irPath;
            } else {
                m_convolver->clearImpulseResponse();
                m_loadedIrPath.clear();
            }
        } else {
            m_convolver->reset();
        }
        m_convolverActive = m_convolver->loaded();
    }
    m_convolverActuallyActive.store(m_convolverActive, std::memory_order_relaxed);
    m_spatialActive = spatialSettings.isActive();
    m_upsampleActive = !m_dsdActive && (m_outputSampleRate != m_sampleRate);
    m_rgActive = std::abs(rgDb) > 1e-4;
    m_rgLinear = m_rgActive ? std::pow(10.0, rgDb / 20.0) : 1.0;
    const std::uint32_t hsGen = m_hitsoundGeneration.load(std::memory_order_acquire);
    if (hsGen != m_hitsoundGenerationApplied) {
        m_hitsoundGenerationApplied = hsGen;
        std::vector<HitsoundSynth::Event> events;
        std::vector<HitsoundSynth::SampleBuffer> samples;
        {
            const std::lock_guard lock(m_hitsoundMutex);
            events = m_hitsoundPendingEvents;
            samples = m_hitsoundPendingSamples;
        }
        if (!events.empty()) {
            if (!m_hitsound || m_hitsound->sampleRate() != m_sampleRate) {
                m_hitsound = std::make_unique<HitsoundSynth>(m_sampleRate);
            }
            m_hitsound->setUseCustomSamples(m_hitsoundUseCustom.load(std::memory_order_relaxed));
            m_hitsound->setCustomSamples(std::move(samples));
            m_hitsound->setEvents(std::move(events));
        } else if (m_hitsound) {
            m_hitsound->clear();
        }
    } else if (m_hitsound && m_hitsound->sampleRate() != m_sampleRate) {
        m_hitsound->prepare(m_sampleRate);
    }
    m_hitsoundActive =
        m_hitsoundEnabled.load(std::memory_order_relaxed) && m_hitsound != nullptr && m_hitsound->hasEvents();
    m_chainActive = m_speedActive || m_eqActive || m_convolverActive || m_spatialActive || m_upsampleActive ||
                    m_rgActive || m_hitsoundActive;
    m_chainSpeed = speed;
    m_chainPitch = pitch;
    m_chainMode = mode;
    if (m_dsdActive && m_dsdModulator) {
        m_dsdModulator->reset();
    }
    if (m_hdcdProcessor) {
        m_hdcdProcessor->reset();
        m_hdcdDetected.store(false, std::memory_order_relaxed);
    }
    if (m_chainActive) {
        const int limiterRate = m_dsdActive ? m_sampleRate : m_outputSampleRate;
        if (!m_limiter) {
            LimiterSettings ls{};
            ls.ceilingDb = m_limiterCeilingDb.load(std::memory_order_relaxed);
            m_appliedLimiterCeilingDb = ls.ceilingDb;
            m_limiter = std::make_unique<Limiter>(limiterRate, m_channels, ls);
        }
        m_limiter->reset();
        if (m_speedActive) {
            if (mode == SpeedMode::Nightcore) {
                if (!m_resampler) {
                    m_resampler = std::make_unique<Resampler>(m_channels, speed);
                }
                m_resampler->setSpeed(speed, 0);
                m_resampler->clear();
            } else {
                if (!m_stretcher || m_stretcher->algorithm() != algo) {
                    m_stretcher =
                        std::make_unique<TimeStretcher>(m_sampleRate, m_channels, algo, speed, pitch);
                } else {
                    m_stretcher->setSpeed(speed);
                    m_stretcher->setPitchSemitones(pitch);
                    m_stretcher->clear();
                }
            }
        }
        if (m_eqActive) {
            if (!m_eq) {
                m_eq = std::make_unique<ParametricEq>(m_sampleRate, m_channels);
            }
            m_eq->setSettings(eqSettings);
            m_eq->reset();
        }
        if (m_spatialActive) {
            if (!m_crossfeed) {
                m_crossfeed = std::make_unique<Crossfeed>(m_sampleRate, m_channels);
            }
            m_crossfeed->setSettings(spatialSettings);
            m_crossfeed->reset();
        }
        if (m_upsampleActive) {
            if (!m_upsampler || m_upsampler->inputRate() != m_sampleRate ||
                m_upsampler->outputRate() != m_outputSampleRate) {
                m_upsampler = std::make_unique<FixedResampler>(m_sampleRate, m_outputSampleRate, m_channels);
            } else {
                m_upsampler->clear();
            }
        }
    }
    // Open the target track before configuring DSP processors so cross-rate seeks under a fixed
    // output sample rate build resampler/EQ/convolver filters at the target track's exact rate.
    const Opened opened = openTrack(target.track);
    if (opened == Opened::Ok && m_decoder && m_decoder->format().sampleRate != m_sampleRate) {
        reconfigureSourceSampleRate(m_decoder->format().sampleRate);
    }
    const double rateScale = static_cast<double>(m_sampleRate) / static_cast<double>(m_outputSampleRate);
    // The marker is written whatever happens: the real-time thread waits for it to end a seek.
    const Marker marker{m_framesWritten + chainDelay(), target.frame, target.track, seekGeneration,
                        (m_speedActive ? speed : 1.0) * rateScale};
    if (opened != Opened::Ok) {
        writeMarker(marker);
        m_decodeDone.store(true, std::memory_order_release);
        return;
    }
    if (target.frame != m_decodePosition || m_decodeDone.load(std::memory_order_relaxed)) {
        if (!m_decoder->seek(target.frame)) {
            writeMarker(marker); // past the end, or a broken file: carry on with the next track
            if (!advanceToNextTrack()) {
                m_decodeDone.store(true, std::memory_order_release);
            }
            return;
        }
        m_decodePosition = target.frame;
    }
    if (m_hitsound && m_sampleRate > 0) {
        m_hitsound->seek(static_cast<double>(m_decodePosition) / static_cast<double>(m_sampleRate));
    }
    writeMarker(marker);
}

void Player::writeMarker(const Marker& marker) {
    while (m_markers->write(std::span<const Marker>(&marker, 1)) == 0 && m_processing.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

std::int64_t Player::chainDelay() const {
    if (!m_chainActive) {
        return 0;
    }
    std::int64_t delay = m_limiter->latencyFrames();
    const double outScale = static_cast<double>(m_outputSampleRate) / static_cast<double>(m_sampleRate);
    if (m_speedActive) {
        const double processorDelay =
            m_chainMode == SpeedMode::Nightcore ? m_resampler->delayFrames() : m_stretcher->delayFrames();
        delay += std::llround(processorDelay * outScale);
    }
    if (m_convolverActive && m_convolver) {
        delay += std::llround(static_cast<double>(m_convolver->latencyFrames()) * outScale);
    }
    if (m_upsampleActive && m_upsampler) {
        delay += std::llround(m_upsampler->delayFrames());
    }
    return delay;
}

void Player::writeToRing(std::span<const double> out) {
    if (out.empty()) {
        return;
    }
    const auto channels = static_cast<std::size_t>(m_channels);

    // Real-time PCM -> 1-bit DSD64/128 DoP modulation (WASAPI Exclusive Int24In32).
    // Volume scaling happens here in the 64-bit PCM domain so the RT thread passes DoP markers
    // 0x05 / 0xFA through bit-for-bit untouched.
    if (m_dsdActive && m_dsdModulator) {
        std::span<const double> pcmIn = out;
        const double vol = m_targetVolume.load(std::memory_order_relaxed);
        if (vol < 0.9999) {
            m_ditherBuf.resize(out.size());
            for (std::size_t i = 0; i < out.size(); ++i) {
                m_ditherBuf[i] = out[i] * vol;
            }
            pcmIn = m_ditherBuf;
        }
        m_converted.clear();
        m_dsdModulator->processToDopFloat(pcmIn, m_converted);
        if (m_converted.empty()) {
            return;
        }
        std::size_t written = 0;
        while (written < m_converted.size() && m_processing.load(std::memory_order_acquire)) {
            written += m_ring->write(std::span<const float>(m_converted).subspan(written));
            if (written < m_converted.size()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        m_framesWritten += static_cast<std::int64_t>(m_converted.size() / channels);
        return;
    }

    // Optional 64-bit TPDF / noise-shaped output dither prior to float32 ring transfer.
    const DitherMode dMode = m_ditherMode.load(std::memory_order_relaxed);
    int resolvedBits = m_ditherBits.load(std::memory_order_relaxed);
    if (resolvedBits == 0 && dMode != DitherMode::Off) {
        const DeviceSampleType devType = m_output ? m_output->sampleType() : DeviceSampleType::Float32;
        if (devType == DeviceSampleType::Int16) {
            resolvedBits = 16;
        } else if (devType == DeviceSampleType::Int24In32) {
            resolvedBits = 24;
        }
    }
    std::span<const double> finalSamples = out;
    if (dMode != DitherMode::Off && (resolvedBits == 16 || resolvedBits == 24)) {
        if (!m_dither) {
            m_dither = std::make_unique<Dither>(m_channels, dMode, resolvedBits);
        } else if (m_dither->mode() != dMode || m_dither->targetBits() != resolvedBits) {
            m_dither->configure(dMode, resolvedBits);
        }
        m_ditherBuf.assign(out.begin(), out.end());
        m_dither->process(m_ditherBuf);
        finalSamples = m_ditherBuf;
    }

    // The device stream is float32; everything before this point works in double.
    m_converted.resize(finalSamples.size());
    std::transform(finalSamples.begin(), finalSamples.end(), m_converted.begin(),
                   [](double v) { return static_cast<float>(v); });
    std::size_t written = 0;
    while (written < m_converted.size() && m_processing.load(std::memory_order_acquire)) {
        written += m_ring->write(std::span<const float>(m_converted).subspan(written));
        if (written < m_converted.size()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    m_framesWritten += static_cast<std::int64_t>(finalSamples.size() / channels);
}

void Player::writeAudio(std::span<double> frames) {
    if (m_hdcdProcessor) {
        m_hdcdProcessor->process(frames);
        if (m_hdcdProcessor->status().detected) {
            m_hdcdDetected.store(true, std::memory_order_relaxed);
        }
    }
    std::span<double> out = frames;
    if (m_chainActive) {
        if (m_rgActive && m_rgLinear != 1.0) {
            for (double& s : frames) {
                s *= m_rgLinear;
            }
        }
        if (m_hitsoundActive && m_hitsound && m_decodingTrack == 0 && m_sampleRate > 0) {
            const double startSec = static_cast<double>(m_decodePosition) / static_cast<double>(m_sampleRate);
            m_hitsound->setUseCustomSamples(m_hitsoundUseCustom.load(std::memory_order_relaxed));
            m_hitsound->process(frames, m_channels, startSec, m_hitsoundGain.load(std::memory_order_relaxed));
        }
        if (m_speedActive) {
            m_chainOut.clear();
            if (m_chainMode == SpeedMode::Nightcore) {
                m_resampler->process(frames, m_chainOut);
            } else {
                m_stretcher->process(frames, m_chainOut);
            }
            if (m_chainOut.empty()) {
                return;
            }
            out = m_chainOut;
        }
        if (m_eqActive && m_eq) {
            m_eq->process(out);
        }
        if (m_convolverActive && m_convolver) {
            m_convolver->process(out, m_convolverWetMix, m_convolverGainLinear);
        }
        if (m_spatialActive && m_crossfeed) {
            m_crossfeed->process(out);
        }
        if (m_upsampleActive && m_upsampler) {
            m_upsampleOut.clear();
            m_upsampler->process(out, m_upsampleOut);
            if (m_upsampleOut.empty()) {
                return;
            }
            out = m_upsampleOut;
        }
        const double wantCeiling = m_limiterCeilingDb.load(std::memory_order_relaxed);
        if (std::abs(wantCeiling - m_appliedLimiterCeilingDb) > 1e-4) {
            m_limiter->setCeilingDb(wantCeiling);
            m_appliedLimiterCeilingDb = wantCeiling;
        }
        m_limiter->process(out);
    }
    writeToRing(out);
}

void Player::drainChain() {
    if (!m_chainActive) {
        return;
    }
    auto finishOutput = [this](std::vector<double>& buf) {
        if (m_upsampleActive && m_upsampler) {
            m_upsampleOut.clear();
            if (!buf.empty()) {
                m_upsampler->process(buf, m_upsampleOut);
            }
            m_upsampler->flush(m_upsampleOut);
            buf.swap(m_upsampleOut);
        }
        const auto limiterTail =
            static_cast<std::size_t>(m_limiter->latencyFrames()) * static_cast<std::size_t>(m_channels);
        buf.resize(buf.size() + limiterTail, 0.0);
        if (!buf.empty()) {
            m_limiter->process(buf);
            writeToRing(buf);
        }
    };
    if (!m_speedActive) {
        m_chainOut.clear();
        finishOutput(m_chainOut);
        return;
    }
    if (m_chainMode == SpeedMode::Nightcore) {
        // Silence pushes the resampler's filter tail out before flushing upsampler + limiter.
        const auto tail = static_cast<std::size_t>(std::llround(m_resampler->delayFrames()) + 256);
        std::vector<double> silence(tail * static_cast<std::size_t>(m_channels), 0.0);
        writeAudio(silence);
        m_chainOut.clear();
        finishOutput(m_chainOut);
        return;
    }
    m_chainOut.clear();
    m_stretcher->flush(m_chainOut);
    if (m_eqActive && m_eq && !m_chainOut.empty()) {
        m_eq->process(m_chainOut);
    }
    if (m_spatialActive && m_crossfeed && !m_chainOut.empty()) {
        m_crossfeed->process(m_chainOut);
    }
    finishOutput(m_chainOut);
}

void Player::processLoop(Point start) {
    const auto channels = static_cast<std::size_t>(m_channels);
    std::vector<double> decoded(kChunkFrames * channels);
    jumpTo(start, 0);
    while (m_processing.load(std::memory_order_acquire)) {
        const std::uint32_t generation = m_seekGeneration.load(std::memory_order_acquire);
        if (generation != m_seekGenerationDone) {
            m_seekGenerationDone = generation;
            Point seekTarget;
            {
                const std::lock_guard lock(m_seekMutex);
                seekTarget = {m_seekTrack, m_seekFrame};
            }
            jumpTo(seekTarget, generation);
            m_seekHandled.store(generation, std::memory_order_release);
            continue;
        }
        const double rgDb = m_replayGainDb.load(std::memory_order_relaxed);
        const bool nextRgActive = std::abs(rgDb) > 1e-4;
        if (m_chainActive && (nextRgActive != m_rgActive ||
                              (nextRgActive && std::abs(std::pow(10.0, rgDb / 20.0) - m_rgLinear) > 1e-6))) {
            m_rgActive = nextRgActive;
            m_rgLinear = nextRgActive ? std::pow(10.0, rgDb / 20.0) : 1.0;
        }
        const std::uint32_t eqGen = m_eqGeneration.load(std::memory_order_acquire);
        if (eqGen != m_eqGenerationApplied && m_chainActive) {
            m_eqGenerationApplied = eqGen;
            EqSettings eqSettings;
            {
                const std::lock_guard lock(m_eqMutex);
                eqSettings = m_eqSettings;
            }
            m_eqActive = eqSettings.isActive();
            if (m_eqActive) {
                if (!m_eq) {
                    m_eq = std::make_unique<ParametricEq>(m_sampleRate, m_channels);
                }
                m_eq->setSettings(eqSettings);
            }
        }
        const std::uint32_t convGen = m_convolverGeneration.load(std::memory_order_acquire);
        if (convGen != m_convolverGenerationApplied && m_chainActive && m_convolverActive) {
            m_convolverGenerationApplied = convGen;
            ConvolverSettings convSettings;
            {
                const std::lock_guard lock(m_convolverMutex);
                convSettings = m_convolverSettings;
            }
            m_convolverWetMix = std::clamp(convSettings.wetMix, 0.0, 1.0);
            m_convolverGainLinear = std::pow(10.0, std::clamp(convSettings.gainDb, -18.0, 12.0) / 20.0);
        }
        const std::uint32_t spatialGen = m_spatialGeneration.load(std::memory_order_acquire);
        if (spatialGen != m_spatialGenerationApplied && m_chainActive) {
            m_spatialGenerationApplied = spatialGen;
            SpatialSettings spatialSettings;
            {
                const std::lock_guard lock(m_spatialMutex);
                spatialSettings = m_spatialSettings;
            }
            m_spatialActive = spatialSettings.isActive();
            if (m_spatialActive) {
                if (!m_crossfeed) {
                    m_crossfeed = std::make_unique<Crossfeed>(m_sampleRate, m_channels);
                }
                m_crossfeed->setSettings(spatialSettings);
            }
        }
        const double speed = m_speed.load(std::memory_order_relaxed);
        const double pitch = m_pitchSemitones.load(std::memory_order_relaxed);
        if (m_speedActive && speed != m_chainSpeed && (speed != 1.0 || m_chainPitch != 0.0)) {
            // A new speed on the slider: glide to it, and tell the clock that from the next
            // frame out of the chain the source runs at the new rate.
            if (m_chainMode == SpeedMode::Nightcore) {
                m_resampler->setSpeed(speed, static_cast<int>(m_sampleRate / 50));
            } else {
                m_stretcher->setSpeed(speed);
            }
            m_chainSpeed = speed;
            const double rateScale =
                static_cast<double>(m_sampleRate) / static_cast<double>(m_outputSampleRate);
            writeMarker(
                {m_framesWritten + chainDelay(), m_decodePosition, m_decodingTrack, 0, speed * rateScale});
        }
        if (m_speedActive && m_chainMode == SpeedMode::PreservePitch && pitch != m_chainPitch &&
            (pitch != 0.0 || m_chainSpeed != 1.0)) {
            m_stretcher->setPitchSemitones(pitch);
            m_chainPitch = pitch;
        }
        // At the end the thread stays: a seek can still bring the music back.
        const double outScale = static_cast<double>(m_outputSampleRate) / static_cast<double>(m_sampleRate);
        const double grow = (m_speedActive ? 1.0 / m_chainSpeed : 1.0) *
                            outScale; // slow speeds or upsampling make more frames
        const auto needed = static_cast<std::size_t>(kChunkFrames * grow + 1024) * channels;
        if (m_decodeDone.load(std::memory_order_relaxed) || m_ring->writable() < needed) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            continue;
        }
        auto frames = m_decoder->read(decoded);
        if (m_isLiveStream && frames && *frames > 0 && (++m_streamMetaTick & 15) == 0) {
            std::string title = m_decoder->streamTitle();
            if (!title.empty()) {
                const std::lock_guard lock(m_streamMetaMutex);
                if (m_liveStreamTitle != title) {
                    m_liveStreamTitle = std::move(title);
                }
            }
        }
        if (!frames || *frames == 0) {
            if (!frames && frames.error().code == ErrorCode::IoError) {
                const std::lock_guard lock(m_streamMetaMutex);
                m_lastDecodeError = frames.error().message;
            }
            // If an equal-power crossfade was already overlapping into the next track, promote it now.
            if (m_xfadeDecoder) {
                m_decoder = std::move(m_xfadeDecoder);
                m_decodingTrack = m_xfadeTrack;
                m_decodePosition = m_xfadeProgress;
                m_silenceTrimmer.reset();
                m_silenceTrimmer.markAudioSeen();
                if (!m_xfadeMarkerSent) {
                    const double rateScale =
                        static_cast<double>(m_sampleRate) / static_cast<double>(m_outputSampleRate);
                    writeMarker({m_framesWritten + chainDelay(), m_decodePosition, m_decodingTrack, 0,
                                 (m_speedActive ? m_chainSpeed : 1.0) * rateScale});
                }
                m_xfadeTrack = -1;
                m_xfadeTotalFrames = 0;
                m_xfadeProgress = 0;
                m_xfadeMarkerSent = false;
                continue;
            }
            // End of this track (or a decode error): continue straight into the next one.
            if (!advanceToNextTrack()) {
                drainChain();
                m_decodeDone.store(true, std::memory_order_release);
            }
            continue;
        }

        // Optional equal-power crossfade between consecutive same-format tracks (0 = off / bit-perfect).
        const double xfadeSec = m_crossfadeSeconds.load(std::memory_order_relaxed);
        if (xfadeSec >= 0.05) {
            std::int64_t curDur = -1;
            {
                const std::lock_guard lock(m_tracksMutex);
                if (m_decodingTrack >= 0 && static_cast<std::size_t>(m_decodingTrack) < m_tracks.size()) {
                    curDur = m_tracks[static_cast<std::size_t>(m_decodingTrack)].durationFrames;
                }
            }
            if (!m_xfadeDecoder && curDur > m_sampleRate * 2) {
                const std::int64_t fadeFrames =
                    std::min<std::int64_t>(curDur / 3, std::llround(xfadeSec * m_sampleRate));
                if (fadeFrames > 0 &&
                    m_decodePosition + static_cast<std::int64_t>(*frames) >= curDur - fadeFrames) {
                    // Try opening the next queued track if it shares the stream format.
                    const int nextIdx = m_decodingTrack + 1;
                    std::filesystem::path nextPath;
                    {
                        const std::lock_guard lock(m_tracksMutex);
                        if (nextIdx >= 0 && static_cast<std::size_t>(nextIdx) < m_tracks.size()) {
                            nextPath = m_tracks[static_cast<std::size_t>(nextIdx)].path;
                            m_claimedTracks = std::max(m_claimedTracks, nextIdx + 1);
                        }
                    }
                    if (!nextPath.empty()) {
                        const std::u8string xU8 = nextPath.u8string();
                        const std::string xUtf8(reinterpret_cast<const char*>(xU8.data()), xU8.size());
                        Result<std::unique_ptr<Decoder>> opened =
                            Decoder::isStreamUrl(xUtf8)
                                ? Decoder::openUrl(xUtf8, StreamOpenOptions{m_options.httpProxyUrl,
                                                                            m_options.streamHeaders,
                                                                            m_options.streamLiveHint,
                                                                            m_openCancelFlag})
                                : Decoder::open(nextPath);
                        if (opened) {
                            const SourceFormat& nf = (*opened)->format();
                            if (nf.sampleRate == m_sampleRate && nf.channels == m_channels) {
                                {
                                    const std::lock_guard lock(m_tracksMutex);
                                    if (static_cast<std::size_t>(nextIdx) < m_tracks.size()) {
                                        m_tracks[static_cast<std::size_t>(nextIdx)].format = nf;
                                        m_tracks[static_cast<std::size_t>(nextIdx)].durationFrames =
                                            (*opened)->durationFrames();
                                    }
                                }
                                m_xfadeDecoder = std::move(*opened);
                                m_xfadeTrack = nextIdx;
                                m_xfadeTotalFrames = std::max<std::int64_t>(1, curDur - m_decodePosition);
                                m_xfadeProgress = 0;
                                m_xfadeMarkerSent = false;
                            }
                        }
                    }
                }
            }
            if (m_xfadeDecoder) {
                m_xfadeBuf.resize(*frames * channels);
                auto nextRead =
                    m_xfadeDecoder->read(std::span<double>(m_xfadeBuf.data(), *frames * channels));
                const std::size_t nNext = nextRead ? *nextRead : 0;
                constexpr double kHalfPi = 1.57079632679489661923;
                for (std::size_t f = 0; f < *frames; ++f) {
                    const double t =
                        std::clamp(static_cast<double>(m_xfadeProgress + static_cast<std::int64_t>(f)) /
                                       static_cast<double>(m_xfadeTotalFrames),
                                   0.0, 1.0);
                    const double gOut = std::cos(t * kHalfPi);
                    const double gIn = std::sin(t * kHalfPi);
                    const std::size_t base = f * channels;
                    for (std::size_t c = 0; c < channels; ++c) {
                        const double inSample = (f < nNext) ? m_xfadeBuf[base + c] : 0.0;
                        decoded[base + c] = decoded[base + c] * gOut + inSample * gIn;
                    }
                }
                m_xfadeProgress += static_cast<std::int64_t>(nNext);
                if (!m_xfadeMarkerSent && m_xfadeProgress >= m_xfadeTotalFrames / 2) {
                    const double rateScale =
                        static_cast<double>(m_sampleRate) / static_cast<double>(m_outputSampleRate);
                    writeMarker({m_framesWritten + chainDelay(), m_xfadeProgress, m_xfadeTrack, 0,
                                 (m_speedActive ? m_chainSpeed : 1.0) * rateScale});
                    m_xfadeMarkerSent = true;
                }
            }
        }

        // Optional 64-bit Auto Silence Trimmer / Dead-Air Skipper (Off = bit-perfect bypass).
        const SilenceSkipMode skipMode = m_silenceSkipMode.load(std::memory_order_relaxed);
        if (skipMode != SilenceSkipMode::Off && !m_isLiveStream && !m_xfadeDecoder) {
            std::int64_t curDur = -1;
            {
                const std::lock_guard lock(m_tracksMutex);
                if (m_decodingTrack >= 0 && static_cast<std::size_t>(m_decodingTrack) < m_tracks.size()) {
                    curDur = m_tracks[static_cast<std::size_t>(m_decodingTrack)].durationFrames;
                }
            }
            const bool nearEnd =
                curDur > 0 && (curDur - m_decodePosition) <= static_cast<std::int64_t>(m_sampleRate) * 12;
            const auto trim = m_silenceTrimmer.process(std::span<double>(decoded.data(), *frames * channels),
                                                       m_channels, m_sampleRate, skipMode, nearEnd);
            if (trim.droppedFrames > 0) {
                if (trim.outFrames > 0) {
                    const std::int64_t resumePos =
                        m_decodePosition + static_cast<std::int64_t>(trim.droppedFrames);
                    const double rateScale =
                        static_cast<double>(m_sampleRate) / static_cast<double>(m_outputSampleRate);
                    writeMarker({m_framesWritten + chainDelay(), resumePos, m_decodingTrack, 0,
                                 (m_speedActive ? m_chainSpeed : 1.0) * rateScale});
                    writeAudio(std::span<double>(decoded.data(), trim.outFrames * channels));
                }
                m_decodePosition += static_cast<std::int64_t>(*frames);
                if (trim.earlyEndOfTrack) {
                    if (!advanceToNextTrack()) {
                        drainChain();
                        m_decodeDone.store(true, std::memory_order_release);
                    }
                }
                continue;
            }
        }

        writeAudio(std::span<double>(decoded.data(), *frames * channels));
        m_decodePosition += static_cast<std::int64_t>(*frames);
    }
}

// ---- Real-time thread ------------------------------------------------------------------------

void Player::render(std::span<float> out) noexcept {
    const auto channels = static_cast<std::size_t>(m_channels);
    const std::size_t frames = out.size() / channels;
    // Count the audio before looking at markers: a marker is queued before its audio, so the
    // marker of any audio counted here is visible below.
    std::size_t readable = m_ring->readable() / channels;
    const std::uint32_t requested = m_seekGeneration.load(std::memory_order_acquire);
    const bool stopping = m_stopRequested.load(std::memory_order_acquire);
    const double volume = m_targetVolume.load(std::memory_order_relaxed);
    const double step = 1.0 / (kVolumeRampSeconds * m_outputSampleRate);

    std::size_t pos = 0;
    bool starved = false;
    while (pos < frames) {
        if (stopping && m_currentVolume == 0.0) {
            // Pausing: hold still where the fade reached silence, and report that point.
            if (!m_fadedOut.load(std::memory_order_relaxed)) {
                m_fadeTrack.store(m_segmentStart.track, std::memory_order_relaxed);
                m_fadeFrame.store(sourceAtRingPosition(), std::memory_order_relaxed);
                m_fadedOut.store(true, std::memory_order_release);
            }
            break;
        }
        Marker next{};
        const bool hasNext = m_markers->peek(next);
        const bool seekAhead = requested > m_seekGenerationRendered ||
                               (hasNext && next.seekGeneration > m_seekGenerationRendered);
        if (m_discarding || (seekAhead && m_currentVolume == 0.0)) {
            m_discarding = true;
            if (!discardUntilSeekMarker(std::max(requested, m_seekGenerationRendered + 1), readable)) {
                break; // the new audio is not there yet: silence until it is
            }
            continue;
        }
        if (hasNext && next.ringFrame <= m_ringConsumed) {
            if (next.seekGeneration > m_seekGenerationRendered) {
                m_discarding = true; // reached the seek point before the fade ended (little audio left)
                continue;
            }
            const bool afterSeek = next.seekGeneration != 0;
            const bool decodeDone = m_decodeDone.load(std::memory_order_acquire);
            if ((readable == 0 && !(afterSeek && decodeDone)) ||
                (afterSeek && readable < frames - pos && !decodeDone)) {
                // The audio after this point has not arrived yet. Wait in silence and place the point
                // on the device timeline only when it starts, so positions stay exact. Waiting for
                // a seek to fill the ring is expected, not an underrun.
                starved = !afterSeek;
                break;
            }
            m_markers->skip(1);
            publish(next, m_deviceFrames + static_cast<std::int64_t>(pos));
            continue;
        }

        const double target = stopping || seekAhead ? 0.0 : volume;
        std::size_t n = std::min(frames - pos, readable);
        if (hasNext) {
            n = std::min(n, static_cast<std::size_t>(next.ringFrame - m_ringConsumed));
        }
        if (target == 0.0 && m_currentVolume > 0.0) {
            // End the piece where the fade reaches silence, so a pause resumes at that frame.
            n = std::min(
                n, std::max<std::size_t>(1, static_cast<std::size_t>(std::ceil(m_currentVolume / step))));
        }
        if (n == 0) {
            if (target == 0.0 && m_currentVolume > 0.0) {
                // Nothing left to fade (an underrun, or the end): the output is silent anyway, so
                // the pause or seek can go ahead instead of waiting for audio that is not coming.
                m_currentVolume = 0.0;
                continue;
            }
            starved = true;
            break;
        }
        if (m_resync) {
            m_resync = false;
            publish({m_ringConsumed, sourceAtRingPosition(), m_segmentStart.track, 0, m_segmentStart.speed},
                    m_deviceFrames + static_cast<std::int64_t>(pos));
        }
        float* samples = out.data() + pos * channels;
        m_ring->read(std::span<float>(samples, n * channels));
        m_ringConsumed += static_cast<std::int64_t>(n);
        readable -= n;
        if (m_dsdActive) {
            // DoP frames carry 0x05/0xFA markers in bits [23:16] that must never be scaled.
            m_currentVolume = target;
        } else {
            applyRamp(samples, n, target);
        }
        pos += n;
    }
    if (m_dsdActive) {
        for (std::size_t f = pos; f < frames; ++f) {
            const float mute = DsdModulator::dopSilenceFloat(m_dopSilenceOdd);
            m_dopSilenceOdd = !m_dopSilenceOdd;
            for (std::size_t c = 0; c < channels; ++c) {
                out[f * channels + c] = mute;
            }
        }
    } else {
        std::fill(out.begin() + static_cast<std::ptrdiff_t>(pos * channels), out.end(), 0.0f);
    }
    if (frames > 0) {
        // Wait-free mono tap for spectrum visualization + stereo peak/RMS level meter (runs before
        // --silent muting so automated silent tests can inspect output energy; never locks or allocates).
        std::uint64_t wp = m_scopeWritePos.load(std::memory_order_relaxed);
        const float invCh = 1.0f / static_cast<float>(channels);
        float peakL = 0.0f;
        float peakR = 0.0f;
        float sumSqL = 0.0f;
        float sumSqR = 0.0f;
        float sumLR = 0.0f;
        const std::size_t rightIdx = channels >= 2 ? 1 : 0;
        for (std::size_t i = 0; i < frames; ++i) {
            const float* fptr = out.data() + i * channels;
            const float l = fptr[0];
            const float r = fptr[rightIdx];
            const float al = l < 0.0f ? -l : l;
            const float ar = r < 0.0f ? -r : r;
            if (al > peakL) {
                peakL = al;
            }
            if (ar > peakR) {
                peakR = ar;
            }
            sumSqL += l * l;
            sumSqR += r * r;
            sumLR += l * r;
            float sum = 0.0f;
            for (std::size_t c = 0; c < channels; ++c) {
                sum += fptr[c];
            }
            m_scopeRing[wp & (kScopeSize - 1)] = sum * invCh;
            ++wp;
        }
        m_scopeWritePos.store(wp, std::memory_order_release);
        const float invFrames = 1.0f / static_cast<float>(frames);
        const float corrDenom = std::sqrt(sumSqL * sumSqR);
        const float corr = corrDenom > 1e-12f ? std::clamp(sumLR / corrDenom, -1.0f, 1.0f) : 0.0f;
        m_levelPeakL.store(peakL, std::memory_order_relaxed);
        m_levelPeakR.store(peakR, std::memory_order_relaxed);
        m_levelRmsL.store(std::sqrt(sumSqL * invFrames), std::memory_order_relaxed);
        m_levelRmsR.store(std::sqrt(sumSqR * invFrames), std::memory_order_relaxed);
        m_levelCorrelation.store(corr, std::memory_order_relaxed);
    }
    if (m_mirror && !m_dsdActive) {
        m_mirror->push(out);
    }
    if (starved && !m_decodeDone.load(std::memory_order_acquire)) {
        m_underruns.fetch_add(1, std::memory_order_relaxed);
        m_resync = true; // the silence just played shifted the device timeline
    }
    if (m_silent.load(std::memory_order_relaxed)) {
        std::fill(out.begin(), out.end(), 0.0f);
    }
    m_deviceFrames += static_cast<std::int64_t>(frames);
}

bool Player::discardUntilSeekMarker(std::uint32_t minGeneration, std::size_t& readable) noexcept {
    const auto channels = static_cast<std::size_t>(m_channels);
    Marker marker{};
    while (m_markers->peek(marker)) {
        if (marker.seekGeneration >= minGeneration) {
            const auto gap =
                static_cast<std::size_t>(std::max<std::int64_t>(0, marker.ringFrame - m_ringConsumed));
            const std::size_t n = std::min(gap, readable);
            m_ring->skip(n * channels);
            m_ringConsumed += static_cast<std::int64_t>(n);
            readable -= n;
            if (m_ringConsumed < marker.ringFrame) {
                return false; // more old audio than this callback can see
            }
            m_discarding = false;
            m_seekGenerationRendered = marker.seekGeneration;
            m_currentVolume = 0.0; // the new position fades in from silence
            return true;           // the caller publishes the marker next
        }
        m_markers->skip(1); // a marker inside the audio being dropped
    }
    // No seek marker yet, so none of the visible audio is new: drop all of it.
    m_ring->skip(readable * channels);
    m_ringConsumed += static_cast<std::int64_t>(readable);
    readable = 0;
    return false;
}

std::int64_t Player::sourceAtRingPosition() const noexcept {
    const auto stream = static_cast<double>(m_ringConsumed - m_segmentStart.ringFrame);
    return m_segmentStart.sourceFrame + std::llround(stream * m_segmentStart.speed);
}

void Player::publish(const Marker& marker, std::int64_t deviceFrame) noexcept {
    const auto lag = static_cast<double>(m_ringConsumed - marker.ringFrame);
    m_segmentStart = {m_ringConsumed, marker.sourceFrame + std::llround(lag * marker.speed), marker.track,
                      marker.seekGeneration, marker.speed};
    const Segment segment{deviceFrame, m_segmentStart.sourceFrame, marker.track, marker.seekGeneration,
                          marker.speed};
    // Full only if the UI stopped asking for positions for a long time; it then misses this one.
    m_heard->write(std::span<const Segment>(&segment, 1));
}

void Player::applyRamp(float* samples, std::size_t frames, double target) noexcept {
    if (m_currentVolume == target && target == 1.0) {
        return; // unity gain: leave the samples untouched (bit-perfect path)
    }
    const auto channels = static_cast<std::size_t>(m_channels);
    const double step = 1.0 / (kVolumeRampSeconds * m_outputSampleRate);
    for (std::size_t i = 0; i < frames; ++i) {
        if (m_currentVolume != target) {
            m_currentVolume = m_currentVolume < target ? std::min(target, m_currentVolume + step)
                                                       : std::max(target, m_currentVolume - step);
        }
        for (std::size_t c = 0; c < channels; ++c) {
            float& sample = samples[i * channels + c];
            sample = static_cast<float>(sample * m_currentVolume);
        }
    }
}

} // namespace opus::audio
