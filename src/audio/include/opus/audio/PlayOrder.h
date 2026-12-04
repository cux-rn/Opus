// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace opus::audio {

enum class RepeatMode {
    Off, ///< Stop after the last song.
    All, ///< Start over after the last song.
    One, ///< Play the current song again and again.
};

/// The order a queue plays in (PRODUCT §3.1 "播放模式"): list order or shuffled, with repeat.
/// Indices are positions in the queue as the user built it ("entries"); the order maps them
/// to the sequence they play in. Pure logic, no audio. [thread: any, one at a time]
class PlayOrder {
public:
    /// A queue of `count` entries, in list order.
    void reset(int count);
    /// Appends one new entry at the end of the play order and returns its entry index.
    int append();
    /// Inserts one new entry immediately after `current` in the play order (or at the end if
    /// `current` is not in the queue) and returns its entry index.
    int insertAfter(int current);
    /// Removes `entry` from the play order without renumbering other entries. Returns false if
    /// `entry` is unknown or the last remaining entry.
    bool remove(int entry);
    /// Moves `entry` by `delta` slots in the play order (e.g. -1 up, +1 down), refusing to cross
    /// `anchor` (the currently playing entry) or move out of bounds.
    bool move(int entry, int delta, int anchor = -1);
    /// Returns every entry strictly after `anchor` in the play order (never wraps).
    [[nodiscard]] std::vector<int> entriesAfter(int anchor) const;
    /// Reorders entries strictly after `anchor` to match `newTailOrder`, leaving `[0..pos(anchor)]`
    /// untouched and preserving any unlisted tail entries at the end.
    bool reorderAfter(int anchor, std::span<const int> newTailOrder);
    /// Fisher-Yates shuffles only the entries strictly after `anchor` in place without altering
    /// `m_shuffle` or disturbing the currently playing entry.
    bool shuffleAfter(int anchor, std::uint64_t seed);
    /// Reverses strictly the entries after `anchor` in place without disturbing `anchor` or history.
    bool reverseAfter(int anchor);
    /// Removes every entry strictly after `anchor` in the play order without touching `anchor` or history.
    bool trimAfter(int anchor);
    [[nodiscard]] int count() const { return static_cast<int>(m_order.size()); }

    /// Shuffle on: everything after `current` in a new random order, `current` stays where the
    /// listener is now (so nothing jumps). Off: back to list order. The seed makes tests exact.
    void setShuffle(bool shuffle, int current, std::uint64_t seed);
    [[nodiscard]] bool shuffle() const { return m_shuffle; }

    void setRepeat(RepeatMode repeat) { m_repeat = repeat; }
    [[nodiscard]] RepeatMode repeat() const { return m_repeat; }

    /// The entry that plays after `current` when a song ends on its own.
    [[nodiscard]] std::optional<int> after(int current) const;
    /// The entry the Next button goes to: like after(), but Repeat One still moves on.
    [[nodiscard]] std::optional<int> next(int current) const;
    /// The entry the Previous button goes to (it wraps only with Repeat All).
    [[nodiscard]] std::optional<int> previous(int current) const;
    /// Up to `limit` entries that follow `current` when songs end on their own.
    [[nodiscard]] std::vector<int> upcoming(int current, int limit) const;

private:
    [[nodiscard]] int positionOf(int entry) const;
    [[nodiscard]] std::optional<int> step(int current, int delta, bool wrap) const;

    std::vector<int> m_order;    ///< Play position -> entry.
    std::vector<int> m_position; ///< Entry -> play position.
    bool m_shuffle = false;
    RepeatMode m_repeat = RepeatMode::Off;
};

/// Computes a beat- and album-aware crossfade duration in seconds [0..6.5] for Smart Crossfade
/// (FEATURE_MATRIX §1). Preserves gapless album playback when `sameAlbum` is true or either track is
/// very short, aligns 8-beat / 4-beat overlaps when BPMs match (including 2x/0.5x double-time), and
/// falls back to a short non-clashing blend when tempos diverge.
[[nodiscard]] double computeSmartCrossfadeSeconds(double currentBpm, double nextBpm,
                                                  double currentDurationSeconds, double nextDurationSeconds,
                                                  bool sameAlbum) noexcept;

/// Reorders `entries` so consecutive items rarely share the same group key (e.g. normalized artist),
/// avoiding `previousKey` on the very first item whenever another group is available.
/// Greedy max-heap interleaving guarantees zero adjacent duplicates whenever mathematically possible
/// (i.e. max group count <= ceil((N+1)/2)) while preserving relative order inside each group.
[[nodiscard]] std::vector<int> interleaveByGroup(std::span<const int> entries,
                                                 std::span<const std::string> groupKeys,
                                                 std::string_view previousKey = {});

} // namespace opus::audio
