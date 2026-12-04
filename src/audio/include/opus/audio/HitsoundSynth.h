// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

namespace opus::audio {

/// Beatmap hitsound mixer with beatmap custom sample priority + zero-copyright procedural fallback
/// (FEATURE_MATRIX §7).
/// - Beatmap custom samples (`.wav`/`.ogg`/`.mp3`) decoded off-thread are resampled once in
///   `prepare()` / `setCustomSamples()` so `process()` stays strictly lock-free and allocation-free.
/// - Whenever a beatmap provides a custom sample (including an intentional 0-frame silent `.wav`
///   override) and `useCustomSamples` is enabled, the beatmap sample takes priority; any missing
///   layer falls back cleanly to the 4 original procedural transients (Normal / Whistle / Finish / Clap).
/// - Runs on the Player processing thread in decoded source time, staying sample-accurately synced
///   across seeks and 0.25x-4.00x speed/pitch changes. Pure C++, no Qt.
class HitsoundSynth {
public:
    struct SampleBuffer {
        int sampleRate = 48000;
        std::vector<double> mono;
    };

    struct Event {
        double timeSeconds = 0.0;
        std::uint8_t mask = 1; ///< Bit 0: Normal, Bit 1: Whistle, Bit 2: Finish, Bit 3: Clap.
        float volume = 1.0f;
        /// Optional indices into the loaded custom sample bank `[Normal, Whistle, Finish, Clap]`, `-1` =
        /// synth.
        std::array<int, 4> sampleIds = {-1, -1, -1, -1};
        /// Optional explicit custom sample index (`hitSample` filename or `[Events]` Sample), `-1` = none.
        int customFileSampleId = -1;
    };

    explicit HitsoundSynth(int sampleRate = 48000);

    void prepare(int sampleRate);
    [[nodiscard]] int sampleRate() const noexcept { return m_sampleRate; }

    /// Replaces the timeline of hitsound events (must be sorted by `timeSeconds`).
    void setEvents(std::vector<Event> events);
    /// Replaces the decoded beatmap custom sample bank and resamples to `sampleRate()`.
    void setCustomSamples(std::vector<SampleBuffer> samples);
    /// Controls whether beatmap custom samples take priority over the built-in procedural synth.
    void setUseCustomSamples(bool use) noexcept;
    [[nodiscard]] bool useCustomSamples() const noexcept { return m_useCustomSamples; }
    [[nodiscard]] bool hasCustomSamples() const noexcept { return !m_rawCustomSamples.empty(); }

    void clear();
    [[nodiscard]] bool hasEvents() const noexcept { return !m_events.empty(); }

    /// Resets active voices and positions the event cursor at `timeSeconds`.
    void seek(double timeSeconds);

    /// Mixes active and newly-triggered hitsounds into interleaved float64 `buffer` for the source
    /// time window `[startTimeSeconds, startTimeSeconds + frames / sampleRate)`. Zero heap allocations.
    void process(std::span<double> buffer, int channels, double startTimeSeconds, double masterGain);

private:
    struct Voice {
        int kind = 0;            // 0=Normal, 1=Whistle, 2=Finish, 3=Clap (when customSampleId < 0)
        int customSampleId = -1; // >= 0 indexes m_preparedCustomSamples
        std::size_t offset = 0;
        double gain = 0.0;
        bool active = false;
    };

    static constexpr std::size_t kMaxVoices = 64;

    void rebuildPreparedCustomSamples();
    void triggerEvent(const Event& ev, double gain, std::size_t frameOffset, std::span<double> buffer,
                      int channels);
    void startVoice(int kind, int customSampleId, double gain, std::size_t frameOffset,
                    std::span<double> buffer, int channels);

    int m_sampleRate = 48000;
    bool m_useCustomSamples = true;
    std::array<std::vector<double>, 4> m_samples;
    std::vector<SampleBuffer> m_rawCustomSamples;
    std::vector<std::vector<double>> m_preparedCustomSamples;
    std::vector<Event> m_events;
    std::size_t m_cursor = 0;
    std::array<Voice, kMaxVoices> m_voices{};
};

/// Decodes a beatmap hitsound audio file (`.wav`/`.ogg`/`.mp3`) strictly read-only into a mono
/// float64 `SampleBuffer` capped at 4.0 seconds. Intentional silent `.wav` dummies yield an empty
/// `mono` vector. Pure C++, no Qt.
/// [thread: worker]
[[nodiscard]] HitsoundSynth::SampleBuffer decodeHitsoundSample(const std::filesystem::path& path);

} // namespace opus::audio
