// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/BeatGridEstimator.h"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <vector>

namespace opus::audio {
namespace {

std::vector<float> makeSyntheticBeatEnvelope(double bpm, double offsetMs, double durationSec,
                                             double hopMs = 10.0) {
    const auto n = static_cast<std::size_t>(std::ceil((durationSec * 1000.0) / hopMs));
    std::vector<float> env(n, 0.02f);
    const double beatMs = 60000.0 / bpm;
    for (double tMs = offsetMs; tMs < durationSec * 1000.0; tMs += beatMs) {
        const auto center = static_cast<int>(std::llround(tMs / hopMs));
        for (int d = -2; d <= 2; ++d) {
            const int idx = center + d;
            if (idx >= 0 && idx < static_cast<int>(n)) {
                const float pulse = std::exp(-0.5f * static_cast<float>(d * d) / 0.8f);
                env[static_cast<std::size_t>(idx)] += pulse;
            }
        }
    }
    return env;
}

TEST(BeatGridEstimator, LocksOnto128BpmAndExactPhaseOffset) {
    constexpr double kBpm = 128.0;
    constexpr double kBeatMs = 60000.0 / kBpm; // 468.75 ms
    constexpr double kOffsetMs = 230.0;

    const auto env = makeSyntheticBeatEnvelope(kBpm, kOffsetMs, 24.0);
    const BeatGrid grid = estimateBeatGridFromEnvelope(env, 10.0);

    EXPECT_NEAR(grid.beatLengthMs, kBeatMs, 3.0);
    const double phaseErr = std::min(std::abs(grid.offsetMs - kOffsetMs),
                                     std::abs(std::abs(grid.offsetMs - kOffsetMs) - grid.beatLengthMs));
    EXPECT_LT(phaseErr, 15.0);
    EXPECT_GT(grid.confidence, 0.5);
}

TEST(BeatGridEstimator, LocksOnto175BpmDrumAndBassTempo) {
    constexpr double kBpm = 175.0;
    constexpr double kBeatMs = 60000.0 / kBpm; // 342.857 ms
    constexpr double kOffsetMs = 115.0;

    const auto env = makeSyntheticBeatEnvelope(kBpm, kOffsetMs, 24.0);
    const BeatGrid grid = estimateBeatGridFromEnvelope(env, 10.0);

    EXPECT_NEAR(grid.beatLengthMs, kBeatMs, 3.0);
    const double phaseErr = std::min(std::abs(grid.offsetMs - kOffsetMs),
                                     std::abs(std::abs(grid.offsetMs - kOffsetMs) - grid.beatLengthMs));
    EXPECT_LT(phaseErr, 15.0);
    EXPECT_GT(grid.confidence, 0.5);
}

TEST(BeatGridEstimator, LocksOnto180BpmKickSnareAlternation) {
    constexpr double kBpm = 180.0;
    constexpr double kBeatMs = 60000.0 / kBpm; // 333.333 ms
    constexpr double kOffsetMs = 154.0;
    constexpr double kHopMs = 10.0;
    constexpr double kDurSec = 40.0;

    const auto n = static_cast<std::size_t>(std::ceil((kDurSec * 1000.0) / kHopMs));
    std::vector<float> env(n, 0.02f);
    int beatNum = 0;
    for (double tMs = kOffsetMs; tMs < kDurSec * 1000.0; tMs += kBeatMs, ++beatNum) {
        // Kicks on even beats (1.0), slightly softer snares on odd beats (0.72) — must NOT halve to 90 BPM!
        const float amp = (beatNum % 2 == 0) ? 1.0f : 0.72f;
        const auto center = static_cast<int>(std::llround(tMs / kHopMs));
        for (int d = -2; d <= 2; ++d) {
            const int idx = center + d;
            if (idx >= 0 && idx < static_cast<int>(n)) {
                env[static_cast<std::size_t>(idx)] +=
                    amp * std::exp(-0.5f * static_cast<float>(d * d) / 0.8f);
            }
        }
    }

    const BeatGrid grid = estimateBeatGridFromEnvelope(env, kHopMs);
    EXPECT_NEAR(grid.beatLengthMs, kBeatMs, 1.5);
    const double phaseErr = std::min(std::abs(grid.offsetMs - kOffsetMs),
                                     std::abs(std::abs(grid.offsetMs - kOffsetMs) - grid.beatLengthMs));
    EXPECT_LT(phaseErr, 10.0);
    EXPECT_FALSE(grid.segments.empty());
    EXPECT_GT(grid.confidence, 0.5);
}

TEST(BeatGridEstimator, TracksTempoShiftWithPiecewiseSegments) {
    constexpr double kHopMs = 10.0;
    constexpr double kDurSec = 50.0;
    const auto n = static_cast<std::size_t>(std::ceil((kDurSec * 1000.0) / kHopMs));
    std::vector<float> env(n, 0.01f);

    double tMs = 200.0;
    while (tMs < kDurSec * 1000.0) {
        const double beatMs = (tMs < 25000.0) ? (60000.0 / 128.0) : (60000.0 / 150.0);
        const auto center = static_cast<int>(std::llround(tMs / kHopMs));
        for (int d = -2; d <= 2; ++d) {
            const int idx = center + d;
            if (idx >= 0 && idx < static_cast<int>(n)) {
                env[static_cast<std::size_t>(idx)] += std::exp(-0.5f * static_cast<float>(d * d) / 0.8f);
            }
        }
        tMs += beatMs;
    }

    const BeatGrid grid = estimateBeatGridFromEnvelope(env, kHopMs);
    ASSERT_GE(grid.segments.size(), 2u);
    EXPECT_NEAR(grid.segments.front().beatLengthMs, 60000.0 / 128.0, 12.0);
    EXPECT_NEAR(grid.segments.back().beatLengthMs, 60000.0 / 150.0, 12.0);
}

TEST(BeatGridEstimator, LocksOntoTrueMetricalDownbeatDespiteSyncopatedKick) {
    // Models wa-rock / anime-rock tracks like Koi Kou Enishi (144 BPM = 416.67 ms):
    // true beat at 135 ms + 8th-note offbeats at +208.33 ms, plus a heavy syncopated bass hit
    // +90 ms after the downbeat whose half-beat partner is empty.
    constexpr double kBpm = 144.0;
    constexpr double kBeatMs = 60000.0 / kBpm; // 416.667 ms
    constexpr double kTrueOffsetMs = 135.0;
    constexpr double kHopMs = 10.0;
    constexpr double kDurSec = 45.0;

    const auto n = static_cast<std::size_t>(std::ceil((kDurSec * 1000.0) / kHopMs));
    std::vector<float> env(n, 0.01f);
    auto addPulse = [&](double tMs, float amp) {
        const auto center = static_cast<int>(std::llround(tMs / kHopMs));
        for (int d = -2; d <= 2; ++d) {
            const int idx = center + d;
            if (idx >= 0 && idx < static_cast<int>(n)) {
                env[static_cast<std::size_t>(idx)] +=
                    amp * std::exp(-0.5f * static_cast<float>(d * d) / 0.7f);
            }
        }
    };
    for (double tMs = kTrueOffsetMs; tMs < kDurSec * 1000.0; tMs += kBeatMs) {
        addPulse(tMs, 0.90f);                 // True quarter-note beat
        addPulse(tMs + 90.0, 0.96f);          // Slightly louder off-grid syncopated bass hit
        addPulse(tMs + kBeatMs * 0.5, 0.65f); // 8th-note offbeat partner aligned with true beat
    }

    const BeatGrid grid = estimateBeatGridFromEnvelope(env, kHopMs);
    EXPECT_NEAR(grid.beatLengthMs, kBeatMs, 2.0);
    const double phaseErr = std::min(std::abs(grid.offsetMs - kTrueOffsetMs),
                                     std::abs(std::abs(grid.offsetMs - kTrueOffsetMs) - grid.beatLengthMs));
    EXPECT_LT(phaseErr, 15.0);
}

TEST(BeatGridEstimator, RejectsTripletAliasOnHighBpmTrack) {
    // Models Speedotrance / rolling-bass tracks like Desire Drive (170 BPM = 352.94 ms):
    // steady 170 BPM quarter-note pulse overlaid with a strong dotted-quarter (3:2 = 113.3 BPM)
    // accent pattern. Must lock onto 170 BPM instead of falling into the 113.3 BPM 3:2 alias.
    constexpr double kBpm = 170.0;
    constexpr double kBeatMs = 60000.0 / kBpm; // 352.941 ms
    constexpr double kHopMs = 10.0;
    constexpr double kDurSec = 45.0;

    const auto n = static_cast<std::size_t>(std::ceil((kDurSec * 1000.0) / kHopMs));
    std::vector<float> env(n, 0.01f);
    auto addPulse = [&](double tMs, float amp) {
        const auto center = static_cast<int>(std::llround(tMs / kHopMs));
        for (int d = -2; d <= 2; ++d) {
            const int idx = center + d;
            if (idx >= 0 && idx < static_cast<int>(n)) {
                env[static_cast<std::size_t>(idx)] +=
                    amp * std::exp(-0.5f * static_cast<float>(d * d) / 0.7f);
            }
        }
    };
    int beatIdx = 0;
    for (double tMs = 120.0; tMs < kDurSec * 1000.0; tMs += kBeatMs, ++beatIdx) {
        addPulse(tMs, (beatIdx % 2 == 0) ? 1.0f : 0.78f);
    }
    // Superimpose dotted-quarter (1.5x beat = 113.33 BPM) synth accent.
    for (double tMs = 120.0; tMs < kDurSec * 1000.0; tMs += kBeatMs * 1.5) {
        addPulse(tMs, 0.45f);
    }

    const BeatGrid grid = estimateBeatGridFromEnvelope(env, kHopMs);
    EXPECT_NEAR(grid.beatLengthMs, kBeatMs, 2.5);
    EXPECT_EQ(grid.segments.size(), 1u);
    EXPECT_GT(grid.confidence, 0.5);
}

TEST(BeatGridEstimator, TracksMultiSectionVariableBpmPlateau) {
    // Models multi-tempo rhythm-game boss tracks like Deity Mode:
    // 0..32s @ 180 BPM -> 32..68s @ 132 BPM -> 68..100s @ 180 BPM.
    constexpr double kHopMs = 10.0;
    constexpr double kDurSec = 100.0;
    const auto n = static_cast<std::size_t>(std::ceil((kDurSec * 1000.0) / kHopMs));
    std::vector<float> env(n, 0.01f);

    double tMs = 150.0;
    while (tMs < kDurSec * 1000.0) {
        const double beatMs = (tMs >= 32000.0 && tMs < 68000.0) ? (60000.0 / 132.0) : (60000.0 / 180.0);
        const auto center = static_cast<int>(std::llround(tMs / kHopMs));
        for (int d = -2; d <= 2; ++d) {
            const int idx = center + d;
            if (idx >= 0 && idx < static_cast<int>(n)) {
                env[static_cast<std::size_t>(idx)] += std::exp(-0.5f * static_cast<float>(d * d) / 0.8f);
            }
        }
        tMs += beatMs;
    }

    const BeatGrid grid = estimateBeatGridFromEnvelope(env, kHopMs);
    ASSERT_GE(grid.segments.size(), 3u);

    auto bpmAt = [&](double queryMs) -> double {
        double b = grid.segments.front().beatLengthMs;
        for (const auto& seg : grid.segments) {
            if (seg.timeMs <= queryMs) {
                b = seg.beatLengthMs;
            } else {
                break;
            }
        }
        return 60000.0 / b;
    };
    EXPECT_NEAR(bpmAt(15000.0), 180.0, 3.0);
    EXPECT_NEAR(bpmAt(50000.0), 132.0, 4.0);
    EXPECT_NEAR(bpmAt(85000.0), 180.0, 3.0);
}

TEST(BeatGridEstimator, TracksAlternatingStepTempoChanges105To155) {
    // Models discrete step-change songs near a 3:2 ratio like Positive Parade (105 -> 155 -> 105 -> 155):
    // must detect all 4 sections cleanly and lock onto both tempos without harmonic-alias suppression.
    constexpr double kHopMs = 10.0;
    constexpr double kDurSec = 140.0;
    const auto n = static_cast<std::size_t>(std::ceil((kDurSec * 1000.0) / kHopMs));
    std::vector<float> env(n, 0.01f);

    double tMs = 200.0;
    std::vector<double> trueSwitchMs;
    bool prevFast = false;
    while (tMs < kDurSec * 1000.0) {
        const bool fast = (tMs >= 32000.0 && tMs < 62000.0) || (tMs >= 82000.0);
        if (fast != prevFast) {
            trueSwitchMs.push_back(tMs);
            prevFast = fast;
        }
        const double beatMs = fast ? (60000.0 / 155.0) : (60000.0 / 105.0);
        const auto center = static_cast<int>(std::llround(tMs / kHopMs));
        for (int d = -2; d <= 2; ++d) {
            const int idx = center + d;
            if (idx >= 0 && idx < static_cast<int>(n)) {
                env[static_cast<std::size_t>(idx)] += std::exp(-0.5f * static_cast<float>(d * d) / 0.8f);
            }
        }
        tMs += beatMs;
    }

    const BeatGrid grid = estimateBeatGridFromEnvelope(env, kHopMs);
    ASSERT_EQ(grid.segments.size(), 4u);
    ASSERT_EQ(trueSwitchMs.size(), 3u);

    auto bpmAt = [&](double queryMs) -> double {
        double b = grid.segments.front().beatLengthMs;
        for (const auto& seg : grid.segments) {
            if (seg.timeMs <= queryMs) {
                b = seg.beatLengthMs;
            } else {
                break;
            }
        }
        return 60000.0 / b;
    };
    EXPECT_NEAR(bpmAt(16000.0), 105.0, 0.5);
    EXPECT_NEAR(bpmAt(47000.0), 155.0, 0.5);
    EXPECT_NEAR(bpmAt(72000.0), 105.0, 0.5);
    EXPECT_NEAR(bpmAt(110000.0), 155.0, 0.5);
    // Verify zero-delay beat-aligned transitions across all 3 BPM switches.
    for (std::size_t i = 0; i < 3; ++i) {
        EXPECT_NEAR(grid.segments[i + 1].timeMs, trueSwitchMs[i], 20.0);
    }
}

TEST(BeatGridEstimator, LocksOnto242BpmSpeedcoreWithoutAliasCollapse) {
    // Models 240+ BPM rhythm-game tracks such as Nyan-Nyan Eternal (242 BPM = 247.93 ms):
    // must lock onto 242 BPM cleanly in a single segment instead of collapsing to a 4:5 alias.
    constexpr double kBpm = 242.0;
    constexpr double kBeatMs = 60000.0 / kBpm;
    constexpr double kTrueOffsetMs = 140.0;
    const auto env = makeSyntheticBeatEnvelope(kBpm, kTrueOffsetMs, 45.0, 10.0);

    const BeatGrid grid = estimateBeatGridFromEnvelope(env, 10.0);
    EXPECT_NEAR(grid.beatLengthMs, kBeatMs, 2.0);
    EXPECT_EQ(grid.segments.size(), 1u);
    const double phaseErr = std::min(std::abs(grid.offsetMs - kTrueOffsetMs),
                                     std::abs(std::abs(grid.offsetMs - kTrueOffsetMs) - grid.beatLengthMs));
    EXPECT_LT(phaseErr, 10.0);
}

TEST(BeatGridEstimator, SoftBpmHintLocksSlowBalladAndPreventsDoubleTime) {
    // 63 BPM slow ballad (e.g. Du Kou — Tsai Chin): below unconstrained kMinBpm (65),
    // yet an audio-verified soft hint locks cleanly to 63 BPM in a single steady segment.
    const auto env63 = makeSyntheticBeatEnvelope(63.0, 210.0, 60.0, 10.0);
    const BeatGrid g63 = estimateBeatGridFromEnvelope(env63, 10.0, 63.0);
    EXPECT_EQ(g63.segments.size(), 1u);
    EXPECT_NEAR(60000.0 / g63.beatLengthMs, 63.0, 0.35);

    // 113 BPM track with strong 8th-note hi-hats: hintBpm = 113 prevents 226 BPM doubling.
    auto env113 = makeSyntheticBeatEnvelope(113.0, 120.0, 60.0, 10.0);
    const double halfBeat = (60000.0 / 113.0) * 0.5;
    for (double t = 120.0 + halfBeat; t < 60000.0; t += 60000.0 / 113.0) {
        const auto idx = static_cast<std::size_t>(std::llround(t / 10.0));
        if (idx < env113.size()) {
            env113[idx] = std::max(env113[idx], 0.95f);
        }
    }
    const BeatGrid g113 = estimateBeatGridFromEnvelope(env113, 10.0, 113.0);
    EXPECT_EQ(g113.segments.size(), 1u);
    EXPECT_NEAR(60000.0 / g113.beatLengthMs, 113.0, 0.35);
}

TEST(BeatGridEstimator, AlignAudioOffsetRecoversExactLeadInShiftAndRejectsUnrelated) {
    auto writeMonoWav = [](const std::filesystem::path& path, const std::vector<std::int16_t>& samples,
                           int sampleRate) {
        std::ofstream out(path, std::ios::binary);
        const std::uint32_t dataBytes = static_cast<std::uint32_t>(samples.size() * sizeof(std::int16_t));
        const std::uint32_t riffSize = 36u + dataBytes;
        const std::uint16_t fmtTag = 1u;
        const std::uint16_t channels = 1u;
        const std::uint32_t sr = static_cast<std::uint32_t>(sampleRate);
        const std::uint32_t byteRate = sr * 2u;
        const std::uint16_t blockAlign = 2u;
        const std::uint16_t bits = 16u;
        const std::uint32_t fmtSize = 16u;
        out.write("RIFF", 4);
        out.write(reinterpret_cast<const char*>(&riffSize), 4);
        out.write("WAVEfmt ", 8);
        out.write(reinterpret_cast<const char*>(&fmtSize), 4);
        out.write(reinterpret_cast<const char*>(&fmtTag), 2);
        out.write(reinterpret_cast<const char*>(&channels), 2);
        out.write(reinterpret_cast<const char*>(&sr), 4);
        out.write(reinterpret_cast<const char*>(&byteRate), 4);
        out.write(reinterpret_cast<const char*>(&blockAlign), 2);
        out.write(reinterpret_cast<const char*>(&bits), 2);
        out.write("data", 4);
        out.write(reinterpret_cast<const char*>(&dataBytes), 4);
        out.write(reinterpret_cast<const char*>(samples.data()), static_cast<std::streamsize>(dataBytes));
    };

    constexpr int kSr = 16000;
    constexpr int kSec = 6;
    std::vector<std::int16_t> ref(static_cast<std::size_t>(kSr * kSec), 0);
    // Deterministic non-periodic percussion burst pattern so cross-correlation has one unique peak.
    const double hitsSec[] = {0.35, 0.72, 1.18, 1.41, 2.05, 2.63, 2.88, 3.49, 4.12, 4.55, 5.08};
    for (double tHit : hitsSec) {
        const int start = static_cast<int>(tHit * kSr);
        for (int i = 0; i < 480 && start + i < static_cast<int>(ref.size()); ++i) {
            const double env = std::exp(-static_cast<double>(i) / 140.0);
            const double sig = std::sin(2.0 * 3.141592653589793 * 120.0 * static_cast<double>(i) / kSr);
            ref[static_cast<std::size_t>(start + i)] = static_cast<std::int16_t>(22000.0 * env * sig);
        }
    }

    // Shift local audio earlier by 100 ms (simulating FLAC with 100 ms less leading silence than osu! MP3).
    constexpr int kShiftSamples = kSr / 10; // 100 ms
    std::vector<std::int16_t> local(ref.size(), 0);
    for (std::size_t i = static_cast<std::size_t>(kShiftSamples); i < ref.size(); ++i) {
        local[i - static_cast<std::size_t>(kShiftSamples)] = ref[i];
    }

    // Unrelated audio with completely different burst timestamps.
    std::vector<std::int16_t> other(ref.size(), 0);
    const double otherHits[] = {0.15, 0.94, 1.77, 2.31, 3.11, 3.87, 4.74, 5.39};
    for (double tHit : otherHits) {
        const int start = static_cast<int>(tHit * kSr);
        for (int i = 0; i < 480 && start + i < static_cast<int>(other.size()); ++i) {
            const double env = std::exp(-static_cast<double>(i) / 120.0);
            const double sig = std::sin(2.0 * 3.141592653589793 * 180.0 * static_cast<double>(i) / kSr);
            other[static_cast<std::size_t>(start + i)] = static_cast<std::int16_t>(20000.0 * env * sig);
        }
    }

    const auto tmpDir = std::filesystem::temp_directory_path() / "opus_beat_align_test";
    std::filesystem::create_directories(tmpDir);
    const auto refPath = tmpDir / "ref.wav";
    const auto localPath = tmpDir / "local.wav";
    const auto otherPath = tmpDir / "other.wav";
    writeMonoWav(refPath, ref, kSr);
    writeMonoWav(localPath, local, kSr);
    writeMonoWav(otherPath, other, kSr);

    const AudioAlignment matched = alignAudioOffsetMs(localPath, refPath);
    EXPECT_TRUE(matched.reliable);
    EXPECT_GT(matched.correlation, 0.5);
    EXPECT_NEAR(matched.offsetMs, -100.0, 5.0);

    const AudioAlignment mismatched = alignAudioOffsetMs(otherPath, refPath);
    EXPECT_FALSE(mismatched.reliable);

    // Cross-sample-rate regression test (44.1 kHz vs 48 kHz over 35 s): fractional 5 ms hop
    // boundaries must prevent the +0.227% integer-rounding drift that breaks Hi-Res FLAC vs MP3.
    auto synthesizeAtSr = [](int sr, double durSec, double shiftSec) {
        std::vector<std::int16_t> pcm(static_cast<std::size_t>(sr * durSec), 0);
        for (int k = 0; k < 42; ++k) {
            const double tHit = 0.4 + k * 0.78 + ((k * k * 19 + k * 37) % 17) * 0.043 + shiftSec;
            if (tHit < 0.05 || tHit > durSec - 0.1) {
                continue;
            }
            const int start = static_cast<int>(std::llround(tHit * sr));
            const int len = std::max(1, static_cast<int>(sr * 0.03));
            for (int i = 0; i < len && start + i < static_cast<int>(pcm.size()); ++i) {
                const double env = std::exp(-static_cast<double>(i) / (sr * 0.008));
                const double sig = std::sin(2.0 * 3.141592653589793 * 130.0 * static_cast<double>(i) / sr);
                pcm[static_cast<std::size_t>(start + i)] = static_cast<std::int16_t>(22000.0 * env * sig);
            }
        }
        return pcm;
    };
    const auto ref441Path = tmpDir / "ref_44100.wav";
    const auto loc480Path = tmpDir / "loc_48000.wav";
    writeMonoWav(ref441Path, synthesizeAtSr(44100, 35.0, 0.0), 44100);
    writeMonoWav(loc480Path, synthesizeAtSr(48000, 35.0, 0.055), 48000);
    const AudioAlignment crossSr = alignAudioOffsetMs(loc480Path, ref441Path);
    EXPECT_TRUE(crossSr.reliable);
    EXPECT_GT(crossSr.correlation, 0.70);
    EXPECT_NEAR(crossSr.offsetMs, 55.0, 6.0);

    // CUE sub-track alignment: prepend 15 s of unrelated audio before the track and pass localStartSeconds.
    const auto cueAlbumPath = tmpDir / "cue_album_48000.wav";
    {
        auto sub = synthesizeAtSr(48000, 35.0, 0.055);
        std::vector<std::int16_t> album(static_cast<std::size_t>(48000 * 15), 0);
        album.insert(album.end(), sub.begin(), sub.end());
        writeMonoWav(cueAlbumPath, album, 48000);
    }
    const AudioAlignment cueAligned = alignAudioOffsetMs(cueAlbumPath, ref441Path, nullptr, 15.0);
    EXPECT_TRUE(cueAligned.reliable);
    EXPECT_GT(cueAligned.correlation, 0.70);
    EXPECT_NEAR(cueAligned.offsetMs, 55.0, 6.0);

    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
}

TEST(BeatGridEstimator, HandlesSilenceSafelyWithoutNaN) {
    std::vector<float> silence(1000, 0.0f);
    const BeatGrid grid = estimateBeatGridFromEnvelope(silence, 10.0);
    EXPECT_TRUE(std::isfinite(grid.beatLengthMs));
    EXPECT_TRUE(std::isfinite(grid.offsetMs));
    EXPECT_DOUBLE_EQ(grid.confidence, 0.0);
}

} // namespace
} // namespace opus::audio
