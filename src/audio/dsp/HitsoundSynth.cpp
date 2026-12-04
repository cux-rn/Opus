// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/HitsoundSynth.h"

#include "opus/audio/Decoder.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace opus::audio {

namespace {

constexpr double kTwoPi = 2.0 * std::numbers::pi;
constexpr double kMaxCustomSampleSeconds = 4.0;
constexpr std::size_t kDecodeChunkFrames = 2048;

double nextNoise(std::uint64_t& state) noexcept {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return (static_cast<double>(state & 0xFFFFFFFFu) / 2147483648.0) - 1.0;
}

std::vector<double> synthNormal(int sr) {
    // Crisp damped woodblock/click transient (pitch glide 820 -> 410 Hz + short noise click).
    const std::size_t len = static_cast<std::size_t>(sr * 0.042);
    std::vector<double> out(len, 0.0);
    std::uint64_t rng = 0x9E3779B97F4A7C15ull;
    double phase = 0.0;
    for (std::size_t i = 0; i < len; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(sr);
        const double freq = 410.0 + 410.0 * std::exp(-t * 140.0);
        phase += kTwoPi * freq / static_cast<double>(sr);
        const double attack = std::min(1.0, t / 0.0012);
        const double env = attack * std::exp(-t * 88.0);
        const double click = std::exp(-t * 420.0) * nextNoise(rng) * 0.35;
        out[i] = 0.55 * (std::sin(phase) * env + click);
    }
    return out;
}

std::vector<double> synthWhistle(int sr) {
    // Airy high harmonic chime (2350 Hz + 4700 Hz soft overtone).
    const std::size_t len = static_cast<std::size_t>(sr * 0.060);
    std::vector<double> out(len, 0.0);
    for (std::size_t i = 0; i < len; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(sr);
        const double attack = std::min(1.0, t / 0.002);
        const double env = attack * std::exp(-t * 62.0);
        const double tone = 0.72 * std::sin(kTwoPi * 2350.0 * t) + 0.28 * std::sin(kTwoPi * 4700.0 * t);
        out[i] = 0.34 * tone * env;
    }
    return out;
}

std::vector<double> synthFinish(int sr) {
    // Warm crash splash + low-mid body thump (175 Hz + high-passed deterministic noise).
    const std::size_t len = static_cast<std::size_t>(sr * 0.145);
    std::vector<double> out(len, 0.0);
    std::uint64_t rng = 0xD1B54A32D192ED03ull;
    double prevNoise = 0.0;
    for (std::size_t i = 0; i < len; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(sr);
        const double n = nextNoise(rng);
        const double hp = n - 0.85 * prevNoise;
        prevNoise = n;
        const double body = std::sin(kTwoPi * 175.0 * t) * std::exp(-t * 28.0) * 0.45;
        const double splash = hp * std::exp(-t * 24.0) * 0.30;
        out[i] = 0.48 * (body + splash);
    }
    return out;
}

std::vector<double> synthClap(int sr) {
    // Tight 3-tap micro-delayed handclap burst (0 ms, 7 ms, 14 ms).
    const std::size_t len = static_cast<std::size_t>(sr * 0.055);
    std::vector<double> out(len, 0.0);
    std::uint64_t rng = 0x517CC1B727220A95ull;
    double prev = 0.0;
    for (std::size_t i = 0; i < len; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(sr);
        const double n = nextNoise(rng);
        const double hp = n - 0.72 * prev;
        prev = n;
        auto burst = [t](double onset, double decay) {
            return t >= onset ? std::exp(-(t - onset) * decay) : 0.0;
        };
        const double env = 0.65 * burst(0.0, 260.0) + 0.55 * burst(0.007, 260.0) + burst(0.014, 95.0);
        out[i] = 0.36 * hp * env;
    }
    return out;
}

std::vector<double> resampleMono(const HitsoundSynth::SampleBuffer& src, int targetRate) {
    if (src.mono.empty()) {
        return {};
    }
    const int srcRate = src.sampleRate > 0 ? src.sampleRate : targetRate;
    if (srcRate == targetRate || src.mono.size() == 1) {
        return src.mono;
    }
    const double ratio = static_cast<double>(srcRate) / static_cast<double>(targetRate);
    const std::size_t outLen = std::max<std::size_t>(
        1, static_cast<std::size_t>(std::llround(static_cast<double>(src.mono.size()) / ratio)));
    std::vector<double> out(outLen, 0.0);
    const std::size_t lastIdx = src.mono.size() - 1;
    for (std::size_t i = 0; i < outLen; ++i) {
        const double pos = static_cast<double>(i) * ratio;
        const std::size_t idx0 = std::min(lastIdx, static_cast<std::size_t>(pos));
        const std::size_t idx1 = std::min(lastIdx, idx0 + 1);
        const double frac = pos - static_cast<double>(idx0);
        out[i] = src.mono[idx0] + frac * (src.mono[idx1] - src.mono[idx0]);
    }
    return out;
}

} // namespace

HitsoundSynth::HitsoundSynth(int sampleRate) {
    prepare(sampleRate);
}

void HitsoundSynth::prepare(int sampleRate) {
    m_sampleRate = std::max(8000, sampleRate);
    m_samples[0] = synthNormal(m_sampleRate);
    m_samples[1] = synthWhistle(m_sampleRate);
    m_samples[2] = synthFinish(m_sampleRate);
    m_samples[3] = synthClap(m_sampleRate);
    rebuildPreparedCustomSamples();
    for (Voice& v : m_voices) {
        v.active = false;
    }
}

void HitsoundSynth::rebuildPreparedCustomSamples() {
    m_preparedCustomSamples.clear();
    m_preparedCustomSamples.reserve(m_rawCustomSamples.size());
    for (const SampleBuffer& raw : m_rawCustomSamples) {
        m_preparedCustomSamples.push_back(resampleMono(raw, m_sampleRate));
    }
}

void HitsoundSynth::setEvents(std::vector<Event> events) {
    m_events = std::move(events);
    m_cursor = 0;
    for (Voice& v : m_voices) {
        v.active = false;
    }
}

void HitsoundSynth::setCustomSamples(std::vector<SampleBuffer> samples) {
    m_rawCustomSamples = std::move(samples);
    rebuildPreparedCustomSamples();
    for (Voice& v : m_voices) {
        v.active = false;
    }
}

void HitsoundSynth::setUseCustomSamples(bool use) noexcept {
    if (m_useCustomSamples == use) {
        return;
    }
    m_useCustomSamples = use;
    for (Voice& v : m_voices) {
        v.active = false;
    }
}

void HitsoundSynth::clear() {
    m_events.clear();
    m_rawCustomSamples.clear();
    m_preparedCustomSamples.clear();
    m_cursor = 0;
    for (Voice& v : m_voices) {
        v.active = false;
    }
}

void HitsoundSynth::seek(double timeSeconds) {
    for (Voice& v : m_voices) {
        v.active = false;
    }
    const double t = std::max(0.0, timeSeconds);
    const auto it = std::lower_bound(m_events.begin(), m_events.end(), t,
                                     [](const Event& e, double target) { return e.timeSeconds < target; });
    m_cursor = static_cast<std::size_t>(it - m_events.begin());
}

void HitsoundSynth::startVoice(int kind, int customSampleId, double gain, std::size_t frameOffset,
                               std::span<double> buffer, int channels) {
    const std::vector<double>* wavPtr = nullptr;
    if (customSampleId >= 0) {
        if (static_cast<std::size_t>(customSampleId) >= m_preparedCustomSamples.size()) {
            return;
        }
        wavPtr = &m_preparedCustomSamples[static_cast<std::size_t>(customSampleId)];
    } else {
        if (kind < 0 || kind >= 4) {
            return;
        }
        wavPtr = &m_samples[static_cast<std::size_t>(kind)];
    }

    const auto& wav = *wavPtr;
    if (wav.empty()) {
        return;
    }
    const std::size_t totalFrames = buffer.size() / static_cast<std::size_t>(channels);
    const std::size_t avail = totalFrames > frameOffset ? (totalFrames - frameOffset) : 0;
    const std::size_t renderNow = std::min(avail, wav.size());

    for (std::size_t i = 0; i < renderNow; ++i) {
        const double sample = wav[i] * gain;
        const std::size_t base = (frameOffset + i) * static_cast<std::size_t>(channels);
        for (int c = 0; c < channels; ++c) {
            buffer[base + static_cast<std::size_t>(c)] += sample;
        }
    }

    if (renderNow < wav.size()) {
        // Allocate a voice slot (steal the oldest/furthest-along voice if pool is full).
        Voice* slot = nullptr;
        std::size_t maxOffset = 0;
        for (Voice& v : m_voices) {
            if (!v.active) {
                slot = &v;
                break;
            }
            if (slot == nullptr || v.offset > maxOffset) {
                slot = &v;
                maxOffset = v.offset;
            }
        }
        if (slot != nullptr) {
            slot->kind = kind;
            slot->customSampleId = customSampleId;
            slot->offset = renderNow;
            slot->gain = gain;
            slot->active = true;
        }
    }
}

void HitsoundSynth::triggerEvent(const Event& ev, double gain, std::size_t frameOffset,
                                 std::span<double> buffer, int channels) {
    if (m_useCustomSamples && ev.customFileSampleId >= 0) {
        if (static_cast<std::size_t>(ev.customFileSampleId) < m_preparedCustomSamples.size()) {
            startVoice(-1, ev.customFileSampleId, gain, frameOffset, buffer, channels);
        }
        return;
    }
    if (ev.mask == 0u) {
        return;
    }
    for (int bit = 0; bit < 4; ++bit) {
        if ((ev.mask & static_cast<std::uint8_t>(1u << bit)) == 0u) {
            continue;
        }
        const int sid = ev.sampleIds[static_cast<std::size_t>(bit)];
        if (m_useCustomSamples && sid >= 0 &&
            static_cast<std::size_t>(sid) < m_preparedCustomSamples.size()) {
            // Respect beatmap custom samples including intentional 0-frame silent `.wav` overrides.
            startVoice(-1, sid, gain, frameOffset, buffer, channels);
        } else {
            startVoice(bit, -1, gain, frameOffset, buffer, channels);
        }
    }
}

void HitsoundSynth::process(std::span<double> buffer, int channels, double startTimeSeconds,
                            double masterGain) {
    if (channels <= 0 || buffer.empty() || masterGain <= 1e-4) {
        return;
    }
    const std::size_t frames = buffer.size() / static_cast<std::size_t>(channels);
    if (frames == 0) {
        return;
    }

    // 1. Continue rendering any already-ringing voices across this block.
    for (Voice& v : m_voices) {
        if (!v.active) {
            continue;
        }
        const std::vector<double>* wavPtr = nullptr;
        if (v.customSampleId >= 0) {
            if (static_cast<std::size_t>(v.customSampleId) < m_preparedCustomSamples.size()) {
                wavPtr = &m_preparedCustomSamples[static_cast<std::size_t>(v.customSampleId)];
            }
        } else if (v.kind >= 0 && v.kind < 4) {
            wavPtr = &m_samples[static_cast<std::size_t>(v.kind)];
        }
        if (wavPtr == nullptr || wavPtr->empty()) {
            v.active = false;
            continue;
        }
        const auto& wav = *wavPtr;
        const std::size_t rem = wav.size() > v.offset ? (wav.size() - v.offset) : 0;
        const std::size_t n = std::min(frames, rem);
        for (std::size_t i = 0; i < n; ++i) {
            const double sample = wav[v.offset + i] * v.gain;
            const std::size_t base = i * static_cast<std::size_t>(channels);
            for (int c = 0; c < channels; ++c) {
                buffer[base + static_cast<std::size_t>(c)] += sample;
            }
        }
        v.offset += n;
        if (v.offset >= wav.size()) {
            v.active = false;
        }
    }

    // 2. Trigger any beatmap hits falling inside [startTimeSeconds, endTimeSeconds).
    if (m_events.empty()) {
        return;
    }
    const double endTimeSeconds =
        startTimeSeconds + static_cast<double>(frames) / static_cast<double>(m_sampleRate);
    // Skip stale events earlier than startTimeSeconds (e.g. if toggled on mid-track).
    while (m_cursor < m_events.size() && m_events[m_cursor].timeSeconds < startTimeSeconds - 0.005) {
        ++m_cursor;
    }
    const double clampedMaster = std::clamp(masterGain, 0.0, 1.0);
    while (m_cursor < m_events.size() && m_events[m_cursor].timeSeconds < endTimeSeconds) {
        const Event& ev = m_events[m_cursor++];
        const double deltaSec = std::max(0.0, ev.timeSeconds - startTimeSeconds);
        const auto frameOffset = std::min<std::size_t>(
            frames - 1, static_cast<std::size_t>(std::llround(deltaSec * static_cast<double>(m_sampleRate))));
        triggerEvent(ev, clampedMaster * static_cast<double>(ev.volume), frameOffset, buffer, channels);
    }
}

HitsoundSynth::SampleBuffer decodeHitsoundSample(const std::filesystem::path& path) {
    HitsoundSynth::SampleBuffer out{};
    auto dec = Decoder::open(path);
    if (!dec) {
        return out;
    }
    const SourceFormat fmt = (*dec)->format();
    if (fmt.sampleRate <= 0 || fmt.channels <= 0) {
        return out;
    }
    out.sampleRate = fmt.sampleRate;
    const std::size_t maxFrames = std::max<std::size_t>(
        1, static_cast<std::size_t>(std::llround(fmt.sampleRate * kMaxCustomSampleSeconds)));
    std::vector<double> chunk(kDecodeChunkFrames * static_cast<std::size_t>(fmt.channels), 0.0);
    out.mono.reserve(std::min<std::size_t>(maxFrames, static_cast<std::size_t>(fmt.sampleRate)));

    const double invCh = 1.0 / static_cast<double>(fmt.channels);
    while (out.mono.size() < maxFrames) {
        const std::size_t wantFrames = std::min(kDecodeChunkFrames, maxFrames - out.mono.size());
        auto readRes = (*dec)->read(
            std::span<double>(chunk.data(), wantFrames * static_cast<std::size_t>(fmt.channels)));
        if (!readRes || *readRes == 0) {
            break;
        }
        const std::size_t got = *readRes;
        for (std::size_t f = 0; f < got; ++f) {
            double sum = 0.0;
            const std::size_t base = f * static_cast<std::size_t>(fmt.channels);
            for (int c = 0; c < fmt.channels; ++c) {
                sum += chunk[base + static_cast<std::size_t>(c)];
            }
            const double monoSample = sum * invCh;
            out.mono.push_back(std::isfinite(monoSample) ? std::clamp(monoSample, -1.5, 1.5) : 0.0);
        }
    }
    return out;
}

} // namespace opus::audio
