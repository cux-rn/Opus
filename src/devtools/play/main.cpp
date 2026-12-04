// SPDX-License-Identifier: GPL-3.0-or-later
// opus-play: plays one file through the audio engine and reports the clock. Technical spike A.
//   opus-play <file> [--silent] [--exclusive] [--seconds N] [--volume 0..1] [--seek S] [--pause]
//             [--speed X]
// --silent keeps the whole pipeline running but sends exact zeros to the device.
// --exclusive opens the device in WASAPI exclusive mode in the source's own sample format.
// --seek S jumps to S seconds one second in; --pause pauses at two seconds for half a second.
#include "opus/audio/Player.h"

#ifdef _WIN32
#include <windows.h>
#endif

#include <chrono>
#include <cstdio>
#include <cwchar>
#include <filesystem>
#include <string>
#include <thread>

namespace {

using opus::audio::DeviceSampleType;

const char* sampleTypeName(DeviceSampleType type) {
    switch (type) {
    case DeviceSampleType::Float32:
        return "32-bit float";
    case DeviceSampleType::Int16:
        return "16-bit integer";
    case DeviceSampleType::Int24In32:
        return "24-bit integer in 32";
    case DeviceSampleType::Int32:
        return "32-bit integer";
    }
    return "?";
}

/// True when the samples reach the device unchanged: exclusive, integer format at least as wide
/// as the source, and unity gain. (Float32 carries 16/24-bit sources exactly too.)
bool bitPerfect(const opus::audio::Player& player, double volume, bool silent) {
    if (player.shareMode() != opus::audio::ShareMode::Exclusive || volume != 1.0 || silent) {
        return false;
    }
    const auto& f = player.format();
    if (!f.lossless || f.floatingPoint) {
        return player.deviceSampleType() == DeviceSampleType::Float32 && f.floatingPoint;
    }
    switch (player.deviceSampleType()) {
    case DeviceSampleType::Int16:
        return f.bitsPerSample <= 16;
    case DeviceSampleType::Int24In32:
    case DeviceSampleType::Int32:
    case DeviceSampleType::Float32:
        return f.bitsPerSample <= 24; // 32-bit integer sources lose 8 bits in the float32 ring for now
    }
    return false;
}

struct Args {
    std::filesystem::path file;
    bool silent = false;
    bool exclusive = false;
    double maxSeconds = 0.0;
    double volume = 0.3;
    double seekTo = -1.0; ///< Seek here 1 s into playback.
    double speed = 1.0;   ///< Nightcore-style speed (pitch follows).
    bool pause = false;   ///< Pause 2 s into playback, resume half a second later.
};

void printPosition(const opus::audio::Player& player, double wall, const char* note) {
    std::printf("  wall %6.2f s   track %d   position %7.3f s   underruns %llu%s\n", wall,
                player.currentTrack(), player.positionSeconds(),
                static_cast<unsigned long long>(player.underruns()), note);
}

int run(const Args& args) {
    const bool silent = args.silent;
    const bool exclusive = args.exclusive;
    const double volume = args.volume;
    const std::filesystem::path& file = args.file;
    opus::audio::PlayerOptions options;
    options.mode = exclusive ? opus::audio::ShareMode::Exclusive : opus::audio::ShareMode::Shared;
    opus::audio::Player player(opus::audio::AudioOutput::createDefault(), options);
    if (auto opened = player.open(file); !opened) {
        std::fprintf(stderr, "open failed: %s\n", opened.error().message.c_str());
        return 1;
    }
    const auto& f = player.format();
    std::printf("file: %s\nsource: %s, %d Hz, %d ch, %d bit%s, %.1f s\n",
                reinterpret_cast<const char*>(file.filename().u8string().c_str()), f.codec.c_str(),
                f.sampleRate, f.channels, f.bitsPerSample, f.lossless ? ", lossless" : "",
                player.durationSeconds());
    std::printf("device: %s (WASAPI %s, %s)%s\nbit-perfect: %s\n", player.deviceName().c_str(),
                exclusive ? "exclusive" : "shared", sampleTypeName(player.deviceSampleType()),
                silent ? " — SILENT" : "", bitPerfect(player, volume, silent) ? "yes" : "no");
    player.setSilent(silent);
    player.setVolume(volume);
    player.setSpeed(args.speed);

    const auto started = std::chrono::steady_clock::now();
    if (auto playing = player.play(); !playing) {
        std::fprintf(stderr, "play failed: %s\n", playing.error().message.c_str());
        return 1;
    }
    double lastPrint = -1.0;
    bool sought = false;
    bool paused = false;
    while (!player.finished()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        if (args.seekTo >= 0.0 && !sought && wall >= 1.0) {
            sought = true;
            printPosition(player, wall, "   <- before seek");
            player.seek(args.seekTo);
            printPosition(player, wall, "   <- seek requested");
        }
        if (args.pause && !paused && wall >= 2.0) {
            paused = true;
            player.pause();
            printPosition(player, wall, "   <- paused");
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            if (auto resumed = player.play(); !resumed) {
                std::fprintf(stderr, "resume failed: %s\n", resumed.error().message.c_str());
                return 1;
            }
            printPosition(player, wall + 0.5, "   <- resumed");
        }
        if (wall - lastPrint >= 0.5) {
            lastPrint = wall;
            printPosition(player, wall, "");
        }
        if (args.maxSeconds > 0 && wall >= args.maxSeconds) {
            break;
        }
    }
    const double played = player.positionSeconds(); // stop() rewinds
    player.stop();
    std::printf("done: position %.3f s, underruns %llu\n", played,
                static_cast<unsigned long long>(player.underruns()));
    return 0;
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    if (argc < 2) {
        std::fprintf(stderr, "usage: opus-play <file> [--silent] [--exclusive] [--seconds N] [--volume 0..1]"
                             " [--seek S] [--pause] [--speed X]\n");
        return 2;
    }
    Args args;
    args.file = std::filesystem::path(argv[1]);
    for (int i = 2; i < argc; ++i) {
        const std::wstring arg = argv[i];
        if (arg == L"--silent") {
            args.silent = true;
        } else if (arg == L"--exclusive") {
            args.exclusive = true;
        } else if (arg == L"--pause") {
            args.pause = true;
        } else if (arg == L"--seconds" && i + 1 < argc) {
            args.maxSeconds = std::wcstod(argv[++i], nullptr);
        } else if (arg == L"--volume" && i + 1 < argc) {
            args.volume = std::wcstod(argv[++i], nullptr);
        } else if (arg == L"--seek" && i + 1 < argc) {
            args.seekTo = std::wcstod(argv[++i], nullptr);
        } else if (arg == L"--speed" && i + 1 < argc) {
            args.speed = std::wcstod(argv[++i], nullptr);
        }
    }
    return run(args);
}
#else
int main() {
    std::fprintf(stderr, "opus-play: only Windows (WASAPI) is implemented so far\n");
    return 2;
}
#endif
