// SPDX-License-Identifier: GPL-3.0-or-later
// opus-stretch: technical spike B. Renders one excerpt through every speed-change method the
// player could use, measures CPU and latency the way the real-time pipeline would run them
// (512-frame blocks), and writes float WAVs for listening.
//   opus-stretch <file> <out-dir> [--start S] [--seconds N] [--rates 0.75,1.25,1.5] [--tag name] [--limit]
// --limit also runs every output through the player's Limiter and writes *_limited.wav.
// Outputs are derived from the user's music: keep them out of the repository.
#include "opus/audio/Decoder.h"
#include "opus/audio/Limiter.h"

#ifdef _WIN32
#include <windows.h>
#endif

#include <rubberband/RubberBandStretcher.h>
#include <signalsmith-stretch/signalsmith-stretch.h>
#include <soxr.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

namespace {

constexpr std::size_t kBlock = 512; // what the processing thread would hand over at a time

struct Audio {
    int rate = 0;
    int channels = 0;
    std::vector<float> samples; // interleaved
    [[nodiscard]] std::size_t frames() const { return samples.size() / static_cast<std::size_t>(channels); }
};

struct Rendered {
    Audio audio;
    double cpuSeconds = 0.0;
    double latencyMs = 0.0; ///< Delay from input to output the method reports.
};

double threadCpuSeconds() {
#ifdef _WIN32
    FILETIME created, exited, kernel, user;
    GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user);
    auto toSeconds = [](const FILETIME& t) {
        return static_cast<double>((static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime) *
               1e-7;
    };
    return toSeconds(kernel) + toSeconds(user);
#else
    return 0.0;
#endif
}

Audio load(const std::filesystem::path& path, double startSeconds, double seconds) {
    auto decoder = opus::audio::Decoder::open(path);
    if (!decoder) {
        std::fprintf(stderr, "cannot open: %s\n", decoder.error().message.c_str());
        std::exit(1);
    }
    const auto& f = (*decoder)->format();
    std::printf("source: %s, %d Hz, %d ch, %lld kbit/s\n", f.codec.c_str(), f.sampleRate, f.channels,
                static_cast<long long>(f.bitRate / 1000));
    Audio audio{f.sampleRate, f.channels, {}};
    if (!(*decoder)->seek(std::llround(startSeconds * f.sampleRate))) {
        std::fprintf(stderr, "seek failed\n");
        std::exit(1);
    }
    const auto wanted =
        static_cast<std::size_t>(seconds * f.sampleRate) * static_cast<std::size_t>(f.channels);
    std::vector<double> buffer(4096 * static_cast<std::size_t>(f.channels));
    while (audio.samples.size() < wanted) {
        auto n = (*decoder)->read(buffer);
        if (!n || *n == 0) {
            break;
        }
        const std::size_t count =
            std::min(*n * static_cast<std::size_t>(f.channels), wanted - audio.samples.size());
        for (std::size_t i = 0; i < count; ++i) {
            audio.samples.push_back(static_cast<float>(buffer[i]));
        }
    }
    return audio;
}

void writeWav(const std::filesystem::path& path, const Audio& audio) {
    std::ofstream out(path, std::ios::binary);
    auto put = [&out](auto value) {
        out.write(reinterpret_cast<const char*>(&value), sizeof(value));
    };
    const auto dataBytes = static_cast<std::uint32_t>(audio.samples.size() * sizeof(float));
    out.write("RIFF", 4);
    put(static_cast<std::uint32_t>(36 + dataBytes));
    out.write("WAVEfmt ", 8);
    put(std::uint32_t{16});
    put(std::uint16_t{3}); // IEEE float
    put(static_cast<std::uint16_t>(audio.channels));
    put(static_cast<std::uint32_t>(audio.rate));
    put(static_cast<std::uint32_t>(audio.rate * audio.channels * 4));
    put(static_cast<std::uint16_t>(audio.channels * 4));
    put(std::uint16_t{32});
    out.write("data", 4);
    put(dataBytes);
    out.write(reinterpret_cast<const char*>(audio.samples.data()), static_cast<std::streamsize>(dataBytes));
}

// ---- Nightcore: speed and pitch together, i.e. resampling ------------------------------------

/// `variable`: soxr's variable-rate mode, which a speed slider needs (the ratio can glide while
/// playing). Otherwise a fixed-ratio very-high-quality resampler, as the quality reference.
Rendered nightcore(const Audio& in, double speed, bool variable) {
    Rendered r;
    r.audio = {in.rate, in.channels, {}};
    const auto channels = static_cast<unsigned>(in.channels);
    soxr_error_t error = nullptr;
    const soxr_io_spec_t io = soxr_io_spec(SOXR_FLOAT32_I, SOXR_FLOAT32_I);
    const soxr_quality_spec_t quality =
        variable ? soxr_quality_spec(SOXR_HQ, SOXR_VR) : soxr_quality_spec(SOXR_VHQ, 0);
    // Input runs `speed` times faster than output: treat it as recorded at rate × speed.
    const double inRate = variable ? 4.0 : in.rate * speed; // VR: the maximum io ratio, then set_io_ratio
    const double outRate = variable ? 1.0 : in.rate;
    soxr_t soxr = soxr_create(inRate, outRate, channels, &error, &io, &quality, nullptr);
    if (error != nullptr) {
        std::fprintf(stderr, "soxr: %s\n", error);
        std::exit(1);
    }
    if (variable) {
        soxr_set_io_ratio(soxr, speed, 0);
    }
    std::vector<float> out(static_cast<std::size_t>(kBlock * 5) * channels);
    const double cpuStart = threadCpuSeconds();
    std::size_t pos = 0;
    const std::size_t total = in.frames();
    while (true) {
        const std::size_t n = std::min(kBlock, total - pos);
        std::size_t used = 0;
        std::size_t made = 0;
        // A null input on the last call flushes the filter tail.
        const float* src = n > 0 ? in.samples.data() + pos * channels : nullptr;
        soxr_process(soxr, src, n, &used, out.data(), out.size() / channels, &made);
        r.audio.samples.insert(r.audio.samples.end(), out.begin(),
                               out.begin() + static_cast<std::ptrdiff_t>(made * channels));
        if (pos == 0) {
            r.latencyMs = soxr_delay(soxr) / in.rate * 1000.0; // while streaming, not after the flush
        }
        pos += used;
        if (n == 0 && made == 0) {
            break;
        }
    }
    r.cpuSeconds = threadCpuSeconds() - cpuStart;
    soxr_delete(soxr);
    return r;
}

// ---- Rubber Band: tempo without pitch ---------------------------------------------------------

Rendered rubberBand(const Audio& in, double speed, RubberBand::RubberBandStretcher::Options engine) {
    using RubberBand::RubberBandStretcher;
    Rendered r;
    r.audio = {in.rate, in.channels, {}};
    const auto channels = static_cast<std::size_t>(in.channels);
    RubberBandStretcher rb(static_cast<std::size_t>(in.rate), channels,
                           RubberBandStretcher::OptionProcessRealTime | engine, 1.0 / speed, 1.0);
    rb.setMaxProcessSize(kBlock);

    std::vector<std::vector<float>> inPlanes(channels, std::vector<float>(kBlock));
    std::vector<std::vector<float>> outPlanes(channels, std::vector<float>(kBlock * 8));
    std::vector<const float*> inPtrs(channels);
    std::vector<float*> outPtrs(channels);
    for (std::size_t c = 0; c < channels; ++c) {
        inPtrs[c] = inPlanes[c].data();
        outPtrs[c] = outPlanes[c].data();
    }
    auto drain = [&] {
        while (true) {
            const int available = rb.available();
            if (available <= 0) {
                return available;
            }
            const std::size_t got = rb.retrieve(outPtrs.data(), std::min<std::size_t>(available, kBlock * 8));
            for (std::size_t i = 0; i < got; ++i) {
                for (std::size_t c = 0; c < channels; ++c) {
                    r.audio.samples.push_back(outPlanes[c][i]);
                }
            }
        }
    };

    const double cpuStart = threadCpuSeconds();
    // Real-time use: pad the start with silence and drop the start delay, so output lines up.
    std::size_t pad = rb.getPreferredStartPad();
    for (auto& plane : inPlanes) {
        std::fill(plane.begin(), plane.end(), 0.0f);
    }
    while (pad > 0) {
        const std::size_t n = std::min(pad, kBlock);
        rb.process(inPtrs.data(), n, false);
        pad -= n;
    }
    std::size_t pos = 0;
    const std::size_t total = in.frames();
    while (pos < total) {
        const std::size_t n = std::min(kBlock, total - pos);
        for (std::size_t i = 0; i < n; ++i) {
            for (std::size_t c = 0; c < channels; ++c) {
                inPlanes[c][i] = in.samples[(pos + i) * channels + c];
            }
        }
        pos += n;
        rb.process(inPtrs.data(), n, pos == total);
        drain();
    }
    while (drain() >= 0) {
    }
    r.cpuSeconds = threadCpuSeconds() - cpuStart;
    const std::size_t delay = rb.getStartDelay() * channels;
    r.audio.samples.erase(r.audio.samples.begin(),
                          r.audio.samples.begin() +
                              static_cast<std::ptrdiff_t>(std::min(delay, r.audio.samples.size())));
    r.latencyMs = static_cast<double>(rb.getStartDelay()) / in.rate * 1000.0;
    return r;
}

// ---- Signalsmith Stretch: tempo without pitch, lighter ----------------------------------------

Rendered signalsmith(const Audio& in, double speed, bool cheaper) {
    Rendered r;
    r.audio = {in.rate, in.channels, {}};
    const auto channels = static_cast<std::size_t>(in.channels);
    signalsmith::stretch::SignalsmithStretch<float> stretch;
    if (cheaper) {
        stretch.presetCheaper(in.channels, static_cast<float>(in.rate));
    } else {
        stretch.presetDefault(in.channels, static_cast<float>(in.rate));
    }
    const std::size_t maxIn = static_cast<std::size_t>(std::ceil(kBlock * speed)) + 1;
    std::vector<std::vector<float>> inPlanes(channels, std::vector<float>(maxIn));
    std::vector<std::vector<float>> outPlanes(channels, std::vector<float>(kBlock));

    const double cpuStart = threadCpuSeconds();
    // Output-driven, like the real-time pipeline: each 512-frame output block consumes
    // 512 × speed input frames (the fractional part carries over).
    std::size_t pos = 0;
    double owed = 0.0;
    const std::size_t total = in.frames();
    while (pos < total) {
        owed += kBlock * speed;
        const auto n = std::min(static_cast<std::size_t>(owed), total - pos);
        owed -= static_cast<double>(n);
        for (std::size_t i = 0; i < n; ++i) {
            for (std::size_t c = 0; c < channels; ++c) {
                inPlanes[c][i] = in.samples[(pos + i) * channels + c];
            }
        }
        pos += n;
        stretch.process(inPlanes, static_cast<int>(n), outPlanes, static_cast<int>(kBlock));
        for (std::size_t i = 0; i < kBlock; ++i) {
            for (std::size_t c = 0; c < channels; ++c) {
                r.audio.samples.push_back(outPlanes[c][i]);
            }
        }
    }
    r.cpuSeconds = threadCpuSeconds() - cpuStart;
    const int latency = stretch.inputLatency() + stretch.outputLatency();
    const std::size_t drop = static_cast<std::size_t>(latency) * channels;
    r.audio.samples.erase(r.audio.samples.begin(),
                          r.audio.samples.begin() +
                              static_cast<std::ptrdiff_t>(std::min(drop, r.audio.samples.size())));
    r.latencyMs = (stretch.inputLatency() / speed + stretch.outputLatency()) / in.rate * 1000.0;
    return r;
}

float peak(const Audio& audio) {
    float p = 0.0f;
    for (const float s : audio.samples) {
        p = std::max(p, std::abs(s));
    }
    return p;
}

struct LimitReport {
    double cpuPercent = 0.0;
    double maxReductionDb = 0.0;
    std::uint64_t clamped = 0;
};

/// Runs the player's limiter over `audio` in place (the delay removed, so files still line up).
LimitReport limit(Audio& audio) {
    opus::audio::Limiter limiter(audio.rate, audio.channels);
    std::vector<double> buffer(audio.samples.begin(), audio.samples.end());
    const double cpuStart = threadCpuSeconds();
    const std::size_t block = kBlock * static_cast<std::size_t>(audio.channels);
    for (std::size_t pos = 0; pos < buffer.size(); pos += block) {
        limiter.process(std::span<double>(buffer.data() + pos, std::min(block, buffer.size() - pos)));
    }
    LimitReport report;
    report.cpuPercent =
        (threadCpuSeconds() - cpuStart) / (static_cast<double>(audio.frames()) / audio.rate) * 100.0;
    report.clamped = limiter.clampedSamples();
    const auto delay =
        static_cast<std::size_t>(limiter.latencyFrames()) * static_cast<std::size_t>(audio.channels);
    double minGain = 1.0;
    for (std::size_t s = delay; s < buffer.size(); ++s) {
        const double x = audio.samples[s - delay];
        if (std::abs(x) > 0.05) {
            minGain = std::min(minGain, buffer[s] / x);
        }
    }
    report.maxReductionDb = -20.0 * std::log10(minGain);
    const auto first = buffer.begin() + static_cast<std::ptrdiff_t>(std::min(delay, buffer.size()));
    audio.samples.resize(static_cast<std::size_t>(buffer.end() - first));
    std::transform(first, buffer.end(), audio.samples.begin(),
                   [](double v) { return static_cast<float>(v); });
    return report;
}

int run(const std::filesystem::path& file, const std::filesystem::path& outDir, double start, double seconds,
        const std::vector<double>& rates, const std::string& tag, bool withLimiter) {
    const Audio in = load(file, start, seconds);
    std::printf("excerpt: %.1f s from %.1f s, %zu frames\n\n", seconds, start, in.frames());
    std::filesystem::create_directories(outDir);
    writeWav(outDir / (tag + "_1.00x_original.wav"), in);

    using RB = RubberBand::RubberBandStretcher;
    struct Method {
        const char* name;
        std::function<Rendered(double)> render;
    };
    const std::vector<Method> methods{
        {"nightcore-soxr-vhq", [&](double s) { return nightcore(in, s, false); }},
        {"nightcore-soxr-vr", [&](double s) { return nightcore(in, s, true); }},
        {"rubberband-r3", [&](double s) { return rubberBand(in, s, RB::OptionEngineFiner); }},
        {"rubberband-r3-short",
         [&](double s) { return rubberBand(in, s, RB::OptionEngineFiner | RB::OptionWindowShort); }},
        {"rubberband-r2", [&](double s) { return rubberBand(in, s, RB::OptionEngineFaster); }},
        {"signalsmith-default", [&](double s) { return signalsmith(in, s, false); }},
        {"signalsmith-cheaper", [&](double s) { return signalsmith(in, s, true); }},
    };

    std::printf("source peak %.3f\n\n", peak(in));
    std::printf("%-22s %6s %12s %12s %9s %7s %8s\n", "method", "speed", "cpu/core %", "x realtime", "latency",
                "peak", "length");
    for (const double speed : rates) {
        for (const Method& m : methods) {
            const Rendered r = m.render(speed);
            const double audioSeconds = static_cast<double>(r.audio.frames()) / in.rate;
            const double load = r.cpuSeconds / audioSeconds * 100.0;
            std::printf("%-22s %5.2fx %11.2f%% %11.0fx %7.1fms %7.3f %7.2fs\n", m.name, speed, load,
                        audioSeconds / std::max(r.cpuSeconds, 1e-9), r.latencyMs, peak(r.audio),
                        audioSeconds);
            char name[64];
            std::snprintf(name, sizeof(name), "_%.2fx_%s.wav", speed, m.name);
            writeWav(outDir / (tag + name), r.audio);
            if (withLimiter) {
                Audio limited = r.audio;
                const LimitReport l = limit(limited);
                std::printf(
                    "%-22s %6s %11.2f%%   limited: peak %.3f, deepest reduction %.1f dB, clamped %llu\n",
                    "  + limiter", "", l.cpuPercent, peak(limited), l.maxReductionDb,
                    static_cast<unsigned long long>(l.clamped));
                std::snprintf(name, sizeof(name), "_%.2fx_%s_limited.wav", speed, m.name);
                writeWav(outDir / (tag + name), limited);
            }
        }
        std::printf("\n");
    }
    std::printf("wrote WAVs to %s\n", reinterpret_cast<const char*>(outDir.u8string().c_str()));
    return 0;
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    if (argc < 3) {
        std::fprintf(stderr, "usage: opus-stretch <file> <out-dir> [--start S] [--seconds N] [--rates a,b,c] "
                             "[--tag t] [--limit]\n");
        return 2;
    }
    double start = 30.0;
    double seconds = 20.0;
    std::vector<double> rates{0.75, 1.25, 1.5};
    std::string tag = "excerpt";
    bool withLimiter = false;
    for (int i = 3; i < argc; ++i) {
        const std::wstring arg = argv[i];
        if (arg == L"--limit") {
            withLimiter = true;
        } else if (arg == L"--start" && i + 1 < argc) {
            start = std::wcstod(argv[++i], nullptr);
        } else if (arg == L"--seconds" && i + 1 < argc) {
            seconds = std::wcstod(argv[++i], nullptr);
        } else if (arg == L"--rates" && i + 1 < argc) {
            rates.clear();
            for (wchar_t* p = argv[++i]; *p != L'\0';) {
                wchar_t* end = nullptr;
                rates.push_back(std::wcstod(p, &end));
                p = *end == L',' ? end + 1 : end;
                if (end == p && *p != L'\0') {
                    break;
                }
            }
        } else if (arg == L"--tag" && i + 1 < argc) {
            const std::filesystem::path t(argv[++i]);
            tag = reinterpret_cast<const char*>(t.u8string().c_str());
        }
    }
    return run(std::filesystem::path(argv[1]), std::filesystem::path(argv[2]), start, seconds, rates, tag,
               withLimiter);
}
#else
int main() {
    std::fprintf(stderr, "opus-stretch: Windows only for now\n");
    return 2;
}
#endif
