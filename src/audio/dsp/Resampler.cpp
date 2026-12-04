// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/Resampler.h"

#include <soxr.h>

#include <algorithm>
#include <cmath>

namespace opus::audio {

struct Resampler::State {
    soxr_t soxr = nullptr;
};

Resampler::Resampler(int channels, double speed)
    : m_state(std::make_unique<State>())
    , m_channels(channels)
    , m_speed(std::clamp(speed, 1.0 / kMaxSpeed, kMaxSpeed)) {
    const soxr_io_spec_t io = soxr_io_spec(SOXR_FLOAT64_I, SOXR_FLOAT64_I);
    const soxr_quality_spec_t quality = soxr_quality_spec(SOXR_HQ, SOXR_VR);
    soxr_error_t error = nullptr;
    // Variable-rate mode: create with the largest io ratio ever needed, then set the actual one.
    m_state->soxr =
        soxr_create(kMaxSpeed, 1.0, static_cast<unsigned>(channels), &error, &io, &quality, nullptr);
    if (error == nullptr) {
        soxr_set_io_ratio(m_state->soxr, m_speed, 0);
    }
}

Resampler::~Resampler() {
    soxr_delete(m_state->soxr);
}

void Resampler::setSpeed(double speed, int glideFrames) {
    m_speed = std::clamp(speed, 1.0 / kMaxSpeed, kMaxSpeed);
    soxr_set_io_ratio(m_state->soxr, m_speed, static_cast<std::size_t>(std::max(0, glideFrames)));
}

void Resampler::process(std::span<const double> in, std::vector<double>& out) {
    const auto channels = static_cast<std::size_t>(m_channels);
    std::size_t frames = in.size() / channels;
    const double* src = in.data();
    while (true) {
        // Room for everything this input can produce at the slowest speed, plus the filter tail.
        const std::size_t room = static_cast<std::size_t>(static_cast<double>(frames) * kMaxSpeed) + 256;
        const std::size_t start = out.size();
        out.resize(start + room * channels);
        std::size_t used = 0;
        std::size_t made = 0;
        soxr_process(m_state->soxr, src, frames, &used, out.data() + start, room, &made);
        out.resize(start + made * channels);
        src += used * channels;
        frames -= used;
        if (frames == 0 || (used == 0 && made == 0)) {
            return;
        }
    }
}

double Resampler::delayFrames() const {
    return soxr_delay(m_state->soxr);
}

void Resampler::clear() {
    soxr_clear(m_state->soxr);
    soxr_set_io_ratio(m_state->soxr, m_speed, 0);
}

struct FixedResampler::State {
    soxr_t soxr = nullptr;
};

FixedResampler::FixedResampler(int inputRate, int outputRate, int channels)
    : m_state(std::make_unique<State>())
    , m_inputRate(std::max(1, inputRate))
    , m_outputRate(std::max(1, outputRate))
    , m_channels(std::max(1, channels)) {
    const soxr_io_spec_t io = soxr_io_spec(SOXR_FLOAT64_I, SOXR_FLOAT64_I);
    const soxr_quality_spec_t quality = soxr_quality_spec(SOXR_VHQ, SOXR_LINEAR_PHASE);
    soxr_error_t error = nullptr;
    m_state->soxr = soxr_create(static_cast<double>(m_inputRate), static_cast<double>(m_outputRate),
                                static_cast<unsigned>(m_channels), &error, &io, &quality, nullptr);
}

FixedResampler::~FixedResampler() {
    soxr_delete(m_state->soxr);
}

void FixedResampler::process(std::span<const double> in, std::vector<double>& out) {
    if (in.empty() || m_state->soxr == nullptr) {
        return;
    }
    const auto channels = static_cast<std::size_t>(m_channels);
    std::size_t frames = in.size() / channels;
    const double* src = in.data();
    const double ratio = static_cast<double>(m_outputRate) / static_cast<double>(m_inputRate);
    while (frames > 0) {
        const std::size_t room =
            static_cast<std::size_t>(std::ceil(static_cast<double>(frames) * ratio)) + 256;
        const std::size_t start = out.size();
        out.resize(start + room * channels);
        std::size_t used = 0;
        std::size_t made = 0;
        soxr_process(m_state->soxr, src, frames, &used, out.data() + start, room, &made);
        out.resize(start + made * channels);
        src += used * channels;
        frames -= used;
        if (used == 0 && made == 0) {
            return;
        }
    }
}

void FixedResampler::flush(std::vector<double>& out) {
    if (m_state->soxr == nullptr) {
        return;
    }
    const auto channels = static_cast<std::size_t>(m_channels);
    while (true) {
        constexpr std::size_t kRoom = 2048;
        const std::size_t start = out.size();
        out.resize(start + kRoom * channels);
        std::size_t made = 0;
        soxr_process(m_state->soxr, nullptr, 0, nullptr, out.data() + start, kRoom, &made);
        out.resize(start + made * channels);
        if (made == 0) {
            return;
        }
    }
}

double FixedResampler::delayFrames() const {
    return m_state->soxr ? soxr_delay(m_state->soxr) : 0.0;
}

void FixedResampler::clear() {
    if (m_state->soxr) {
        soxr_clear(m_state->soxr);
    }
}

} // namespace opus::audio
