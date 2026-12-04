// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/TimeStretcher.h"

#include <rubberband/RubberBandStretcher.h>
#include <signalsmith-stretch/signalsmith-stretch.h>

#include <algorithm>
#include <cmath>
#include <memory>

namespace opus::audio {

namespace {

constexpr std::size_t kRubberBandBlock = 1024;
constexpr std::size_t kRubberBandOutChunk = 4096;
constexpr std::size_t kSignalsmithInBlock = 512;

} // namespace

struct TimeStretcher::State {
    std::unique_ptr<RubberBand::RubberBandStretcher> rubberBand;
    std::unique_ptr<signalsmith::stretch::SignalsmithStretch<float>> signalsmith;
    std::vector<std::vector<float>> inPlanes;
    std::vector<std::vector<float>> outPlanes;
    std::vector<const float*> inPtrs;
    std::vector<float*> outPtrs;
};

TimeStretcher::TimeStretcher(int sampleRate, int channels, StretchAlgorithm algorithm, double speed,
                             double pitchSemitones)
    : m_state(std::make_unique<State>())
    , m_sampleRate(std::max(1, sampleRate))
    , m_channels(std::max(1, channels))
    , m_algorithm(algorithm)
    , m_speed(std::clamp(speed, kMinSpeed, kMaxSpeed))
    , m_pitchSemitones(std::clamp(pitchSemitones, kMinPitchSemitones, kMaxPitchSemitones)) {
    const auto ch = static_cast<std::size_t>(m_channels);
    m_state->inPtrs.resize(ch);
    m_state->outPtrs.resize(ch);

    if (m_algorithm == StretchAlgorithm::RubberBandR3) {
        using RB = RubberBand::RubberBandStretcher;
        m_state->rubberBand = std::make_unique<RB>(static_cast<std::size_t>(m_sampleRate), ch,
                                                   RB::OptionProcessRealTime | RB::OptionEngineFiner |
                                                       RB::OptionChannelsTogether,
                                                   1.0 / m_speed, std::pow(2.0, m_pitchSemitones / 12.0));
        m_state->rubberBand->setMaxProcessSize(kRubberBandBlock);
        m_state->inPlanes.assign(ch, std::vector<float>(kRubberBandBlock, 0.0f));
        m_state->outPlanes.assign(ch, std::vector<float>(kRubberBandOutChunk, 0.0f));
        for (std::size_t c = 0; c < ch; ++c) {
            m_state->inPtrs[c] = m_state->inPlanes[c].data();
            m_state->outPtrs[c] = m_state->outPlanes[c].data();
        }
    } else {
        m_state->signalsmith = std::make_unique<signalsmith::stretch::SignalsmithStretch<float>>();
        m_state->signalsmith->presetDefault(m_channels, static_cast<float>(m_sampleRate));
        m_state->signalsmith->setTransposeSemitones(static_cast<float>(m_pitchSemitones));
        const std::size_t maxOut =
            static_cast<std::size_t>(std::ceil(static_cast<double>(kSignalsmithInBlock) / kMinSpeed)) + 8;
        m_state->inPlanes.assign(ch, std::vector<float>(kSignalsmithInBlock, 0.0f));
        m_state->outPlanes.assign(ch, std::vector<float>(maxOut, 0.0f));
    }

    clear();
}

TimeStretcher::~TimeStretcher() = default;

void TimeStretcher::setSpeed(double speed) {
    m_speed = std::clamp(speed, kMinSpeed, kMaxSpeed);
    if (m_state->rubberBand) {
        m_state->rubberBand->setTimeRatio(1.0 / m_speed);
    }
}

void TimeStretcher::setPitchSemitones(double semitones) {
    m_pitchSemitones = std::clamp(semitones, kMinPitchSemitones, kMaxPitchSemitones);
    if (m_state->rubberBand) {
        m_state->rubberBand->setPitchScale(std::pow(2.0, m_pitchSemitones / 12.0));
    } else if (m_state->signalsmith) {
        m_state->signalsmith->setTransposeSemitones(static_cast<float>(m_pitchSemitones));
    }
}

void TimeStretcher::clear() {
    m_owedOut = 0.0;
    m_expectedOut = 0.0;
    m_emittedOut = 0;

    if (m_state->rubberBand) {
        auto& rb = *m_state->rubberBand;
        rb.reset();
        rb.setTimeRatio(1.0 / m_speed);
        rb.setPitchScale(std::pow(2.0, m_pitchSemitones / 12.0));
        m_pendingDrop = rb.getStartDelay();

        for (auto& plane : m_state->inPlanes) {
            std::fill(plane.begin(), plane.end(), 0.0f);
        }
        std::size_t pad = rb.getPreferredStartPad();
        while (pad > 0) {
            const std::size_t n = std::min(pad, kRubberBandBlock);
            rb.process(m_state->inPtrs.data(), n, false);
            drainRubberBand(nullptr);
            pad -= n;
        }
    } else if (m_state->signalsmith) {
        auto& ss = *m_state->signalsmith;
        ss.reset();
        ss.setTransposeSemitones(static_cast<float>(m_pitchSemitones));
        m_pendingDrop =
            static_cast<std::size_t>(std::llround(static_cast<double>(ss.inputLatency()) / m_speed)) +
            static_cast<std::size_t>(ss.outputLatency());
    }
}

void TimeStretcher::process(std::span<const double> in, std::vector<double>& out) {
    if (in.empty()) {
        return;
    }
    if (m_algorithm == StretchAlgorithm::RubberBandR3) {
        processRubberBand(in, out);
    } else {
        processSignalsmith(in, out);
    }
}

void TimeStretcher::drainRubberBand(std::vector<double>* out, std::size_t maxEmit) {
    auto& rb = *m_state->rubberBand;
    const auto ch = static_cast<std::size_t>(m_channels);
    std::size_t emittedThisCall = 0;

    while (true) {
        const int available = rb.available();
        if (available <= 0) {
            return;
        }
        const std::size_t want =
            std::min<std::size_t>(static_cast<std::size_t>(available), kRubberBandOutChunk);
        const std::size_t got = rb.retrieve(m_state->outPtrs.data(), want);
        if (got == 0) {
            return;
        }
        std::size_t start = 0;
        if (m_pendingDrop > 0) {
            const std::size_t drop = std::min(m_pendingDrop, got);
            m_pendingDrop -= drop;
            start = drop;
        }
        if (out == nullptr || start >= got) {
            continue;
        }
        std::size_t keep = got - start;
        if (emittedThisCall + keep > maxEmit) {
            keep = maxEmit - emittedThisCall;
        }
        if (keep == 0) {
            return;
        }
        const std::size_t base = out->size();
        out->resize(base + keep * ch);
        for (std::size_t i = 0; i < keep; ++i) {
            for (std::size_t c = 0; c < ch; ++c) {
                (*out)[base + i * ch + c] = static_cast<double>(m_state->outPlanes[c][start + i]);
            }
        }
        emittedThisCall += keep;
        m_emittedOut += static_cast<std::int64_t>(keep);
        if (emittedThisCall >= maxEmit) {
            return;
        }
    }
}

void TimeStretcher::processRubberBand(std::span<const double> in, std::vector<double>& out) {
    auto& rb = *m_state->rubberBand;
    const auto ch = static_cast<std::size_t>(m_channels);
    const std::size_t totalFrames = in.size() / ch;
    std::size_t pos = 0;

    while (pos < totalFrames) {
        const std::size_t n = std::min(kRubberBandBlock, totalFrames - pos);
        for (std::size_t i = 0; i < n; ++i) {
            for (std::size_t c = 0; c < ch; ++c) {
                m_state->inPlanes[c][i] = static_cast<float>(in[(pos + i) * ch + c]);
            }
        }
        pos += n;
        m_expectedOut += static_cast<double>(n) / m_speed;
        rb.process(m_state->inPtrs.data(), n, false);
        drainRubberBand(&out);
    }
}

void TimeStretcher::processSignalsmith(std::span<const double> in, std::vector<double>& out) {
    auto& ss = *m_state->signalsmith;
    const auto ch = static_cast<std::size_t>(m_channels);
    const std::size_t totalFrames = in.size() / ch;
    std::size_t pos = 0;

    while (pos < totalFrames) {
        const std::size_t n = std::min(kSignalsmithInBlock, totalFrames - pos);
        for (std::size_t i = 0; i < n; ++i) {
            for (std::size_t c = 0; c < ch; ++c) {
                m_state->inPlanes[c][i] = static_cast<float>(in[(pos + i) * ch + c]);
            }
        }
        pos += n;

        const double idealOut = static_cast<double>(n) / m_speed;
        m_expectedOut += idealOut;
        m_owedOut += idealOut;
        const auto subOut = static_cast<std::size_t>(std::max(1.0, std::floor(m_owedOut)));
        m_owedOut -= static_cast<double>(subOut);

        if (subOut > m_state->outPlanes[0].size()) {
            for (auto& plane : m_state->outPlanes) {
                plane.resize(subOut);
            }
        }
        ss.process(m_state->inPlanes, static_cast<int>(n), m_state->outPlanes, static_cast<int>(subOut));

        std::size_t start = 0;
        if (m_pendingDrop > 0) {
            const std::size_t drop = std::min(m_pendingDrop, subOut);
            m_pendingDrop -= drop;
            start = drop;
        }
        if (start < subOut) {
            const std::size_t keep = subOut - start;
            const std::size_t base = out.size();
            out.resize(base + keep * ch);
            for (std::size_t i = 0; i < keep; ++i) {
                for (std::size_t c = 0; c < ch; ++c) {
                    out[base + i * ch + c] = static_cast<double>(m_state->outPlanes[c][start + i]);
                }
            }
            m_emittedOut += static_cast<std::int64_t>(keep);
        }
    }
}

void TimeStretcher::flush(std::vector<double>& out) {
    const auto targetOut = static_cast<std::int64_t>(std::ceil(m_expectedOut));
    if (m_emittedOut >= targetOut) {
        return;
    }
    const auto ch = static_cast<std::size_t>(m_channels);
    const std::size_t maxSilenceIn = static_cast<std::size_t>(m_sampleRate); // safety cap (1 s of silence)
    std::size_t fed = 0;

    for (auto& plane : m_state->inPlanes) {
        std::fill(plane.begin(), plane.end(), 0.0f);
    }

    if (m_algorithm == StretchAlgorithm::RubberBandR3) {
        auto& rb = *m_state->rubberBand;
        while (m_emittedOut < targetOut && fed < maxSilenceIn) {
            const std::size_t remaining = static_cast<std::size_t>(targetOut - m_emittedOut);
            rb.process(m_state->inPtrs.data(), kRubberBandBlock, false);
            fed += kRubberBandBlock;
            drainRubberBand(&out, remaining);
        }
    } else {
        auto& ss = *m_state->signalsmith;
        while (m_emittedOut < targetOut && fed < maxSilenceIn) {
            const std::size_t remaining = static_cast<std::size_t>(targetOut - m_emittedOut);
            const auto subOut = static_cast<std::size_t>(
                std::max(1.0, std::round(static_cast<double>(kSignalsmithInBlock) / m_speed)));
            if (subOut > m_state->outPlanes[0].size()) {
                for (auto& plane : m_state->outPlanes) {
                    plane.resize(subOut);
                }
            }
            ss.process(m_state->inPlanes, static_cast<int>(kSignalsmithInBlock), m_state->outPlanes,
                       static_cast<int>(subOut));
            fed += kSignalsmithInBlock;

            std::size_t start = 0;
            if (m_pendingDrop > 0) {
                const std::size_t drop = std::min(m_pendingDrop, subOut);
                m_pendingDrop -= drop;
                start = drop;
            }
            if (start < subOut) {
                const std::size_t keep = std::min(subOut - start, remaining);
                const std::size_t base = out.size();
                out.resize(base + keep * ch);
                for (std::size_t i = 0; i < keep; ++i) {
                    for (std::size_t c = 0; c < ch; ++c) {
                        out[base + i * ch + c] = static_cast<double>(m_state->outPlanes[c][start + i]);
                    }
                }
                m_emittedOut += static_cast<std::int64_t>(keep);
            }
        }
    }
}

double TimeStretcher::delayFrames() const {
    return std::max(0.0, m_expectedOut - static_cast<double>(m_emittedOut));
}

} // namespace opus::audio
