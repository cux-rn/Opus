// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/TagWriter.h"

#include "ToneWav.h"
#include "opus/audio/Decoder.h"
#include "opus/audio/PlayOrder.h"
#include "opus/audio/Tags.h"

#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <vector>

namespace opus::audio {
namespace {

struct ScopedTempDir {
    std::filesystem::path dir;

    explicit ScopedTempDir(const std::string& tag) {
        dir = std::filesystem::temp_directory_path() / ("opus_tagwriter_test_" + tag);
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir, ec);
    }

    ~ScopedTempDir() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

std::string readBytes(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

TEST(TagWriterTest, WritesTagsLosslesslyWithVerifiedBackup) {
    ScopedTempDir tmp("wav_roundtrip");
    const std::filesystem::path wav = tmp.dir / "sample.wav";
    constexpr std::int64_t kFrames = 4410; // 0.1 s stereo 44.1 kHz
    test::writeToneWav(wav, 0, kFrames);
    const std::string originalBytes = readBytes(wav);
    ASSERT_FALSE(originalBytes.empty());

    TagWriteRequest req;
    req.title = "Freedom Dive";
    req.artist = "xi";
    req.album = "Parousia";
    req.bpm = 222.22;

    const auto written = writeTagsWithBackup(wav, req);
    ASSERT_TRUE(written.has_value()) << written.error().message;
    EXPECT_EQ(written->updatedFields, 4);

    // Mandatory backup exists and matches original file byte-for-byte.
    ASSERT_TRUE(std::filesystem::exists(written->backupPath));
    EXPECT_EQ(readBytes(written->backupPath), originalBytes);

    // Tags are readable back from the remuxed container.
    const auto tags = readTags(wav);
    ASSERT_TRUE(tags.has_value()) << tags.error().message;
    EXPECT_EQ(tags->title, "Freedom Dive");
    EXPECT_EQ(tags->artist, "xi");
    EXPECT_EQ(tags->album, "Parousia");

    // Audio samples remain bit-for-bit identical (lossless stream-copy remux).
    auto dec = Decoder::open(wav);
    ASSERT_TRUE(dec.has_value()) << dec.error().message;
    std::vector<double> buf(static_cast<std::size_t>(kFrames * 2));
    std::int64_t totalRead = 0;
    while (totalRead < kFrames) {
        const auto got = (*dec)->read(std::span<double>(buf.data() + totalRead * 2,
                                                        static_cast<std::size_t>((kFrames - totalRead) * 2)));
        ASSERT_TRUE(got.has_value());
        if (*got == 0) {
            break;
        }
        totalRead += static_cast<std::int64_t>(*got);
    }
    ASSERT_EQ(totalRead, kFrames);
    for (std::int64_t i = 0; i < kFrames; i += 37) {
        EXPECT_NEAR(buf[static_cast<std::size_t>(i * 2)], test::toneValue(i), 1e-6);
    }
}

TEST(TagWriterTest, RejectsUnsupportedExtensionsWithoutTouchingFile) {
    ScopedTempDir tmp("unsupported");
    const std::filesystem::path dsf = tmp.dir / "track.dsf";
    {
        std::ofstream out(dsf, std::ios::binary);
        out << "DSD_PLACEHOLDER";
    }
    EXPECT_FALSE(canWriteTagsToFile(dsf));
    EXPECT_TRUE(canWriteTagsToFile(tmp.dir / "track.flac"));
    EXPECT_TRUE(canWriteTagsToFile(tmp.dir / "track.mp3"));

    TagWriteRequest req;
    req.title = "Should Not Write";
    const auto res = writeTagsWithBackup(dsf, req);
    EXPECT_FALSE(res.has_value());
    EXPECT_EQ(res.error().code, ErrorCode::Unsupported);
    EXPECT_EQ(readBytes(dsf), "DSD_PLACEHOLDER");

    int fileCount = 0;
    for (const auto& entry : std::filesystem::directory_iterator(tmp.dir)) {
        (void)entry;
        ++fileCount;
    }
    EXPECT_EQ(fileCount, 1); // No stray backup or temp file left behind
}

TEST(TagWriterTest, EmbedsMetadataInPlaceWithoutLeavingBackupFiles) {
    ScopedTempDir tmp("embed_inplace");
    const std::filesystem::path wav = tmp.dir / "download.wav";
    test::writeToneWav(wav, 0, 4410);

    TagWriteRequest req;
    req.title = "Ferry";
    req.artist = "Tsai Chin";
    req.album = "Folk Songs";

    const auto res = embedMetadataAndCoverInPlace(wav, req);
    ASSERT_TRUE(res.has_value()) << res.error().message;

    const auto tags = readTags(wav);
    ASSERT_TRUE(tags.has_value()) << tags.error().message;
    EXPECT_EQ(tags->title, "Ferry");
    EXPECT_EQ(tags->artist, "Tsai Chin");
    EXPECT_EQ(tags->album, "Folk Songs");

    int fileCount = 0;
    for (const auto& entry : std::filesystem::directory_iterator(tmp.dir)) {
        (void)entry;
        ++fileCount;
    }
    EXPECT_EQ(fileCount, 1); // No stray .bak or .tmp files
}

TEST(SmartCrossfadeTest, AdaptsToBeatCompatibilityAndPreservesGaplessAlbums) {
    // Same album: preserve gapless album transitions.
    EXPECT_DOUBLE_EQ(computeSmartCrossfadeSeconds(128.0, 128.0, 210.0, 200.0, true), 0.0);
    // Very short tracks: never swallow short interludes.
    EXPECT_DOUBLE_EQ(computeSmartCrossfadeSeconds(128.0, 128.0, 12.0, 200.0, false), 0.0);
    // Exact BPM match (120 BPM): 8 beats = 4.0 s.
    EXPECT_NEAR(computeSmartCrossfadeSeconds(120.0, 120.0, 180.0, 190.0, false), 4.0, 1e-6);
    // Half/double-time match (90 vs 180 BPM): 8 beats at 180 BPM = 2.667 s.
    EXPECT_NEAR(computeSmartCrossfadeSeconds(90.0, 180.0, 180.0, 190.0, false), 8.0 * 60.0 / 180.0, 1e-6);
    // Moderate tempo difference (~12%): 4-beat blend.
    const double mid = computeSmartCrossfadeSeconds(120.0, 134.0, 180.0, 190.0, false);
    EXPECT_GE(mid, 2.0);
    EXPECT_LE(mid, 4.5);
    // Clashing tempos: short 1.8 s blend.
    EXPECT_DOUBLE_EQ(computeSmartCrossfadeSeconds(100.0, 148.0, 180.0, 190.0, false), 1.8);
    // Missing BPM fallback.
    EXPECT_DOUBLE_EQ(computeSmartCrossfadeSeconds(0.0, 0.0, 180.0, 190.0, false), 3.0);
    EXPECT_DOUBLE_EQ(computeSmartCrossfadeSeconds(0.0, 0.0, 45.0, 190.0, false), 1.5);
}

} // namespace
} // namespace opus::audio
