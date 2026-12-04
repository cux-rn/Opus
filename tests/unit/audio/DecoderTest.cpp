// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/Decoder.h"

#include "ToneWav.h"
#include "opus/audio/Tags.h"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <vector>

namespace opus::audio {
namespace {

using test::kToneChannels;
using test::kToneRate;
using test::toneValue;

constexpr std::int64_t kFrames = kToneRate; // one second

std::filesystem::path toneFile() {
    return test::writeToneWav(std::filesystem::path(testing::TempDir()) / "opus_decoder_tone.wav", 0,
                              kFrames);
}

TEST(Decoder, ReportsSourceFormat) {
    auto decoder = Decoder::open(toneFile());
    ASSERT_TRUE(decoder.has_value()) << decoder.error().message;
    const SourceFormat& f = (*decoder)->format();
    EXPECT_EQ(f.sampleRate, kToneRate);
    EXPECT_EQ(f.channels, kToneChannels);
    EXPECT_EQ(f.bitsPerSample, 16);
    EXPECT_TRUE(f.lossless);
    EXPECT_FALSE(f.floatingPoint);
    EXPECT_EQ(f.codec, "pcm_s16le");
    EXPECT_EQ((*decoder)->durationFrames(), kFrames);
}

TEST(Decoder, DecodesEveryFrameExactly) {
    auto decoder = Decoder::open(toneFile());
    ASSERT_TRUE(decoder.has_value());
    std::vector<double> buffer(1000 * kToneChannels);
    std::int64_t total = 0;
    while (true) {
        auto n = (*decoder)->read(buffer);
        ASSERT_TRUE(n.has_value()) << n.error().message;
        if (*n == 0) {
            break;
        }
        for (std::size_t i = 0; i < *n; ++i) {
            ASSERT_NEAR(buffer[i * kToneChannels], toneValue(total + static_cast<std::int64_t>(i)), 1e-9);
        }
        total += static_cast<std::int64_t>(*n);
    }
    EXPECT_EQ(total, kFrames);
}

TEST(Decoder, SeekIsSampleAccurate) {
    auto decoder = Decoder::open(toneFile());
    ASSERT_TRUE(decoder.has_value());
    for (const std::int64_t target : {22050LL, 12345LL, 0LL, 44000LL}) {
        ASSERT_TRUE((*decoder)->seek(target).has_value());
        std::vector<double> buffer(64 * kToneChannels);
        auto n = (*decoder)->read(buffer);
        ASSERT_TRUE(n.has_value());
        ASSERT_GT(*n, 0u);
        for (std::size_t i = 0; i < *n; ++i) {
            ASSERT_NEAR(buffer[i * kToneChannels], toneValue(target + static_cast<std::int64_t>(i)), 1e-9)
                << "after seek to " << target;
        }
    }
}

TEST(Decoder, MissingFileIsNotFound) {
    auto decoder = Decoder::open(std::filesystem::path(testing::TempDir()) / "does-not-exist.flac");
    ASSERT_FALSE(decoder.has_value());
    EXPECT_EQ(decoder.error().code, ErrorCode::NotFound);
}

TEST(Decoder, NonAudioFileIsRejected) {
    const auto path = std::filesystem::path(testing::TempDir()) / "opus_not_audio.txt";
    std::ofstream(path) << "this is not audio";
    EXPECT_FALSE(Decoder::open(path).has_value());
}

TEST(Decoder, DecodesSyntheticDsd64DsfAndReportsHiResFormat) {
    const auto path = std::filesystem::path(testing::TempDir()) / "opus_test_dsd64.dsf";
    constexpr std::uint32_t kBlockBytes = 4096;
    constexpr std::uint32_t kChannels = 2;
    constexpr std::uint64_t kDataPayload = static_cast<std::uint64_t>(kBlockBytes) * kChannels;
    constexpr std::uint64_t kTotalSize = 28 + 52 + 12 + kDataPayload;
    constexpr std::uint64_t kSampleCount = static_cast<std::uint64_t>(kBlockBytes) * 8;

    auto writeU32 = [](std::ofstream& f, std::uint32_t v) {
        const char b[4] = {
            static_cast<char>(v & 0xFFu),
            static_cast<char>((v >> 8) & 0xFFu),
            static_cast<char>((v >> 16) & 0xFFu),
            static_cast<char>((v >> 24) & 0xFFu),
        };
        f.write(b, 4);
    };
    auto writeU64 = [](std::ofstream& f, std::uint64_t v) {
        char b[8];
        for (int i = 0; i < 8; ++i) {
            b[i] = static_cast<char>((v >> (i * 8)) & 0xFFu);
        }
        f.write(b, 8);
    };

    {
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(f.good());
        // DSD chunk (28 bytes)
        f.write("DSD ", 4);
        writeU64(f, 28);
        writeU64(f, kTotalSize);
        writeU64(f, 0);
        // fmt chunk (52 bytes)
        f.write("fmt ", 4);
        writeU64(f, 52);
        writeU32(f, 1); // format version
        writeU32(f, 0); // DSD raw
        writeU32(f, 2); // stereo
        writeU32(f, kChannels);
        writeU32(f, 2822400); // DSD64 (2.8224 MHz)
        writeU32(f, 1);       // LSB first
        writeU64(f, kSampleCount);
        writeU32(f, kBlockBytes);
        writeU32(f, 0);
        // data chunk (12 + payload)
        f.write("data", 4);
        writeU64(f, 12 + kDataPayload);
        const std::vector<char> silence(kDataPayload, static_cast<char>(0x69));
        f.write(silence.data(), static_cast<std::streamsize>(silence.size()));
    }

    auto decoder = Decoder::open(path);
    ASSERT_TRUE(decoder.has_value()) << decoder.error().message;
    const SourceFormat& fmt = (*decoder)->format();
    EXPECT_EQ(fmt.codec, "DSD64");
    EXPECT_TRUE(fmt.lossless);
    EXPECT_EQ(fmt.channels, 2);
    EXPECT_EQ(fmt.sampleRate, 352800);
    EXPECT_EQ(fmt.bitsPerSample, 0);

    std::vector<double> pcm(512 * kChannels);
    auto readFrames = (*decoder)->read(pcm);
    ASSERT_TRUE(readFrames.has_value()) << readFrames.error().message;
    ASSERT_GT(*readFrames, 0u);
    for (std::size_t i = 0; i < (*readFrames) * kChannels; ++i) {
        ASSERT_TRUE(std::isfinite(pcm[i]));
    }

    auto fileInfo = readFileInfo(path);
    ASSERT_TRUE(fileInfo.has_value()) << fileInfo.error().message;
    EXPECT_EQ(fileInfo->codec, "DSD64");
    EXPECT_TRUE(fileInfo->lossless);
    EXPECT_EQ(fileInfo->sampleRate, 352800);
    EXPECT_EQ(fileInfo->channels, 2);
}

} // namespace
} // namespace opus::audio
