// SPDX-License-Identifier: GPL-3.0-or-later
// opus-libscan: scans a rhythm-game songs folder read-only and reports how the library model
// classifies it (LIBRARY_MODEL §5). A development tool for tuning the rules on real libraries.
#include "opus/library/ChartSetAnalyzer.h"
#include "opus/sources/SongsFolderScanner.h"
#include "opus/sources/Text.h"

#ifdef _WIN32
#include <windows.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace {

using opus::library::AnalyzedTrack;
using opus::library::ChartSetAnalysis;
using opus::library::PitchMode;
using opus::library::SetKind;
using opus::library::VersionKind;
namespace fs = std::filesystem;
namespace text = opus::sources::text;

const char* kindName(VersionKind kind) {
    switch (kind) {
    case VersionKind::Original:
        return "original";
    case VersionKind::TvSize:
        return "tv-size";
    case VersionKind::Cut:
        return "cut";
    case VersionKind::Extended:
        return "extended";
    case VersionKind::Speed:
        return "speed";
    case VersionKind::Alt:
        return "alt";
    }
    return "?";
}

const char* pitchName(PitchMode pitch) {
    switch (pitch) {
    case PitchMode::Raised:
        return "pitch+";
    case PitchMode::Preserved:
        return "pitch=";
    case PitchMode::Unknown:
        break;
    }
    return "";
}

struct Entry {
    const fs::path* folder;
    const AnalyzedTrack* track;
};

int run(const fs::path& root, std::size_t samples) {
    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();
    opus::sources::ScanStats stats;
    const auto sets = opus::sources::scanSongsFolder(root, {}, &stats);
    const auto t1 = Clock::now();

    std::vector<ChartSetAnalysis> analyses;
    analyses.reserve(sets.size());
    for (const auto& set : sets) {
        analyses.push_back(opus::library::analyzeChartSet(set));
    }
    const auto t2 = Clock::now();
    const auto ms = [](auto d) {
        return std::chrono::duration_cast<std::chrono::milliseconds>(d).count();
    };

    std::printf("root: %s\n", text::toUtf8(root).c_str());
    std::printf("scan: %lld ms | sets %zu | osu charts %zu | malody charts %zu | failed %zu | osb %zu\n",
                static_cast<long long>(ms(t1 - t0)), stats.chartSets, stats.osuCharts, stats.malodyCharts,
                stats.failedCharts, stats.osbFiles);
    std::printf("analysis: %lld ms\n\n", static_cast<long long>(ms(t2 - t1)));

    std::map<std::string, std::size_t> setKinds;
    std::map<std::string, std::size_t> trackKinds;
    std::size_t tracks = 0;
    std::size_t packSongs = 0;
    std::size_t speedWithBase = 0;
    std::size_t speedWithoutBase = 0;
    std::map<std::string, std::size_t> confidence;
    std::vector<Entry> lowest;
    std::vector<std::size_t> versionSets;
    std::vector<std::size_t> packSets;

    for (std::size_t i = 0; i < analyses.size(); ++i) {
        const auto& a = analyses[i];
        setKinds[a.kind == SetKind::Single ? "single" : a.kind == SetKind::Versions ? "versions" : "pack"]++;
        if (a.kind == SetKind::Versions) {
            versionSets.push_back(i);
        } else if (a.kind == SetKind::Pack) {
            packSets.push_back(i);
        }
        for (const auto& t : a.tracks) {
            ++tracks;
            trackKinds[kindName(t.kind)]++;
            if (t.fromPack) {
                ++packSongs;
            }
            if (t.kind == VersionKind::Speed) {
                ++(t.baseTrack ? speedWithBase : speedWithoutBase);
            }
            const char* bucket = t.confidence >= 0.9   ? ">=0.9"
                                 : t.confidence >= 0.7 ? "0.7-0.9"
                                 : t.confidence >= 0.6 ? "0.6-0.7"
                                                       : "<0.6";
            confidence[bucket]++;
            lowest.push_back({&sets[i].folder, &t});
        }
    }

    std::printf("sets: ");
    for (const auto& [k, v] : setKinds) {
        std::printf("%s %zu  ", k.c_str(), v);
    }
    std::printf("\ntracks: %zu (pack songs %zu) | ", tracks, packSongs);
    for (const auto& [k, v] : trackKinds) {
        std::printf("%s %zu  ", k.c_str(), v);
    }
    std::printf("\nspeed variants: with base %zu, without base %zu\nconfidence: ", speedWithBase,
                speedWithoutBase);
    for (const auto& [k, v] : confidence) {
        std::printf("%s %zu  ", k.c_str(), v);
    }
    std::printf("\n");

    auto printSet = [&](std::size_t i) {
        std::printf("\n[%s] %s\n", analyses[i].kind == SetKind::Pack ? "pack" : "versions",
                    text::toUtf8(sets[i].folder.filename()).c_str());
        std::size_t shown = 0;
        for (const auto& t : analyses[i].tracks) {
            if (++shown > 6) {
                std::printf("  ... %zu more\n", analyses[i].tracks.size() - 6);
                break;
            }
            std::printf("  %-44.44s %-8s x%.2f %-6s %.2f  %s - %s\n", t.audioFile.c_str(), kindName(t.kind),
                        t.rate, pitchName(t.pitch), t.confidence, t.artist.c_str(), t.title.c_str());
        }
    };
    const std::size_t step = std::max<std::size_t>(1, versionSets.size() / std::max<std::size_t>(1, samples));
    for (std::size_t s = 0; s < samples && s * step < versionSets.size(); ++s) {
        printSet(versionSets[s * step]);
    }
    for (std::size_t s = 0; s < samples && s < packSets.size(); ++s) {
        printSet(packSets[s]);
    }

    std::stable_sort(lowest.begin(), lowest.end(), [](const Entry& a, const Entry& b) {
        return a.track->confidence < b.track->confidence;
    });
    std::printf("\nlowest confidence:\n");
    for (std::size_t i = 0; i < std::min<std::size_t>(samples * 2, lowest.size()); ++i) {
        const auto& e = lowest[i];
        std::printf("  %.2f %-8s %-40.40s | %s\n", e.track->confidence, kindName(e.track->kind),
                    e.track->audioFile.c_str(), text::toUtf8(e.folder->filename()).c_str());
    }
    return 0;
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    if (argc < 2) {
        std::fprintf(stderr, "usage: opus-libscan <songs folder> [samples]\n");
        return 2;
    }
    const std::size_t samples = argc >= 3 ? static_cast<std::size_t>(std::wcstoul(argv[2], nullptr, 10)) : 6;
    return run(fs::path(argv[1]), samples);
}
#else
int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: opus-libscan <songs folder> [samples]\n");
        return 2;
    }
    const std::size_t samples = argc >= 3 ? static_cast<std::size_t>(std::strtoul(argv[2], nullptr, 10)) : 6;
    return run(text::fromUtf8(argv[1]), samples);
}
#endif
