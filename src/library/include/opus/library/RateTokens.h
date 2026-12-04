// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <optional>
#include <string_view>

namespace opus::library {

/// How a speed variant treats pitch (LIBRARY_MODEL §5.2).
enum class PitchMode {
    Unknown,
    Raised,    ///< Resampled, pitch goes up with speed (osu! NC / "pitch raised").
    Preserved, ///< Time-stretched, pitch unchanged (osu! DT).
};

/// A playback rate found in a name, plus which rule matched (LIBRARY_MODEL §5.3 numbering).
struct RateToken {
    double rate = 1.0;
    int rule = 0;
};

/// Rate encoded in an audio file name: "audio105.mp3", "audio 1.100x (pitch raised).mp3",
/// "0.8.ogg", "curse_1.18.mp3", "audio_1.5_P.mp3". Only rates in [0.25, 4.0] are accepted.
/// [thread: any]
[[nodiscard]] std::optional<RateToken> rateFromAudioName(std::string_view fileName);

/// Rate encoded in a difficulty / chart version name: "Lost Age [1.1x Rate]", "[x1.05]",
/// "Omae Wa Mou 1,1x", "4K - Jake [0.8]". Rule 6 (bare "[0.8]") is weak and needs corroboration.
/// [thread: any]
[[nodiscard]] std::optional<RateToken> rateFromVersion(std::string_view version);

/// Target BPM written in a name, e.g. "(184bpm)". Used only to corroborate a rate.
/// [thread: any]
[[nodiscard]] std::optional<double> bpmFromName(std::string_view text);

/// Pitch hint from words like "pitch raised", "_P", "NC", "nightcore", "DT".
/// [thread: any]
[[nodiscard]] PitchMode pitchHint(std::string_view text);

/// Words that mark a shortened or lengthened cut: "TV Size", "Short ver.", "Cut", "Extended"...
enum class CutHint {
    None,
    TvSize,
    Cut,
    Extended,
};
[[nodiscard]] CutHint cutHint(std::string_view text);

} // namespace opus::library
