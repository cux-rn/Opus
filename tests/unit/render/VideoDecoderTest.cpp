// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/render/VideoDecoder.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <vector>

namespace opus::render {
namespace {

class VideoDecoderFixture : public ::testing::Test {
protected:
    void SetUp() override {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        m_dir = std::filesystem::temp_directory_path() / ("opus_vid_test_" + std::to_string(stamp));
        std::filesystem::create_directories(m_dir);
    }

    void TearDown() override {
        std::error_code ec;
        std::filesystem::remove_all(m_dir, ec);
    }

    /// Writes a minimal valid YUV4MPEG2 (.y4m) video with `frameCount` solid-luma frames at 25 fps.
    std::filesystem::path writeSyntheticY4m(const char* name, int w, int h, int frameCount) const {
        const std::filesystem::path path = m_dir / name;
        std::ofstream out(path, std::ios::binary);
        out << "YUV4MPEG2 W" << w << " H" << h << " F25:1 Ip A1:1 C420jpeg\n";
        const std::size_t ySize = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
        const std::size_t uvSize = ySize / 4u;
        for (int f = 0; f < frameCount; ++f) {
            out << "FRAME\n";
            const auto luma = static_cast<char>(32 + (f * 20) % 180);
            const std::vector<char> yPlane(ySize, luma);
            const std::vector<char> uvPlane(uvSize * 2u, static_cast<char>(128));
            out.write(yPlane.data(), static_cast<std::streamsize>(yPlane.size()));
            out.write(uvPlane.data(), static_cast<std::streamsize>(uvPlane.size()));
        }
        return path;
    }

    std::filesystem::path m_dir;
};

TEST_F(VideoDecoderFixture, FailsCleanlyOnMissingOrCorruptFile) {
    VideoDecoder decoder;
    EXPECT_FALSE(decoder.isOpen());
    EXPECT_FALSE(decoder.open(m_dir / "missing.mp4").has_value());

    const auto corrupt = m_dir / "garbage.mp4";
    std::ofstream(corrupt, std::ios::binary) << "not a video file";
    EXPECT_FALSE(decoder.open(corrupt).has_value());
    EXPECT_FALSE(decoder.isOpen());

    VideoFrame frame;
    EXPECT_FALSE(decoder.decodeAt(0.0, frame));
}

TEST_F(VideoDecoderFixture, DecodesFramesRespectsCapsAndSeeksCleanly) {
    const auto videoPath = writeSyntheticY4m("sample.y4m", 64, 32, 30);

    VideoDecoder decoder;
    const auto opened = decoder.open(videoPath, 32, 32);
    ASSERT_TRUE(opened.has_value()) << opened.error().message;
    EXPECT_TRUE(decoder.isOpen());
    EXPECT_EQ(decoder.width(), 32);
    EXPECT_EQ(decoder.height(), 16); // aspect-ratio preserved from 64x32

    VideoFrame frame;
    ASSERT_TRUE(decoder.decodeAt(0.0, frame));
    EXPECT_EQ(frame.width, 32);
    EXPECT_EQ(frame.height, 16);
    EXPECT_EQ(frame.rgba.size(), static_cast<std::size_t>(32 * 16 * 4));
    const std::uint8_t firstLuma = frame.rgba[0];

    // Advance forward to 0.4 s (frame 10) -> luma should change noticeably.
    ASSERT_TRUE(decoder.decodeAt(0.4, frame));
    EXPECT_NE(frame.rgba[0], firstLuma);

    // Seek backwards to 0.0 s -> recovers the first frame cleanly.
    ASSERT_TRUE(decoder.decodeAt(0.0, frame));
    EXPECT_EQ(frame.rgba[0], firstLuma);

    decoder.close();
    EXPECT_FALSE(decoder.isOpen());
}

} // namespace
} // namespace opus::render
