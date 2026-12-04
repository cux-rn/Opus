// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/AudioHash.h"

#include "ToneWav.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace opus::audio {
namespace {

class AudioHashFixture : public ::testing::Test {
protected:
    void SetUp() override {
        m_dir = std::filesystem::temp_directory_path() / "opus_audio_hash_test";
        std::error_code ec;
        std::filesystem::remove_all(m_dir, ec);
        std::filesystem::create_directories(m_dir, ec);
    }
    void TearDown() override {
        std::error_code ec;
        std::filesystem::remove_all(m_dir, ec);
    }

    /// Appends a standard RIFF LIST/INFO metadata chunk to an existing WAV file without touching
    /// its PCM audio payload, updating the outer RIFF chunk size accordingly.
    static void appendWavInfoTag(const std::filesystem::path& path, const std::string& title) {
        std::ifstream in(path, std::ios::binary);
        std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        in.close();
        ASSERT_GE(bytes.size(), 44u);

        std::string padded = title;
        padded.push_back('\0');
        if ((padded.size() % 2u) != 0u) {
            padded.push_back('\0');
        }

        const auto subSize = static_cast<std::uint32_t>(padded.size());
        const auto listSize = static_cast<std::uint32_t>(4u + 8u + subSize);

        auto appendU32 = [&bytes](std::uint32_t v) {
            for (int i = 0; i < 4; ++i) {
                bytes.push_back(static_cast<char>((v >> (i * 8)) & 0xFFu));
            }
        };
        auto appendTag = [&bytes](const char tag[4]) {
            bytes.insert(bytes.end(), tag, tag + 4);
        };

        appendTag("LIST");
        appendU32(listSize);
        appendTag("INFO");
        appendTag("INAM");
        appendU32(subSize);
        bytes.insert(bytes.end(), padded.begin(), padded.end());

        // Patch RIFF size (total bytes - 8)
        const auto riffSize = static_cast<std::uint32_t>(bytes.size() - 8u);
        for (int i = 0; i < 4; ++i) {
            bytes[4u + static_cast<std::size_t>(i)] = static_cast<char>((riffSize >> (i * 8)) & 0xFFu);
        }

        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }

    std::filesystem::path m_dir;
};

TEST_F(AudioHashFixture, IdenticalAudioWithDifferentContainerMetadataProducesSameHash) {
    const auto plainPath = test::writeToneWav(m_dir / "folder_a.wav", 0, 22050);
    const auto taggedPath = test::writeToneWav(m_dir / "folder_b.wav", 0, 22050);
    appendWavInfoTag(taggedPath, "Completely Different Tag Title (Remastered 2026)");

    // Confirm files truly differ in size/bytes on disk.
    ASSERT_NE(std::filesystem::file_size(plainPath), std::filesystem::file_size(taggedPath));

    const auto hashA = computeAudioHash(plainPath);
    const auto hashB = computeAudioHash(taggedPath);
    ASSERT_TRUE(hashA.has_value()) << hashA.error().message;
    ASSERT_TRUE(hashB.has_value()) << hashB.error().message;

    EXPECT_EQ(hashA->size(), 32u);
    EXPECT_TRUE(std::all_of(hashA->begin(), hashA->end(),
                            [](unsigned char c) { return std::isxdigit(c) && !std::isupper(c); }));
    EXPECT_EQ(*hashA, *hashB);
}

TEST_F(AudioHashFixture, DifferentAudioProducesDifferentHash) {
    const auto toneA = test::writeToneWav(m_dir / "a.wav", 0, 22050, 44100);
    const auto toneB = test::writeIndexWav(m_dir / "b.wav", 0, 22050);

    const auto hashA = computeAudioHash(toneA);
    const auto hashB = computeAudioHash(toneB);
    ASSERT_TRUE(hashA.has_value()) << hashA.error().message;
    ASSERT_TRUE(hashB.has_value()) << hashB.error().message;

    EXPECT_EQ(hashA->size(), 32u);
    EXPECT_EQ(hashB->size(), 32u);
    EXPECT_NE(*hashA, *hashB);
}

TEST_F(AudioHashFixture, CueSubrangesProduceDistinctDeterministicHashes) {
    const auto albumWav = test::writeIndexWav(m_dir / "album.wav", 0, 44100);

    const auto track1a = computeAudioHash(albumWav, 0.0, 0.4);
    const auto track1b = computeAudioHash(albumWav, 0.0, 0.4);
    const auto track2 = computeAudioHash(albumWav, 0.5, 0.9);
    ASSERT_TRUE(track1a.has_value()) << track1a.error().message;
    ASSERT_TRUE(track1b.has_value()) << track1b.error().message;
    ASSERT_TRUE(track2.has_value()) << track2.error().message;

    EXPECT_EQ(*track1a, *track1b);
    EXPECT_NE(*track1a, *track2);
}

} // namespace
} // namespace opus::audio
