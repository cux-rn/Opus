// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/Player.h"

#include "ToneWav.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace opus::audio {
namespace {

using test::decodeIndex;
using test::kIndexModulo;
using test::kToneChannels;
using test::kToneRate;
using test::toneValue;

/// An output device that records everything the player renders, pulled faster than real time.
/// Like a real device, its clock restarts at 0 on every start().
class CaptureOutput final : public AudioOutput {
public:
    explicit CaptureOutput(int pullIntervalMs = 2)
        : m_pullIntervalMs(pullIntervalMs) {}
    ~CaptureOutput() override { stop(); }

    Result<void> open(const OutputOptions& options) override {
        m_channels = options.channels;
        m_rate = options.sampleRate;
        return {};
    }

    Result<void> start(RenderSource& source) override {
        m_frames.store(0);
        m_running.store(true);
        m_thread = std::thread([this, &source] {
            std::vector<float> block(512 * static_cast<std::size_t>(m_channels));
            while (m_running.load()) {
                source.render(block);
                {
                    const std::lock_guard lock(m_mutex);
                    m_samples.insert(m_samples.end(), block.begin(), block.end());
                }
                m_frames.fetch_add(512);
                std::this_thread::sleep_for(std::chrono::milliseconds(m_pullIntervalMs));
            }
        });
        return {};
    }

    void stop() override {
        m_running.store(false);
        if (m_thread.joinable()) {
            m_thread.join();
        }
    }
    void close() override { stop(); }

    [[nodiscard]] OutputPosition position() const override {
        const std::int64_t frames = m_frames.load();
        return {frames, static_cast<double>(frames) / m_rate};
    }
    [[nodiscard]] std::string deviceName() const override { return "capture"; }

    [[nodiscard]] std::vector<float> samples() const {
        const std::lock_guard lock(m_mutex);
        return m_samples;
    }

private:
    int m_pullIntervalMs = 2;
    int m_channels = 2;
    int m_rate = 44100;
    std::thread m_thread;
    std::atomic_bool m_running{false};
    std::atomic<std::int64_t> m_frames{0};
    mutable std::mutex m_mutex;
    std::vector<float> m_samples;
};

bool waitFor(const std::function<bool()>& condition, std::chrono::milliseconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!condition()) {
        if (std::chrono::steady_clock::now() > deadline) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
}

struct Channels {
    std::vector<float> left;
    std::vector<float> right;
};

Channels split(const std::vector<float>& interleaved) {
    Channels out;
    for (std::size_t i = 0; i + 1 < interleaved.size(); i += kToneChannels) {
        out.left.push_back(interleaved[i]);
        out.right.push_back(interleaved[i + 1]);
    }
    return out;
}

/// A stretch of output where the index signal is audible (the reference channel is above 0).
struct AudibleRun {
    std::size_t start = 0;  ///< Output frame.
    std::size_t length = 0; ///< Frames.
    std::int64_t firstIndex = 0;
    std::int64_t lastIndex = 0;
    bool contiguous = true; ///< Every frame carries the index after its predecessor's.
};

std::vector<AudibleRun> audibleRuns(const Channels& c) {
    std::vector<AudibleRun> runs;
    for (std::size_t i = 0; i < c.right.size(); ++i) {
        if (c.right[i] <= 0.0f) {
            continue;
        }
        const std::int64_t index = decodeIndex(c.left[i], c.right[i]);
        if (i == 0 || c.right[i - 1] <= 0.0f) {
            runs.push_back({i, 0, index, index, true});
        } else {
            AudibleRun& run = runs.back();
            run.contiguous = run.contiguous && index == (run.lastIndex + 1) % kIndexModulo;
            run.lastIndex = index;
        }
        ++runs.back().length;
    }
    return runs;
}

/// The reference channel never moves by more than one ramp step per frame: nothing clicked.
void expectNoClicks(const std::vector<float>& reference, std::size_t end) {
    const double maxStep = 0.5 / (0.010 * kToneRate) * 1.001 + 1e-7;
    for (std::size_t i = 1; i < end && i < reference.size(); ++i) {
        ASSERT_LE(std::abs(static_cast<double>(reference[i]) - reference[i - 1]), maxStep)
            << "jump at output frame " << i;
    }
}

std::filesystem::path tempFile(const char* name) {
    return std::filesystem::path(testing::TempDir()) / name;
}

TEST(Player, QueuedTracksJoinWithoutAGap) {
    // One continuous tone cut into two files at an arbitrary frame.
    constexpr std::int64_t kTotal = 60000;
    constexpr std::int64_t kCut = 30011;
    const auto first = test::writeToneWav(tempFile("opus_gapless_a.wav"), 0, kCut);
    const auto second = test::writeToneWav(tempFile("opus_gapless_b.wav"), kCut, kTotal - kCut);

    auto capture = std::make_unique<CaptureOutput>();
    CaptureOutput* device = capture.get();
    Player player(std::move(capture));
    ASSERT_TRUE(player.open(first).has_value());
    player.enqueue(second);
    ASSERT_TRUE(player.play().has_value());
    ASSERT_TRUE(waitFor([&] { return player.finished(); }, std::chrono::seconds(10)));
    EXPECT_EQ(player.currentTrack(), 1);
    player.stop();

    const std::vector<float> out = device->samples();
    ASSERT_GE(out.size(), static_cast<std::size_t>(kTotal * kToneChannels));
    // Skip the 10 ms fade-in; every later frame must be the original tone, across the cut too.
    for (std::int64_t frame = kToneRate / 50; frame < kTotal; ++frame) {
        ASSERT_NEAR(out[static_cast<std::size_t>(frame * kToneChannels)], toneValue(frame), 1e-6)
            << "at frame " << frame << " (cut at " << kCut << ")";
    }
    EXPECT_EQ(player.underruns(), 0u);
}

TEST(Player, StopFadesOutInsteadOfCutting) {
    const auto file = test::writeToneWav(tempFile("opus_fade.wav"), 0, kToneRate);
    auto capture = std::make_unique<CaptureOutput>();
    CaptureOutput* device = capture.get();
    Player player(std::move(capture));
    ASSERT_TRUE(player.open(file).has_value());
    ASSERT_TRUE(player.play().has_value());
    ASSERT_TRUE(waitFor([&] { return player.positionSeconds() > 0.2; }, std::chrono::seconds(5)));
    player.stop();

    // stop() returns only after the ramp reached zero, so the last frame the device got is silent
    // (a hard cut would end mid-waveform, which is the click we avoid).
    const std::vector<float> out = device->samples();
    ASSERT_GT(out.size(), 1024u);
    EXPECT_EQ(out[out.size() - 1], 0.0f);
    EXPECT_EQ(out[out.size() - 2], 0.0f);
}

TEST(Player, SeekIsSampleAccurateAndNeverClicks) {
    const auto file = test::writeIndexWav(tempFile("opus_seek.wav"), 0, 2 * kToneRate);
    auto capture = std::make_unique<CaptureOutput>();
    CaptureOutput* device = capture.get();
    Player player(std::move(capture));
    ASSERT_TRUE(player.open(file).has_value());
    ASSERT_TRUE(player.play().has_value());
    ASSERT_TRUE(waitFor([&] { return player.positionSeconds() > 0.2; }, std::chrono::seconds(5)));

    player.seek(1.0);
    EXPECT_DOUBLE_EQ(player.positionSeconds(), 1.0); // the target, before it reaches the speaker
    ASSERT_TRUE(waitFor([&] { return player.positionSeconds() > 1.3; }, std::chrono::seconds(5)));
    EXPECT_EQ(player.currentTrack(), 0);
    player.stop();

    const Channels out = split(device->samples());
    expectNoClicks(out.right, out.right.size());
    const std::vector<AudibleRun> runs = audibleRuns(out);
    ASSERT_EQ(runs.size(), 2u) << "audio before the seek, then after it, with silence between";
    EXPECT_EQ(runs[0].firstIndex, 0);
    EXPECT_TRUE(runs[0].contiguous);
    EXPECT_EQ(runs[1].firstIndex, kToneRate % kIndexModulo); // frame 44100 exactly
    EXPECT_TRUE(runs[1].contiguous);
    EXPECT_EQ(player.underruns(), 0u);
}

TEST(Player, SeekBackToAnEarlierQueuedTrackKeepsTheQueueGapless) {
    constexpr std::int64_t kSplit = 30000;
    constexpr std::int64_t kTotal = 60000;
    const auto a = test::writeIndexWav(tempFile("opus_seek_a.wav"), 0, kSplit);
    const auto b = test::writeIndexWav(tempFile("opus_seek_b.wav"), kSplit, kTotal - kSplit);
    auto capture = std::make_unique<CaptureOutput>();
    CaptureOutput* device = capture.get();
    Player player(std::move(capture));
    ASSERT_TRUE(player.open(a).has_value());
    player.enqueue(b);
    ASSERT_TRUE(player.play().has_value());
    ASSERT_TRUE(waitFor([&] { return player.currentTrack() == 1; }, std::chrono::seconds(5)));

    player.seekTrack(0, 0.25);
    EXPECT_EQ(player.currentTrack(), 0);
    EXPECT_DOUBLE_EQ(player.positionSeconds(), 0.25);
    ASSERT_TRUE(waitFor([&] { return player.finished(); }, std::chrono::seconds(10)));
    EXPECT_EQ(player.currentTrack(), 1);
    player.stop();

    const Channels out = split(device->samples());
    const std::vector<AudibleRun> runs = audibleRuns(out);
    ASSERT_EQ(runs.size(), 2u);
    // From 0.25 s of track 0 to the end of track 1, as one unbroken stretch.
    const std::int64_t from = kToneRate / 4;
    EXPECT_EQ(runs[1].firstIndex, from);
    EXPECT_TRUE(runs[1].contiguous);
    EXPECT_EQ(runs[1].length, static_cast<std::size_t>(kTotal - from));
    // The queue simply ends after the last sample; everything up to there is smooth.
    expectNoClicks(out.right, runs[1].start + runs[1].length);
    EXPECT_EQ(player.underruns(), 0u);
}

TEST(Player, PauseResumesWhereTheFadeEnded) {
    const auto file = test::writeIndexWav(tempFile("opus_pause.wav"), 0, 2 * kToneRate);
    auto capture = std::make_unique<CaptureOutput>();
    CaptureOutput* device = capture.get();
    Player player(std::move(capture));
    ASSERT_TRUE(player.open(file).has_value());
    ASSERT_TRUE(player.play().has_value());
    ASSERT_TRUE(waitFor([&] { return player.positionSeconds() > 0.3; }, std::chrono::seconds(5)));

    player.pause();
    EXPECT_FALSE(player.playing());
    const double at = player.positionSeconds();
    ASSERT_TRUE(player.play().has_value());
    ASSERT_TRUE(waitFor([&] { return player.positionSeconds() > at + 0.2; }, std::chrono::seconds(5)));
    player.stop();

    const Channels out = split(device->samples());
    expectNoClicks(out.right, out.right.size());
    const std::vector<AudibleRun> runs = audibleRuns(out);
    ASSERT_EQ(runs.size(), 2u);
    EXPECT_TRUE(runs[1].contiguous);
    // It resumes at the reported position, and skips at most the frame or two played at gain 0.
    EXPECT_EQ(runs[1].firstIndex, std::llround(at * kToneRate) % kIndexModulo);
    const std::int64_t skipped = runs[1].firstIndex - runs[0].lastIndex - 1;
    EXPECT_GE(skipped, 0);
    EXPECT_LE(skipped, 2);
    EXPECT_EQ(player.underruns(), 0u);
}

/// Frame-index difference b - a on the 15-bit wrapped index signal.
std::int64_t indexDistance(std::int64_t a, std::int64_t b) {
    return ((b - a) % kIndexModulo + kIndexModulo) % kIndexModulo;
}

TEST(Player, NightcoreSpeedPlaysFasterAndTheClockFollows) {
    const auto file = test::writeIndexWav(tempFile("opus_speed.wav"), 0, 2 * kToneRate);
    auto capture = std::make_unique<CaptureOutput>();
    CaptureOutput* device = capture.get();
    Player player(std::move(capture));
    ASSERT_TRUE(player.open(file).has_value());
    player.setSpeed(1.5);
    ASSERT_TRUE(player.play().has_value());
    ASSERT_TRUE(waitFor([&] { return player.positionSeconds() > 1.0; }, std::chrono::seconds(5)));

    // The clock runs in source time: 1.5 source frames per frame the device has played.
    std::int64_t played = 0;
    double position = 0.0;
    ASSERT_TRUE(waitFor(
        [&] {
            played = device->position().framesPlayed;
            position = player.positionSeconds();
            return device->position().framesPlayed == played; // a consistent pair
        },
        std::chrono::seconds(2)));
    EXPECT_NEAR(position, static_cast<double>(played) * 1.5 / kToneRate, 0.01);
    ASSERT_TRUE(waitFor([&] { return player.finished(); }, std::chrono::seconds(10)));
    player.stop();

    // The audio itself: every output frame carries a source index 1.5 frames further on.
    const Channels out = split(device->samples());
    const std::vector<AudibleRun> runs = audibleRuns(out);
    ASSERT_FALSE(runs.empty());
    const std::size_t from = runs[0].start + 2000; // past the fade-in, before the index wraps
    const std::int64_t first = decodeIndex(out.left[from], out.right[from]);
    for (std::size_t k = from; k < from + 15000; ++k) {
        const auto expected = static_cast<double>(k - from) * 1.5;
        ASSERT_NEAR(static_cast<double>(indexDistance(first, decodeIndex(out.left[k], out.right[k]))),
                    expected, 1.0)
            << "output frame " << k;
    }
    EXPECT_EQ(player.underruns(), 0u);
}

TEST(Player, ChangingSpeedWhilePlayingNeverClicks) {
    const auto file = test::writeIndexWav(tempFile("opus_speed_change.wav"), 0, 3 * kToneRate);
    auto capture = std::make_unique<CaptureOutput>();
    CaptureOutput* device = capture.get();
    Player player(std::move(capture));
    ASSERT_TRUE(player.open(file).has_value());
    ASSERT_TRUE(player.play().has_value());
    ASSERT_TRUE(waitFor([&] { return player.positionSeconds() > 0.3; }, std::chrono::seconds(5)));
    player.setSpeed(1.25); // leaves the bit-perfect path: re-plumbed with a fade
    ASSERT_TRUE(waitFor([&] { return player.positionSeconds() > 0.8; }, std::chrono::seconds(5)));
    player.setSpeed(1.5); // within the chain: glides, no fade
    ASSERT_TRUE(waitFor([&] { return player.positionSeconds() > 1.5; }, std::chrono::seconds(5)));
    player.setSpeed(1.0); // back to the bit-perfect path: another fade
    ASSERT_TRUE(waitFor([&] { return player.positionSeconds() > 2.2; }, std::chrono::seconds(5)));
    player.stop();

    const Channels out = split(device->samples());
    const std::vector<AudibleRun> runs = audibleRuns(out);
    ASSERT_EQ(runs.size(), 3u) << "1.0x, then 1.25x gliding to 1.5x as one stretch, then 1.0x";
    // Inside each stretch nothing jumps. (The first frames after a fade-in are left out: the
    // resampler starts from silence and rings for a moment, under the fade.)
    for (const AudibleRun& run : runs) {
        const std::size_t settle = std::min<std::size_t>(600, run.length);
        const std::vector<float> steady(out.right.begin() + static_cast<std::ptrdiff_t>(run.start + settle),
                                        out.right.begin() +
                                            static_cast<std::ptrdiff_t>(run.start + run.length));
        expectNoClicks(steady, steady.size());
    }
    // Each re-plumb resumes close to where playback was (the fade-out frames repeat at most).
    const std::size_t probe = runs[1].start + 600;
    const std::int64_t resumed = decodeIndex(out.left[probe], out.right[probe]);
    const auto back = static_cast<double>(indexDistance(resumed, runs[0].lastIndex));
    const auto ahead = static_cast<double>(indexDistance(runs[0].lastIndex, resumed));
    EXPECT_LT(std::min(back, ahead), 1500.0);
    EXPECT_EQ(player.underruns(), 0u);
}

TEST(Player, UpcomingTracksCanBeReplacedWhilePlaying) {
    // A then B queued; while A plays, B is swapped for C (shuffle switched on, say).
    constexpr std::int64_t kFirstOfC = 300000; // an index B never carries
    const auto a = test::writeIndexWav(tempFile("opus_replace_a.wav"), 0, 2 * kToneRate);
    const auto b = test::writeIndexWav(tempFile("opus_replace_b.wav"), 2 * kToneRate, kToneRate / 2);
    const auto c = test::writeIndexWav(tempFile("opus_replace_c.wav"), kFirstOfC, kToneRate / 2);
    auto capture = std::make_unique<CaptureOutput>();
    CaptureOutput* device = capture.get();
    Player player(std::move(capture));
    ASSERT_TRUE(player.open(a).has_value());
    player.enqueue(b);
    ASSERT_TRUE(player.play().has_value());

    ASSERT_EQ(player.claimedTracks(), 1);         // still decoding A: B is not claimed yet
    EXPECT_FALSE(player.replaceUpcoming(0, {c})); // A itself cannot be replaced
    ASSERT_TRUE(player.replaceUpcoming(1, {c}));
    EXPECT_EQ(player.trackCount(), 2);
    ASSERT_TRUE(waitFor([&] { return player.finished(); }, std::chrono::seconds(10)));
    player.stop();

    const Channels out = split(device->samples());
    const std::vector<AudibleRun> runs = audibleRuns(out);
    ASSERT_EQ(runs.size(), 1u) << "A and C join without a gap";
    const std::size_t join = runs[0].start + 2 * kToneRate;
    EXPECT_EQ(decodeIndex(out.left[join - 1], out.right[join - 1]), (2 * kToneRate - 1) % kIndexModulo);
    EXPECT_EQ(decodeIndex(out.left[join], out.right[join]), kFirstOfC % kIndexModulo);
    EXPECT_EQ(runs[0].length, static_cast<std::size_t>(2 * kToneRate + kToneRate / 2));
}

TEST(Player, PausingAfterTheEndDoesNotWaitForAFade) {
    const auto file = test::writeIndexWav(tempFile("opus_short.wav"), 0, kToneRate / 10);
    Player player(std::make_unique<CaptureOutput>());
    ASSERT_TRUE(player.open(file).has_value());
    ASSERT_TRUE(player.play().has_value());
    ASSERT_TRUE(waitFor([&] { return player.finished(); }, std::chrono::seconds(5)));
    std::this_thread::sleep_for(std::chrono::milliseconds(20)); // let the device drain the ring

    // Nothing is left to fade, so pause() must not sit out its 200 ms safety timeout.
    const auto before = std::chrono::steady_clock::now();
    player.pause();
    EXPECT_LT(std::chrono::steady_clock::now() - before, std::chrono::milliseconds(150));
    EXPECT_EQ(std::llround(player.positionSeconds() * kToneRate), kToneRate / 10); // at the very end
}

TEST(TimeStretcher, BothEnginesKeepOutputLengthAtFineGrainedSpeeds) {
    constexpr int kRate = 44100;
    constexpr int kChannels = 2;
    constexpr std::size_t kFrames = kRate; // 1.0 s of 440 Hz tone
    std::vector<double> input(kFrames * kChannels);
    for (std::size_t i = 0; i < kFrames; ++i) {
        const double s =
            0.5 * std::sin(2.0 * 3.14159265358979323846 * 440.0 * static_cast<double>(i) / kRate);
        input[i * 2] = s;
        input[i * 2 + 1] = s;
    }

    for (const StretchAlgorithm algo : {StretchAlgorithm::RubberBandR3, StretchAlgorithm::Signalsmith}) {
        for (const double speed : {0.83, 1.15, 1.37}) {
            TimeStretcher stretcher(kRate, kChannels, algo, speed);
            std::vector<double> out;
            constexpr std::size_t kChunk = 2048;
            for (std::size_t pos = 0; pos < kFrames; pos += kChunk) {
                const std::size_t n = std::min(kChunk, kFrames - pos);
                stretcher.process(std::span<const double>(input.data() + pos * kChannels, n * kChannels),
                                  out);
            }
            stretcher.flush(out);
            const double outFrames = static_cast<double>(out.size() / kChannels);
            const double expected = static_cast<double>(kFrames) / speed;
            EXPECT_NEAR(outFrames, expected, expected * 0.02 + 64.0)
                << "algo=" << static_cast<int>(algo) << " speed=" << speed;
        }
    }
}

TEST(Player, PreservePitchSpeedClockFollowsAndSwitchesCleanly) {
    const auto file = test::writeToneWav(tempFile("opus_preserve_pitch.wav"), 0, 3 * kToneRate);
    // Unoptimized Debug Rubber Band R3 runs ~2-4x real time; pull at ~1x real time so it never starves.
    auto capture = std::make_unique<CaptureOutput>(10);
    CaptureOutput* device = capture.get();
    Player player(std::move(capture));
    ASSERT_TRUE(player.open(file).has_value());
    player.setSpeedMode(SpeedMode::PreservePitch);
    player.setStretchAlgorithm(StretchAlgorithm::RubberBandR3);
    player.setSpeed(1.17);
    ASSERT_TRUE(player.play().has_value());
    ASSERT_TRUE(waitFor([&] { return player.positionSeconds() > 0.6; }, std::chrono::seconds(5)));

    // Clock tracks source frames at 1.17x even in PreservePitch mode.
    std::int64_t played = 0;
    double position = 0.0;
    ASSERT_TRUE(waitFor(
        [&] {
            played = device->position().framesPlayed;
            position = player.positionSeconds();
            return device->position().framesPlayed == played;
        },
        std::chrono::seconds(2)));
    EXPECT_NEAR(position, static_cast<double>(played) * 1.17 / kToneRate, 0.04);

    // Fine 0.01-step adjustment live, then switch engine to Signalsmith, then back to 1.00x.
    player.setSpeed(1.23);
    ASSERT_TRUE(waitFor([&] { return player.positionSeconds() > 1.2; }, std::chrono::seconds(5)));
    player.setStretchAlgorithm(StretchAlgorithm::Signalsmith);
    ASSERT_TRUE(waitFor([&] { return player.positionSeconds() > 1.8; }, std::chrono::seconds(5)));
    player.setSpeed(1.0);
    ASSERT_TRUE(waitFor([&] { return player.finished(); }, std::chrono::seconds(10)));
    player.stop();

    EXPECT_EQ(player.underruns(), 0u);
    EXPECT_GT(device->samples().size(), static_cast<std::size_t>(kToneRate));
}

TEST(Player, EqualizerProcessesAudioLiveAndBypassesWhenDisabled) {
    const auto file = test::writeToneWav(tempFile("opus_eq_live.wav"), 0, 2 * kToneRate);
    auto capture = std::make_unique<CaptureOutput>();
    CaptureOutput* device = capture.get();
    Player player(std::move(capture));
    ASSERT_TRUE(player.open(file).has_value());

    EqSettings eq;
    eq.enabled = true;
    eq.preampDb = -6.0;
    eq.bands = defaultTenBandEq();
    eq.bands[5].gainDb = 3.0; // +3 dB at 1 kHz
    player.setEqualizer(eq);
    ASSERT_TRUE(player.equalizerActive());
    ASSERT_TRUE(player.play().has_value());
    ASSERT_TRUE(waitFor([&] { return player.positionSeconds() > 0.5; }, std::chrono::seconds(5)));

    // Live coefficient tweak (no seek) then disable back to bit-perfect bypass.
    eq.bands[5].gainDb = -4.0;
    player.setEqualizer(eq);
    ASSERT_TRUE(waitFor([&] { return player.positionSeconds() > 1.0; }, std::chrono::seconds(5)));
    eq.enabled = false;
    player.setEqualizer(eq);
    EXPECT_FALSE(player.equalizerActive());
    ASSERT_TRUE(waitFor([&] { return player.finished(); }, std::chrono::seconds(10)));
    player.stop();

    EXPECT_EQ(player.underruns(), 0u);
    EXPECT_GT(device->samples().size(), static_cast<std::size_t>(kToneRate));
}

TEST(Player, ReplayGainAppliesGainAndBypassesWhenZero) {
    const auto file = test::writeToneWav(tempFile("opus_rg.wav"), 0, kToneRate);
    auto capture = std::make_unique<CaptureOutput>();
    CaptureOutput* device = capture.get();
    Player player(std::move(capture));
    ASSERT_TRUE(player.open(file).has_value());
    player.setReplayGainDb(-6.0);
    EXPECT_DOUBLE_EQ(player.replayGainDb(), -6.0);
    ASSERT_TRUE(player.play().has_value());
    ASSERT_TRUE(waitFor([&] { return player.positionSeconds() > 0.4; }, std::chrono::seconds(5)));
    player.setReplayGainDb(0.0);
    EXPECT_DOUBLE_EQ(player.replayGainDb(), 0.0);
    ASSERT_TRUE(waitFor([&] { return player.finished(); }, std::chrono::seconds(5)));
    player.stop();

    EXPECT_EQ(player.underruns(), 0u);
    EXPECT_GT(device->samples().size(), static_cast<std::size_t>(kToneRate));
}

TEST(Player, CrossSampleRateQueuePlaysGaplesslyAtFixedOutputRate) {
    // Track 0 at 44.1 kHz (0.6 s) followed by Track 1 at 48.0 kHz (0.6 s), both played in a single
    // continuous 96.0 kHz output stream with zero device reopen.
    const auto track0 = test::writeToneWav(tempFile("opus_xrate_44k.wav"), 0, 26460, 44100);
    const auto track1 = test::writeToneWav(tempFile("opus_xrate_48k.wav"), 0, 28800, 48000);
    auto capture = std::make_unique<CaptureOutput>();
    CaptureOutput* device = capture.get();

    PlayerOptions opts;
    opts.targetSampleRate = 96000;
    Player player(std::move(capture), opts);
    ASSERT_TRUE(player.open(track0).has_value());
    EXPECT_EQ(player.outputSampleRate(), 96000);
    player.enqueue(track1);
    ASSERT_TRUE(player.play().has_value());

    ASSERT_TRUE(waitFor([&] { return player.currentTrack() == 1; }, std::chrono::seconds(8)));
    ASSERT_TRUE(waitFor([&] { return player.finished(); }, std::chrono::seconds(8)));
    player.stop();

    EXPECT_EQ(player.underruns(), 0u);
    // Expected total output: ~1.2 s * 96000 Hz * 2 ch = ~230,400 float samples.
    EXPECT_GT(device->samples().size(), 180000u);
}

TEST(Player, CrossSampleRateQueuePlaysGaplesslyInSharedNativeMode) {
    // In Shared mode with default targetSampleRate == 0, switching 44.1 kHz -> 48.0 kHz stays on the
    // open shared stream via 64-bit soxr VHQ without tearing down and reopening WASAPI.
    const auto track0 = test::writeToneWav(tempFile("opus_shared_xrate_44k.wav"), 0, 26460, 44100);
    const auto track1 = test::writeToneWav(tempFile("opus_shared_xrate_48k.wav"), 0, 28800, 48000);
    auto capture = std::make_unique<CaptureOutput>();
    CaptureOutput* device = capture.get();

    PlayerOptions opts;
    opts.mode = ShareMode::Shared;
    opts.targetSampleRate = 0;
    Player player(std::move(capture), opts);
    ASSERT_TRUE(player.open(track0).has_value());
    player.enqueue(track1);
    ASSERT_TRUE(player.play().has_value());

    ASSERT_TRUE(waitFor([&] { return player.currentTrack() == 1; }, std::chrono::seconds(8)));
    ASSERT_TRUE(waitFor([&] { return player.finished(); }, std::chrono::seconds(8)));
    player.stop();

    EXPECT_EQ(player.underruns(), 0u);
    // Expected total output: ~1.2 s * 44100 Hz * 2 ch = ~105,840 float samples.
    EXPECT_GT(device->samples().size(), 85000u);
}

TEST(Player, StereoPhaseCorrelationDistinguishesInPhaseAndInverted) {
    // 1. In-phase mono sine (L == R) -> correlation must be ~+1.0.
    const auto inPhase = test::writeToneWav(tempFile("opus_corr_inphase.wav"), 0, kToneRate);
    {
        auto capture = std::make_unique<CaptureOutput>(10);
        Player player(std::move(capture));
        ASSERT_TRUE(player.open(inPhase).has_value());
        ASSERT_TRUE(player.play().has_value());
        ASSERT_TRUE(waitFor([&] { return player.outputLevels().leftPeak > 0.1f; }, std::chrono::seconds(5)));
        EXPECT_NEAR(player.outputLevels().correlation, 1.0f, 0.02f);
        player.stop();
    }

    // 2. Inverted-phase stereo sine (R == -L) -> correlation must be ~-1.0.
    const auto inverted = test::writeWav(tempFile("opus_corr_inverted.wav"), 0, kToneRate,
                                         [](std::int64_t i, int ch) -> std::int16_t {
                                             const std::int16_t s = test::toneSample(i);
                                             return ch == 0 ? s : static_cast<std::int16_t>(-s);
                                         });
    {
        auto capture = std::make_unique<CaptureOutput>(10);
        Player player(std::move(capture));
        ASSERT_TRUE(player.open(inverted).has_value());
        ASSERT_TRUE(player.play().has_value());
        ASSERT_TRUE(waitFor([&] { return player.outputLevels().leftPeak > 0.1f; }, std::chrono::seconds(5)));
        EXPECT_NEAR(player.outputLevels().correlation, -1.0f, 0.02f);
        player.stop();
    }
}

namespace {

/// Mock output that restricts which sample rates / share modes succeed in open().
class SelectiveOutput final : public AudioOutput {
public:
    SelectiveOutput(std::vector<int> exclusiveRates, bool allowShared,
                    ErrorCode exclusiveError = ErrorCode::Unsupported, std::vector<int> sharedRates = {})
        : m_exclusiveRates(std::move(exclusiveRates))
        , m_sharedRates(std::move(sharedRates))
        , m_allowShared(allowShared)
        , m_exclusiveError(exclusiveError) {}

    Result<void> open(const OutputOptions& options) override {
        m_tried.emplace_back(options.mode, options.sampleRate);
        if (options.mode == ShareMode::Exclusive) {
            if (std::find(m_exclusiveRates.begin(), m_exclusiveRates.end(), options.sampleRate) ==
                m_exclusiveRates.end()) {
                return makeError(m_exclusiveError, "exclusive open rejected");
            }
        } else {
            if (!m_allowShared) {
                return makeError(ErrorCode::Unsupported, "shared disabled");
            }
            if (!m_sharedRates.empty() && std::find(m_sharedRates.begin(), m_sharedRates.end(),
                                                    options.sampleRate) == m_sharedRates.end()) {
                return makeError(ErrorCode::Unsupported, "unsupported shared rate");
            }
        }
        m_rate = options.sampleRate;
        m_channels = options.channels;
        return {};
    }

    Result<void> start(RenderSource&) override { return {}; }
    void stop() override {}
    void close() override {}
    [[nodiscard]] OutputPosition position() const override { return {}; }
    [[nodiscard]] std::string deviceName() const override { return "selective"; }

    [[nodiscard]] const std::vector<std::pair<ShareMode, int>>& tried() const { return m_tried; }

private:
    std::vector<int> m_exclusiveRates;
    std::vector<int> m_sharedRates;
    bool m_allowShared = true;
    ErrorCode m_exclusiveError = ErrorCode::Unsupported;
    int m_rate = 48000;
    int m_channels = 2;
    std::vector<std::pair<ShareMode, int>> m_tried;
};

} // namespace

TEST(PlayerTest, ExclusiveModeNegotiatesHighestIntegerFamilyFallbackRate) {
    // Write a 192 kHz 2-ch WAV to simulate a Hi-Res 192 kHz FLAC on a DAC capped at 96 kHz.
    const auto path = std::filesystem::temp_directory_path() / "opus_hires_192k_fallback.wav";
    test::writeToneWav(path, 0, 192000 / 20, 192000);
    struct Cleanup {
        std::filesystem::path p;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove(p, ec);
        }
    } cleanup{path};

    auto output = std::make_unique<SelectiveOutput>(std::vector<int>{48000, 96000, 44100}, true);
    auto* rawOut = output.get();
    PlayerOptions opts;
    opts.mode = ShareMode::Exclusive;
    Player player(std::move(output), opts);

    const auto opened = player.open(path);
    ASSERT_TRUE(opened) << opened.error().message;
    EXPECT_EQ(player.sourceSampleRate(), 192000);
    EXPECT_EQ(player.outputSampleRate(), 96000);
    EXPECT_EQ(player.activeShareMode(), ShareMode::Exclusive);
    ASSERT_GE(rawOut->tried().size(), 2u);
    EXPECT_EQ(rawOut->tried()[0], std::make_pair(ShareMode::Exclusive, 192000));
    EXPECT_EQ(rawOut->tried()[1], std::make_pair(ShareMode::Exclusive, 96000));
}

TEST(PlayerTest, ExclusiveModeFallsBackToSharedWhenDeviceRejectsExclusive) {
    const auto path = std::filesystem::temp_directory_path() / "opus_exclusive_shared_fallback.wav";
    test::writeToneWav(path, 0, 48000 / 20, 48000);
    struct Cleanup {
        std::filesystem::path p;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove(p, ec);
        }
    } cleanup{path};

    auto output = std::make_unique<SelectiveOutput>(std::vector<int>{}, true);
    PlayerOptions opts;
    opts.mode = ShareMode::Exclusive;
    Player player(std::move(output), opts);

    const auto opened = player.open(path);
    ASSERT_TRUE(opened) << opened.error().message;
    EXPECT_EQ(player.activeShareMode(), ShareMode::Shared);
}

TEST(PlayerTest, ExclusiveModeFallsBackToSharedWhenDeviceIsInUse) {
    const auto path = std::filesystem::temp_directory_path() / "opus_exclusive_busy_fallback.wav";
    test::writeToneWav(path, 0, 48000 / 20, 48000);
    struct Cleanup {
        std::filesystem::path p;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove(p, ec);
        }
    } cleanup{path};

    auto output = std::make_unique<SelectiveOutput>(std::vector<int>{}, true, ErrorCode::DeviceUnavailable);
    PlayerOptions opts;
    opts.mode = ShareMode::Exclusive;
    Player player(std::move(output), opts);

    const auto opened = player.open(path);
    ASSERT_TRUE(opened) << opened.error().message;
    EXPECT_EQ(player.activeShareMode(), ShareMode::Shared);
}

TEST(PlayerTest, SharedModeNegotiatesFallbackRateForExoticSourceRate) {
    const auto path = std::filesystem::temp_directory_path() / "opus_shared_exotic_rate.wav";
    test::writeToneWav(path, 0, 7350 / 10, 7350);
    struct Cleanup {
        std::filesystem::path p;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove(p, ec);
        }
    } cleanup{path};

    auto output = std::make_unique<SelectiveOutput>(std::vector<int>{}, true, ErrorCode::Unsupported,
                                                    std::vector<int>{44100, 48000});
    PlayerOptions opts;
    opts.mode = ShareMode::Shared;
    Player player(std::move(output), opts);

    const auto opened = player.open(path);
    ASSERT_TRUE(opened) << opened.error().message;
    EXPECT_EQ(player.sourceSampleRate(), 7350);
    EXPECT_EQ(player.outputSampleRate(), 48000);
    EXPECT_EQ(player.activeShareMode(), ShareMode::Shared);
}

/// Deterministic pull-driven output for exact dual-output waveform, volume, delay, and clock-drift tests.
class ManualOutput final : public AudioOutput {
public:
    explicit ManualOutput(std::string name, bool failOpen = false)
        : m_name(std::move(name))
        , m_failOpen(failOpen) {}

    Result<void> open(const OutputOptions& options) override {
        if (m_failOpen) {
            return makeError(ErrorCode::DeviceUnavailable, "Simulated secondary device unavailable");
        }
        m_channels = options.channels;
        m_rate = options.sampleRate;
        return {};
    }

    Result<void> start(RenderSource& source) override {
        m_source = &source;
        m_frames.store(0);
        return {};
    }
    void stop() override { m_source = nullptr; }
    void close() override { m_source = nullptr; }

    void pull(std::size_t frames, std::vector<float>& out) {
        if (m_source == nullptr) {
            return;
        }
        std::vector<float> block(frames * static_cast<std::size_t>(m_channels));
        m_source->render(block);
        out.insert(out.end(), block.begin(), block.end());
        m_frames.fetch_add(static_cast<std::int64_t>(frames));
    }

    [[nodiscard]] OutputPosition position() const override {
        const std::int64_t f = m_frames.load();
        return {f, static_cast<double>(f) / std::max(1, m_rate)};
    }
    [[nodiscard]] std::string deviceName() const override { return m_name; }

private:
    std::string m_name;
    bool m_failOpen = false;
    int m_channels = 2;
    int m_rate = 44100;
    RenderSource* m_source = nullptr;
    std::atomic<std::int64_t> m_frames{0};
};

TEST(PlayerTest, DualOutputMirrorsAudioWithIndependentVolume) {
    const auto path = std::filesystem::temp_directory_path() / "opus_dual_output_volume.wav";
    // 1.5 seconds of stereo 44.1 kHz test signal.
    test::writeToneWav(path, 0, kToneRate * 3 / 2, kToneRate);
    struct Cleanup {
        std::filesystem::path p;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove(p, ec);
        }
    } cleanup{path};

    auto primaryOwned = std::make_unique<ManualOutput>("Headphones");
    ManualOutput* primary = primaryOwned.get();
    ManualOutput* secondary = nullptr;

    PlayerOptions opts;
    opts.mode = ShareMode::Shared;
    opts.deviceId = "dev-headphones";
    opts.secondaryDeviceId = "dev-speakers";
    opts.secondaryVolume = 0.5;
    opts.secondaryDelayMs = 0;

    Player player(std::move(primaryOwned), opts);
    player.setSecondaryOutputFactory([&] {
        auto out = std::make_unique<ManualOutput>("Speakers");
        secondary = out.get();
        return out;
    });

    const auto opened = player.open(path);
    ASSERT_TRUE(opened) << opened.error().message;
    ASSERT_TRUE(player.secondaryOutputActive());
    EXPECT_EQ(player.secondaryDeviceName(), "Speakers");
    EXPECT_TRUE(player.secondaryOutputError().empty());

    ASSERT_TRUE(player.play());

    std::vector<float> priBuf;
    std::vector<float> secBuf;
    // Step ~1.0 s (90 blocks x 512 frames = 46,080 frames) in lockstep.
    for (int i = 0; i < 90; ++i) {
        primary->pull(512, priBuf);
        secondary->pull(512, secBuf);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    player.stop();

    EXPECT_EQ(player.underruns(), 0u);
    EXPECT_EQ(player.secondaryUnderruns(), 0u);

    // Measure steady-state RMS over the second half (well past fade-in and 20 ms prime cushion).
    auto rmsHalf = [](const std::vector<float>& buf) {
        const std::size_t start = buf.size() / 2;
        double sumSq = 0.0;
        for (std::size_t i = start; i < buf.size(); ++i) {
            sumSq += static_cast<double>(buf[i]) * static_cast<double>(buf[i]);
        }
        return std::sqrt(sumSq / static_cast<double>(buf.size() - start));
    };
    const double priRms = rmsHalf(priBuf);
    const double secRms = rmsHalf(secBuf);
    ASSERT_GT(priRms, 0.1);
    EXPECT_NEAR(secRms / priRms, 0.5, 0.03);
}

TEST(PlayerTest, DualOutputTracksClockDriftAndDelayWithoutUnderruns) {
    const auto path = std::filesystem::temp_directory_path() / "opus_dual_output_drift.wav";
    // 3.0 seconds of stereo 44.1 kHz test signal.
    test::writeToneWav(path, 0, kToneRate * 3, kToneRate);
    struct Cleanup {
        std::filesystem::path p;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove(p, ec);
        }
    } cleanup{path};

    auto primaryOwned = std::make_unique<ManualOutput>("Headphones");
    ManualOutput* primary = primaryOwned.get();
    ManualOutput* secondary = nullptr;

    PlayerOptions opts;
    opts.mode = ShareMode::Shared;
    opts.deviceId = "dev-headphones";
    opts.secondaryDeviceId = "dev-speakers";
    opts.secondaryVolume = 1.0;
    opts.secondaryDelayMs = 45;

    Player player(std::move(primaryOwned), opts);
    player.setSecondaryOutputFactory([&] {
        auto out = std::make_unique<ManualOutput>("Speakers");
        secondary = out.get();
        return out;
    });

    ASSERT_TRUE(player.open(path));
    ASSERT_TRUE(player.secondaryOutputActive());
    ASSERT_TRUE(player.play());

    std::vector<float> priBuf;
    std::vector<float> secBuf;
    // Simulate +250 ppm faster secondary crystal (every 8th block pulls 1 extra frame = ~+244 ppm)
    // across ~2.2 seconds of audio (190 blocks).
    for (int i = 0; i < 190; ++i) {
        primary->pull(512, priBuf);
        secondary->pull((i % 8 == 0) ? 513u : 512u, secBuf);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    player.stop();

    EXPECT_EQ(player.underruns(), 0u);
    EXPECT_EQ(player.secondaryUnderruns(), 0u);

    // First 35 ms of secondary must still be silent due to 20 ms base + 45 ms requested delay.
    const std::size_t silentSamples = static_cast<std::size_t>(0.035 * kToneRate) * 2;
    double earlyPeak = 0.0;
    for (std::size_t i = 0; i < std::min(silentSamples, secBuf.size()); ++i) {
        earlyPeak = std::max(earlyPeak, static_cast<double>(std::abs(secBuf[i])));
    }
    EXPECT_LT(earlyPeak, 1e-4);

    // Tail of secondary must carry full signal energy (no drift collapse or starvation).
    double tailSq = 0.0;
    const std::size_t tailStart = secBuf.size() * 3 / 4;
    for (std::size_t i = tailStart; i < secBuf.size(); ++i) {
        tailSq += static_cast<double>(secBuf[i]) * static_cast<double>(secBuf[i]);
    }
    const double tailRms = std::sqrt(tailSq / static_cast<double>(secBuf.size() - tailStart));
    EXPECT_GT(tailRms, 0.1);
}

TEST(PlayerTest, DualOutputFailureDoesNotBreakPrimaryPlayback) {
    const auto path = std::filesystem::temp_directory_path() / "opus_dual_output_failopen.wav";
    test::writeToneWav(path, 0, kToneRate / 4, kToneRate);
    struct Cleanup {
        std::filesystem::path p;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove(p, ec);
        }
    } cleanup{path};

    auto primaryOwned = std::make_unique<ManualOutput>("Headphones");
    PlayerOptions opts;
    opts.mode = ShareMode::Shared;
    opts.deviceId = "dev-headphones";
    opts.secondaryDeviceId = "dev-unplugged-speakers";

    Player player(std::move(primaryOwned), opts);
    player.setSecondaryOutputFactory([] { return std::make_unique<ManualOutput>("Unplugged", true); });

    const auto opened = player.open(path);
    ASSERT_TRUE(opened) << opened.error().message;
    EXPECT_FALSE(player.secondaryOutputActive());
    EXPECT_FALSE(player.secondaryOutputError().empty());
    ASSERT_TRUE(player.play());
    player.stop();
}

TEST(PlayerTest, DualOutputSurvivesLargeExclusivePrimaryBurstsWithoutStuttering) {
    const auto path = std::filesystem::temp_directory_path() / "opus_dual_output_exclusive_burst.wav";
    // 2.5 seconds of stereo 44.1 kHz test signal.
    test::writeToneWav(path, 0, kToneRate * 5 / 2, kToneRate);
    struct Cleanup {
        std::filesystem::path p;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove(p, ec);
        }
    } cleanup{path};

    auto primaryOwned = std::make_unique<ManualOutput>("Exclusive DAC");
    ManualOutput* primary = primaryOwned.get();
    ManualOutput* secondary = nullptr;

    PlayerOptions opts;
    opts.mode = ShareMode::Exclusive;
    opts.deviceId = "dev-exclusive-headphones";
    opts.secondaryDeviceId = "dev-shared-speakers";
    opts.bufferMilliseconds = 40;
    opts.secondaryVolume = 1.0;
    opts.secondaryDelayMs = 0;

    Player player(std::move(primaryOwned), opts);
    player.setSecondaryOutputFactory([&] {
        auto out = std::make_unique<ManualOutput>("Shared Speakers");
        secondary = out.get();
        return out;
    });

    ASSERT_TRUE(player.open(path));
    ASSERT_TRUE(player.secondaryOutputActive());
    ASSERT_TRUE(player.play());

    std::vector<float> priBuf;
    std::vector<float> secBuf;
    // Simulate WASAPI Exclusive 40 ms bursts (1764 frames per primary wake) paired with
    // WASAPI Shared 10 ms callbacks (4 x 441 frames per secondary wake) for ~2.0 s.
    for (int burst = 0; burst < 50; ++burst) {
        primary->pull(1764, priBuf);
        for (int sub = 0; sub < 4; ++sub) {
            secondary->pull(441, secBuf);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    player.stop();

    EXPECT_EQ(player.underruns(), 0u);
    EXPECT_EQ(player.secondaryUnderruns(), 0u);

    // Steady-state second half of secondary must carry full uninterrupted signal (no silent gaps).
    double tailSq = 0.0;
    const std::size_t tailStart = secBuf.size() / 2;
    for (std::size_t i = tailStart; i < secBuf.size(); ++i) {
        tailSq += static_cast<double>(secBuf[i]) * static_cast<double>(secBuf[i]);
    }
    const double tailRms = std::sqrt(tailSq / static_cast<double>(secBuf.size() - tailStart));
    EXPECT_GT(tailRms, 0.15);
}

TEST(PlayerTest, ReportsOutputStallWhenBackendStalls) {
    class StallableOutput final : public AudioOutput {
    public:
        Result<void> open(const OutputOptions&) override {
            m_stalled.store(false);
            return {};
        }
        Result<void> start(RenderSource&) override {
            m_stalled.store(false);
            return {};
        }
        void stop() override {}
        void close() override {}
        [[nodiscard]] OutputPosition position() const override { return {}; }
        [[nodiscard]] std::string deviceName() const override { return "stallable"; }
        [[nodiscard]] bool stalled() const noexcept override { return m_stalled.load(); }
        void triggerStall() { m_stalled.store(true); }

    private:
        std::atomic_bool m_stalled{false};
    };

    const auto path = std::filesystem::temp_directory_path() / "opus_output_stall_detect.wav";
    test::writeToneWav(path, 0, kToneRate / 4, kToneRate);
    struct Cleanup {
        std::filesystem::path p;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove(p, ec);
        }
    } cleanup{path};

    auto outOwned = std::make_unique<StallableOutput>();
    StallableOutput* out = outOwned.get();
    Player player(std::move(outOwned));
    ASSERT_TRUE(player.open(path));
    EXPECT_FALSE(player.outputStalled());
    ASSERT_TRUE(player.play());
    EXPECT_FALSE(player.outputStalled());
    out->triggerStall();
    EXPECT_TRUE(player.outputStalled());
    player.stop();
    EXPECT_FALSE(player.outputStalled());
}

} // namespace
} // namespace opus::audio
