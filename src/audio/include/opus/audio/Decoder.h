// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/core/Result.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace opus::audio {

/// What the file contains, before any conversion (shown in the signal-path panel).
struct SourceFormat {
    int sampleRate = 0;
    int channels = 0;
    int bitsPerSample = 0; ///< Bits of the coded samples (16, 24, 32); 0 for lossy codecs.
    bool floatingPoint = false;
    bool lossless = false;
    std::string codec;        ///< FFmpeg codec name, e.g. "flac", "mp3".
    std::int64_t bitRate = 0; ///< bits per second, 0 when unknown
};

/// Optional HTTP(S) stream open parameters (proxy, custom headers, live-radio ICY hint, cancel flag).
struct StreamOpenOptions {
    std::string httpProxy;
    std::vector<std::pair<std::string, std::string>> headers;
    bool isLiveHint = false;
    std::shared_ptr<std::atomic_bool> cancelFlag;
};

/// Decodes one audio file to interleaved 64-bit float samples at the file's own sample rate and
/// channel count (ARCHITECTURE §4.1: the DSP graph runs in double precision; resampling is a
/// later, explicit stage). Encoder delay and padding are removed, so consecutive tracks join
/// without gaps.
/// [thread: audio-proc] — never call from the real-time thread.
class Decoder {
public:
    virtual ~Decoder() = default;

    /// Returns true if `value` starts with `http://` or `https://` (case-insensitive).
    [[nodiscard]] static bool isStreamUrl(std::string_view value) noexcept;

    /// Opens `path` and prepares the best audio stream (also accepts `http://`/`https://` URLs).
    [[nodiscard]] static Result<std::unique_ptr<Decoder>> open(const std::filesystem::path& path);

    /// Opens an HTTP(S) live radio / audio stream URL with optional `httpProxy` (`http://host:port`).
    [[nodiscard]] static Result<std::unique_ptr<Decoder>> openUrl(std::string_view url,
                                                                  std::string_view httpProxy = {});

    /// Opens an HTTP(S) stream URL with custom headers, proxy, live hint, and interrupt flag.
    [[nodiscard]] static Result<std::unique_ptr<Decoder>> openUrl(std::string_view url,
                                                                  const StreamOpenOptions& options);

    [[nodiscard]] virtual const SourceFormat& format() const = 0;

    /// Duration in frames as declared by the container; exact for PCM and FLAC, an estimate for
    /// some lossy files. Returns -1 when unknown (e.g. live HTTP radio streams).
    [[nodiscard]] virtual std::int64_t durationFrames() const = 0;

    /// True when decoding an HTTP(S) network stream rather than a local file.
    [[nodiscard]] virtual bool isLiveStream() const { return false; }

    /// Current live ICY/Shoutcast `StreamTitle` (or `icy-name`) metadata, if reported by the stream.
    [[nodiscard]] virtual std::string streamTitle() const { return {}; }

    /// Fills `out` (interleaved, format().channels per frame) and returns the number of frames
    /// written. 0 means end of stream.
    [[nodiscard]] virtual Result<std::size_t> read(std::span<double> out) = 0;

    /// Positions so that the next read() starts at `frame` (sample-accurate).
    [[nodiscard]] virtual Result<void> seek(std::int64_t frame) = 0;
};

} // namespace opus::audio
