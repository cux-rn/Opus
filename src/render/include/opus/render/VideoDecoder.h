// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/core/Result.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

namespace opus::render {

/// One decoded RGBA8888 video frame (tightly packed, 4 bytes per pixel).
struct VideoFrame {
    int width = 0;
    int height = 0;
    double ptsSeconds = 0.0;
    std::vector<std::uint8_t> rgba;
};

/// Synchronized FFmpeg video decoder for osu! beatmap background videos.
/// Pure C++, no Qt; designed to run on a dedicated worker thread so the UI thread never blocks
/// on demuxing, decoding or colorspace conversion.
class VideoDecoder {
public:
    VideoDecoder();
    ~VideoDecoder();
    VideoDecoder(const VideoDecoder&) = delete;
    VideoDecoder& operator=(const VideoDecoder&) = delete;
    VideoDecoder(VideoDecoder&&) noexcept;
    VideoDecoder& operator=(VideoDecoder&&) noexcept;

    /// Opens `path` and prepares an RGBA8888 scaler capped to `maxWidth` × `maxHeight` while
    /// keeping aspect ratio.
    [[nodiscard]] Result<void> open(const std::filesystem::path& path, int maxWidth = 1280,
                                    int maxHeight = 720);
    void close();

    [[nodiscard]] bool isOpen() const;
    [[nodiscard]] int width() const;
    [[nodiscard]] int height() const;
    [[nodiscard]] double durationSeconds() const;

    /// Advances or seeks to `targetSeconds` (in video timeline seconds, >= 0).
    /// Returns true and fills `outFrame` when a new frame should be displayed; returns false when
    /// the previously delivered frame is still current or the video has ended.
    [[nodiscard]] bool decodeAt(double targetSeconds, VideoFrame& outFrame);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace opus::render
