// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/TestSignalGenerator.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <numbers>
#include <vector>

namespace opus::audio {

namespace {

constexpr double kPi = std::numbers::pi;
constexpr double kTwoPi = 2.0 * std::numbers::pi;

void putU16(std::ofstream& out, std::uint16_t v) {
    const char bytes[2] = {static_cast<char>(v & 0xFFu), static_cast<char>((v >> 8) & 0xFFu)};
    out.write(bytes, 2);
}

void putU32(std::ofstream& out, std::uint32_t v) {
    const char bytes[4] = {static_cast<char>(v & 0xFFu), static_cast<char>((v >> 8) & 0xFFu),
                           static_cast<char>((v >> 16) & 0xFFu), static_cast<char>((v >> 24) & 0xFFu)};
    out.write(bytes, 4);
}

void putS24(std::vector<char>& buf, double sample) {
    const double clamped = std::clamp(sample, -1.0, 1.0);
    const auto q = static_cast<std::int32_t>(std::llround(clamped * 8388607.0));
    const auto u = static_cast<std::uint32_t>(q);
    buf.push_back(static_cast<char>(u & 0xFFu));
    buf.push_back(static_cast<char>((u >> 8) & 0xFFu));
    buf.push_back(static_cast<char>((u >> 16) & 0xFFu));
}

double edgeEnvelope(std::size_t frame, std::size_t totalFrames, std::size_t fadeFrames) noexcept {
    if (fadeFrames == 0 || totalFrames <= 2 * fadeFrames) {
        return 1.0;
    }
    if (frame < fadeFrames) {
        return 0.5 - 0.5 * std::cos(kPi * static_cast<double>(frame) / static_cast<double>(fadeFrames));
    }
    if (frame >= totalFrames - fadeFrames) {
        const std::size_t rem = totalFrames - 1 - frame;
        return 0.5 - 0.5 * std::cos(kPi * static_cast<double>(rem) / static_cast<double>(fadeFrames));
    }
    return 1.0;
}

double segmentEnvelope(double localSec, double segLenSec) noexcept {
    constexpr double kFade = 0.015;
    if (localSec < 0.0 || localSec >= segLenSec) {
        return 0.0;
    }
    if (localSec < kFade) {
        return 0.5 - 0.5 * std::cos(kPi * localSec / kFade);
    }
    if (localSec > segLenSec - kFade) {
        return 0.5 - 0.5 * std::cos(kPi * (segLenSec - localSec) / kFade);
    }
    return 1.0;
}

} // namespace

bool parseTestSignalKind(std::string_view name, TestSignalKind& out) noexcept {
    if (name == "sine1k") {
        out = TestSignalKind::Sine1k;
        return true;
    }
    if (name == "lr" || name == "lrcheck") {
        out = TestSignalKind::LeftRightCheck;
        return true;
    }
    if (name == "polarity" || name == "phase") {
        out = TestSignalKind::PolarityCheck;
        return true;
    }
    if (name == "pink" || name == "pinknoise") {
        out = TestSignalKind::PinkNoise;
        return true;
    }
    if (name == "sweep" || name == "logsweep") {
        out = TestSignalKind::LogSweep;
        return true;
    }
    return false;
}

Result<void> writeTestSignalWav(TestSignalKind kind, const std::filesystem::path& destPath, int sampleRate) {
    const int sr = std::clamp(sampleRate, 44100, 192000);
    const double durationSec = (kind == TestSignalKind::Sine1k) ? 4.0 : 5.0;
    const auto totalFrames = static_cast<std::size_t>(std::llround(durationSec * static_cast<double>(sr)));
    const auto fadeFrames = static_cast<std::size_t>(std::llround(0.020 * static_cast<double>(sr)));

    std::error_code ec;
    if (destPath.has_parent_path()) {
        std::filesystem::create_directories(destPath.parent_path(), ec);
    }

    std::vector<char> pcm;
    pcm.reserve(totalFrames * 2 * 3);

    // Deterministic xorshift64* PRNG + Paul Kellet 7-pole pink noise filter state
    std::uint64_t rng = 0x4F50555343414C31ULL;
    auto nextWhite = [&rng]() noexcept -> double {
        rng ^= rng >> 12;
        rng ^= rng << 25;
        rng ^= rng >> 27;
        const std::uint64_t val = rng * 0x2545F4914F6CDD1DULL;
        const double u = static_cast<double>(val >> 11) * (1.0 / 9007199254740992.0);
        return u * 2.0 - 1.0;
    };
    double b0 = 0.0;
    double b1 = 0.0;
    double b2 = 0.0;
    double b3 = 0.0;
    double b4 = 0.0;
    double b5 = 0.0;
    double b6 = 0.0;

    // -12 dBFS amplitude (~0.2512)
    constexpr double kRefAmp = 0.251188643150958;
    // Log sweep constants (20 Hz -> 20 kHz over durationSec)
    constexpr double kF0 = 20.0;
    constexpr double kF1 = 20000.0;
    const double kSweepRate = std::log(kF1 / kF0) / durationSec;

    for (std::size_t i = 0; i < totalFrames; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(sr);
        const double env = edgeEnvelope(i, totalFrames, fadeFrames);
        double left = 0.0;
        double right = 0.0;

        switch (kind) {
        case TestSignalKind::Sine1k: {
            const double s = kRefAmp * env * std::sin(kTwoPi * 1000.0 * t);
            left = s;
            right = s;
            break;
        }
        case TestSignalKind::LeftRightCheck: {
            if (t < 1.5) {
                left = kRefAmp * segmentEnvelope(t, 1.5) * std::sin(kTwoPi * 440.0 * t);
            } else if (t >= 1.8 && t < 3.3) {
                right = kRefAmp * segmentEnvelope(t - 1.8, 1.5) * std::sin(kTwoPi * 660.0 * (t - 1.8));
            } else if (t >= 3.6 && t < 5.0) {
                const double s =
                    kRefAmp * segmentEnvelope(t - 3.6, 1.4) * std::sin(kTwoPi * 523.25 * (t - 3.6));
                left = s;
                right = s;
            }
            break;
        }
        case TestSignalKind::PolarityCheck: {
            if (t < 2.4) {
                const double s = kRefAmp * segmentEnvelope(t, 2.4) * std::sin(kTwoPi * 120.0 * t);
                left = s;
                right = s; // In-phase (+1.0 correlation)
            } else if (t >= 2.6 && t < 5.0) {
                const double s =
                    kRefAmp * segmentEnvelope(t - 2.6, 2.4) * std::sin(kTwoPi * 120.0 * (t - 2.6));
                left = s;
                right = -s; // Inverted phase (-1.0 correlation)
            }
            break;
        }
        case TestSignalKind::PinkNoise: {
            const double white = nextWhite();
            b0 = 0.99886 * b0 + white * 0.0555179;
            b1 = 0.99332 * b1 + white * 0.0750759;
            b2 = 0.96900 * b2 + white * 0.1538520;
            b3 = 0.86650 * b3 + white * 0.3104856;
            b4 = 0.55000 * b4 + white * 0.5329522;
            b5 = -0.7616 * b5 - white * 0.0168980;
            const double pink = (b0 + b1 + b2 + b3 + b4 + b5 + b6 + white * 0.5362) * 0.062 * env;
            b6 = white * 0.115926;
            left = pink;
            right = pink;
            break;
        }
        case TestSignalKind::LogSweep: {
            const double phase = kTwoPi * kF0 * (std::exp(kSweepRate * t) - 1.0) / kSweepRate;
            const double s = kRefAmp * env * std::sin(phase);
            left = s;
            right = s;
            break;
        }
        }

        putS24(pcm, left);
        putS24(pcm, right);
    }

    std::ofstream out(destPath, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        return makeError(ErrorCode::IoError, "cannot open test signal destination file for writing");
    }
    const auto dataBytes = static_cast<std::uint32_t>(pcm.size());
    out.write("RIFF", 4);
    putU32(out, 36u + dataBytes);
    out.write("WAVEfmt ", 8);
    putU32(out, 16u);
    putU16(out, 1u); // PCM
    putU16(out, 2u); // Stereo
    putU32(out, static_cast<std::uint32_t>(sr));
    putU32(out, static_cast<std::uint32_t>(sr * 2 * 3));
    putU16(out, 6u);  // Block align (2 ch * 3 bytes)
    putU16(out, 24u); // 24-bit
    out.write("data", 4);
    putU32(out, dataBytes);
    out.write(pcm.data(), static_cast<std::streamsize>(pcm.size()));
    if (!out.good()) {
        return makeError(ErrorCode::IoError, "failed writing test signal WAV data");
    }
    return {};
}

} // namespace opus::audio
