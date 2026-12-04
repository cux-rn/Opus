// SPDX-License-Identifier: GPL-3.0-or-later
// Test helpers: small 16-bit stereo PCM WAV files written from a formula, possibly in pieces.
#pragma once

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <string>

namespace opus::audio::test {

inline constexpr int kToneRate = 44100;
inline constexpr int kToneChannels = 2;

/// Writes frames [first, first + count); `sample(frame, channel)` gives each 16-bit value.
template <typename SampleFn>
std::filesystem::path writeWav(const std::filesystem::path& path, std::int64_t first, std::int64_t count,
                               SampleFn sample, int sampleRate = kToneRate) {
    std::ofstream out(path, std::ios::binary);
    auto put = [&out](auto value) {
        out.write(reinterpret_cast<const char*>(&value), sizeof(value));
    };
    const auto dataBytes = static_cast<std::uint32_t>(count * kToneChannels * 2);
    out.write("RIFF", 4);
    put(static_cast<std::uint32_t>(36 + dataBytes));
    out.write("WAVEfmt ", 8);
    put(std::uint32_t{16});
    put(std::uint16_t{1}); // PCM
    put(static_cast<std::uint16_t>(kToneChannels));
    put(static_cast<std::uint32_t>(sampleRate));
    put(static_cast<std::uint32_t>(sampleRate * kToneChannels * 2));
    put(static_cast<std::uint16_t>(kToneChannels * 2));
    put(std::uint16_t{16});
    out.write("data", 4);
    put(dataBytes);
    for (std::int64_t i = first; i < first + count; ++i) {
        for (int c = 0; c < kToneChannels; ++c) {
            put(static_cast<std::int16_t>(sample(i, c)));
        }
    }
    return path;
}

/// A continuous 440 Hz tone at absolute frame `i`, as stored in the file.
inline std::int16_t toneSample(std::int64_t i) {
    const double v = 0.5 * std::sin(2.0 * std::numbers::pi * 440.0 * static_cast<double>(i) / kToneRate);
    return static_cast<std::int16_t>(std::lround(v * 32767.0));
}

/// The same sample as the decoder returns it (int16 / 32768).
inline double toneValue(std::int64_t i) {
    return static_cast<double>(toneSample(i)) / 32768.0;
}

/// Writes frames [first, first + count) of the tone. Left and right are identical.
inline std::filesystem::path writeToneWav(const std::filesystem::path& path, std::int64_t first,
                                          std::int64_t count, int sampleRate = kToneRate) {
    return writeWav(
        path, first, count,
        [sampleRate](std::int64_t i, int) {
            const double v =
                0.5 * std::sin(2.0 * std::numbers::pi * 440.0 * static_cast<double>(i) / sampleRate);
            return static_cast<std::int16_t>(std::lround(v * 32767.0));
        },
        sampleRate);
}

/// A signal that says where it came from, even through a fade: left = frame index modulo
/// 32768, right = a constant reference of 0.5. Under any gain, left / right recovers the index,
/// and any jump in the right channel would be a click.
inline constexpr std::int16_t kIndexReference = 16384;
inline constexpr std::int64_t kIndexModulo = 32768;

inline std::filesystem::path writeIndexWav(const std::filesystem::path& path, std::int64_t first,
                                           std::int64_t count) {
    return writeWav(path, first, count, [](std::int64_t i, int channel) {
        return channel == 0 ? static_cast<std::int16_t>(i % kIndexModulo) : kIndexReference;
    });
}

/// Frame index (modulo kIndexModulo) carried by one output frame of the index signal.
inline std::int64_t decodeIndex(float left, float right) {
    return std::llround(static_cast<double>(left) / static_cast<double>(right) * kIndexReference);
}

} // namespace opus::audio::test
