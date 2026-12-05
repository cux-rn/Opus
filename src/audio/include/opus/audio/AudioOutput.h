// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/core/Result.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace opus::audio {

/// What the real-time thread pulls audio from (ARCHITECTURE §4.1).
class RenderSource {
public:
    virtual ~RenderSource() = default;

    /// Fills `out` with interleaved float samples (frames × channels). Must not block, allocate,
    /// lock, log or throw: it runs on the real-time thread.
    /// [thread: audio-rt]
    virtual void render(std::span<float> out) noexcept = 0;
};

enum class ShareMode {
    Shared,    ///< Through the system mixer; follows the default device.
    Exclusive, ///< Owns the device; required for bit-perfect output.
};

struct OutputDeviceInfo {
    std::string id;   ///< Platform endpoint ID (empty = system default).
    std::string name; ///< Human-readable friendly name (UTF-8).
    bool isDefault = false;
};

struct OutputOptions {
    ShareMode mode = ShareMode::Shared;
    /// Specific device ID from AudioOutput::listDevices(); empty uses the system default device.
    std::string deviceId;
    int sampleRate = 48000;
    int channels = 2;
    /// Bit depth of lossless integer sources (16, 24, 32), 0 otherwise. Exclusive mode uses it
    /// to send the source's own sample format to the device (bit-perfect, PRODUCT §3.1).
    int sourceBits = 0;
    bool sourceIsFloat = false;
    /// Device buffer length. Shared mode on Windows rounds this to the engine period.
    int bufferMilliseconds = 40;
};

/// The sample format the device stream actually runs in (for the signal-path panel).
enum class DeviceSampleType {
    Float32,
    Int16,
    Int24In32, ///< 24 valid bits in a 32-bit container
    Int32,
};

/// Device-side playback position (ARCHITECTURE §4.2).
struct OutputPosition {
    /// Frames that have actually reached the device since start(), counted in the order
    /// RenderSource::render() produced them (frame 0 = the first frame of the first render()).
    std::int64_t framesPlayed = 0;
    double seconds = 0.0;
    /// Monotonic host clock timestamp (seconds) corresponding to `seconds` / `framesPlayed`
    /// (same timebase as `PlaybackClock::monotonicHostSeconds()`). `<= 0` when unavailable.
    double hostTimeSeconds = 0.0;
    /// True when the audio backend extrapolated `seconds` forward from the driver QPC timestamp.
    bool extrapolated = false;
};

/// An audio device stream. One instance plays one format; reopen to change it.
/// [thread: ui / audio-proc] for every method; the stream itself runs its own real-time thread.
class AudioOutput {
public:
    virtual ~AudioOutput() = default;

    /// The platform's default output (WASAPI on Windows).
    [[nodiscard]] static std::unique_ptr<AudioOutput> createDefault();
    /// Enumerates active audio render endpoints on this machine (WASAPI on Windows).
    [[nodiscard]] static std::vector<OutputDeviceInfo> listDevices();

    /// RAII handle for OS audio endpoint hot-plug / default-device change notifications.
    class DeviceWatcher {
    public:
        virtual ~DeviceWatcher() = default;
    };

    /// Watches audio render endpoints for plug/unplug and default-device changes.
    /// `onChanged(bool defaultDeviceChanged)` may fire on a platform worker thread.
    [[nodiscard]] static std::unique_ptr<DeviceWatcher>
    watchDevices(std::function<void(bool defaultDeviceChanged)> onChanged);

    [[nodiscard]] virtual Result<void> open(const OutputOptions& options) = 0;
    [[nodiscard]] virtual Result<void> start(RenderSource& source) = 0;
    virtual void stop() = 0;
    virtual void close() = 0;

    [[nodiscard]] virtual OutputPosition position() const = 0;
    /// Human-readable device name, for the signal-path panel.
    [[nodiscard]] virtual std::string deviceName() const = 0;
    /// Sample format of the open device stream.
    [[nodiscard]] virtual DeviceSampleType sampleType() const { return DeviceSampleType::Float32; }
    /// Stream buffer duration in seconds (used to auto-align dual-output mirror latency); 0 if unknown.
    [[nodiscard]] virtual double bufferLatencySeconds() const noexcept { return 0.0; }
    /// True if the active audio stream stalled or lost its device unexpectedly while playing.
    [[nodiscard]] virtual bool stalled() const noexcept { return false; }
};

} // namespace opus::audio
