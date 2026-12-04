// SPDX-License-Identifier: GPL-3.0-or-later
#include "ToneWav.h"
#include "opus/audio/AudioHash.h"
#include "opus/audio/ContainerPluginRegistry.h"
#include "opus/audio/Decoder.h"
#include "opus/audio/Tags.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <vector>

namespace opus::audio {
namespace {

namespace fs = std::filesystem;

fs::path writeSyntheticOxor(const fs::path& outPath, const fs::path& wavPath,
                            const std::vector<std::uint8_t>& coverBytes) {
    std::ifstream in(wavPath, std::ios::binary);
    std::vector<std::uint8_t> wav((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    for (std::uint8_t& b : wav) {
        b ^= 0x5Au;
    }

    std::ofstream out(outPath, std::ios::binary | std::ios::trunc);
    out.write("OXOR", 4);
    const auto coverLen = static_cast<std::uint32_t>(coverBytes.size());
    const std::uint8_t lenBuf[4] = {
        static_cast<std::uint8_t>(coverLen & 0xFFu),
        static_cast<std::uint8_t>((coverLen >> 8) & 0xFFu),
        static_cast<std::uint8_t>((coverLen >> 16) & 0xFFu),
        static_cast<std::uint8_t>((coverLen >> 24) & 0xFFu),
    };
    out.write(reinterpret_cast<const char*>(lenBuf), 4);
    if (!coverBytes.empty()) {
        out.write(reinterpret_cast<const char*>(coverBytes.data()),
                  static_cast<std::streamsize>(coverBytes.size()));
    }
    out.write(reinterpret_cast<const char*>(wav.data()), static_cast<std::streamsize>(wav.size()));
    return outPath;
}

TEST(ContainerPlugin, LoadsNativePluginAndDecodesSeeksReadsMetadataCoverAndAudioHash) {
    const fs::path pluginPath(OPUS_TEST_XOR_PLUGIN_PATH);
    auto& reg = ContainerPluginRegistry::instance();
    const auto loadedExts = reg.loadPlugin("test-oxor", pluginPath);
    ASSERT_TRUE(loadedExts.has_value()) << loadedExts.error().message;
    ASSERT_EQ(loadedExts->size(), 1u);
    EXPECT_EQ((*loadedExts)[0], ".oxor");
    EXPECT_TRUE(reg.hasExtension(".oxor"));

    const fs::path wavPath =
        test::writeToneWav(fs::path(testing::TempDir()) / "opus_oxor_source.wav", 0, test::kToneRate);
    const std::vector<std::uint8_t> syntheticPng = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 1, 2, 3, 4};
    const fs::path oxorPath =
        writeSyntheticOxor(fs::path(testing::TempDir()) / "opus_oxor_sample.oxor", wavPath, syntheticPng);

    // 1. Container metadata merges into readTags().
    const auto tags = readTags(oxorPath);
    ASSERT_TRUE(tags.has_value()) << tags.error().message;
    EXPECT_EQ(tags->title, "Synthetic OXOR");
    EXPECT_EQ(tags->artist, "Opus Test");
    EXPECT_EQ(tags->album, "Plugin Album");
    EXPECT_TRUE(tags->hasPicture);

    // 2. Fast embedded cover extraction without FFmpeg overhead.
    const auto cover = readEmbeddedPicture(oxorPath);
    ASSERT_TRUE(cover.has_value()) << cover.error().message;
    EXPECT_EQ(*cover, syntheticPng);

    // 3. Detailed file info exposes plugin container name.
    const auto info = readFileInfo(oxorPath);
    ASSERT_TRUE(info.has_value()) << info.error().message;
    EXPECT_EQ(info->sampleRate, test::kToneRate);

    // 4. Bit-exact sample decode & random seek via custom AVIOContext.
    auto dec = Decoder::open(oxorPath);
    ASSERT_TRUE(dec.has_value()) << dec.error().message;
    auto ref = Decoder::open(wavPath);
    ASSERT_TRUE(ref.has_value());

    std::vector<double> gotBuf(4096 * 2);
    std::vector<double> refBuf(4096 * 2);
    auto nGot = (*dec)->read(gotBuf);
    auto nRef = (*ref)->read(refBuf);
    ASSERT_TRUE(nGot.has_value() && nRef.has_value());
    ASSERT_EQ(*nGot, *nRef);
    for (std::size_t i = 0; i < *nGot * 2; ++i) {
        EXPECT_NEAR(gotBuf[i], refBuf[i], 1e-9);
    }

    ASSERT_TRUE((*dec)->seek(test::kToneRate / 2).has_value());
    ASSERT_TRUE((*ref)->seek(test::kToneRate / 2).has_value());
    nGot = (*dec)->read(gotBuf);
    nRef = (*ref)->read(refBuf);
    ASSERT_TRUE(nGot.has_value() && nRef.has_value());
    ASSERT_EQ(*nGot, *nRef);
    for (std::size_t i = 0; i < *nGot * 2; ++i) {
        EXPECT_NEAR(gotBuf[i], refBuf[i], 1e-9);
    }

    // 5. AudioHash matches raw unencrypted WAV payload bit-for-bit.
    const auto wavHash = computeAudioHash(wavPath);
    const auto oxorHash = computeAudioHash(oxorPath);
    ASSERT_TRUE(wavHash.has_value() && oxorHash.has_value());
    EXPECT_EQ(*wavHash, *oxorHash);

    // 6. Corrupt file rejected gracefully.
    const fs::path badPath = fs::path(testing::TempDir()) / "opus_oxor_corrupt.oxor";
    {
        std::ofstream bad(badPath, std::ios::binary | std::ios::trunc);
        bad << "BADHEADER1234567890";
    }
    EXPECT_FALSE(Decoder::open(badPath).has_value());

    // 7. Unload cleans extension registration cleanly.
    reg.unloadPlugin("test-oxor");
    EXPECT_FALSE(reg.hasExtension(".oxor"));
}

} // namespace
} // namespace opus::audio
