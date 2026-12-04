// SPDX-License-Identifier: GPL-3.0-or-later
// float32 → device sample formats. Pure C++, shared by every output backend.
#pragma once

#include "opus/audio/AudioOutput.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>

namespace opus::audio {

/// Bytes per sample in the device buffer for `type`.
constexpr int deviceBytesPerSample(DeviceSampleType type) noexcept {
    return type == DeviceSampleType::Int16 ? 2 : 4;
}

/// Converts float samples (full scale ±1.0) into the device format at `out`, which must hold
/// `in.size() * deviceBytesPerSample(type)` bytes. Integer targets round to nearest and clamp.
///
/// The inverse of the decoder's integer → float scaling (s / 2^(bits-1)), so 16- and 24-bit
/// sources come out bit for bit: float32 holds 24 bits of mantissa exactly. 24-bit samples are
/// left-justified in 32-bit containers, as WASAPI expects. [thread: audio-rt] — no allocation.
inline void convertFromFloat(std::span<const float> in, void* out, DeviceSampleType type) noexcept {
    switch (type) {
    case DeviceSampleType::Float32:
        std::memcpy(out, in.data(), in.size_bytes());
        break;
    case DeviceSampleType::Int16: {
        auto* dst = static_cast<std::int16_t*>(out);
        for (std::size_t i = 0; i < in.size(); ++i) {
            dst[i] = static_cast<std::int16_t>(std::clamp(std::lrint(in[i] * 32768.0f), -32768L, 32767L));
        }
        break;
    }
    case DeviceSampleType::Int24In32: {
        auto* dst = static_cast<std::int32_t*>(out);
        for (std::size_t i = 0; i < in.size(); ++i) {
            const long v = std::clamp(std::lrint(in[i] * 8388608.0f), -8388608L, 8388607L);
            dst[i] = static_cast<std::int32_t>(v * 256);
        }
        break;
    }
    case DeviceSampleType::Int32: {
        auto* dst = static_cast<std::int32_t*>(out);
        for (std::size_t i = 0; i < in.size(); ++i) {
            const double v =
                std::clamp(static_cast<double>(in[i]) * 2147483648.0, -2147483648.0, 2147483647.0);
            dst[i] = static_cast<std::int32_t>(std::llrint(v));
        }
        break;
    }
    }
}

} // namespace opus::audio
