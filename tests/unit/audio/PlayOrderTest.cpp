// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/PlayOrder.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <numeric>
#include <vector>

namespace opus::audio {
namespace {

TEST(PlayOrder, ListOrderStopsAtTheEnd) {
    PlayOrder order;
    order.reset(3);
    EXPECT_EQ(order.after(0), 1);
    EXPECT_EQ(order.after(1), 2);
    EXPECT_EQ(order.after(2), std::nullopt);
    EXPECT_EQ(order.next(2), std::nullopt);
    EXPECT_EQ(order.previous(0), std::nullopt);
    EXPECT_EQ(order.upcoming(0, 10), (std::vector<int>{1, 2}));
}

TEST(PlayOrder, RepeatAllWrapsBothWays) {
    PlayOrder order;
    order.reset(3);
    order.setRepeat(RepeatMode::All);
    EXPECT_EQ(order.after(2), 0);
    EXPECT_EQ(order.next(2), 0);
    EXPECT_EQ(order.previous(0), 2);
    EXPECT_EQ(order.upcoming(1, 5), (std::vector<int>{2, 0, 1, 2, 0}));
}

TEST(PlayOrder, RepeatOneRepeatsButNextStillMovesOn) {
    PlayOrder order;
    order.reset(3);
    order.setRepeat(RepeatMode::One);
    EXPECT_EQ(order.after(1), 1); // the song ended on its own: again
    EXPECT_EQ(order.next(1), 2);  // the Next button: the next song
    EXPECT_EQ(order.upcoming(1, 3), (std::vector<int>{1, 1, 1}));
}

TEST(PlayOrder, ShuffleKeepsTheCurrentSongAndVisitsEveryOtherOnce) {
    PlayOrder order;
    order.reset(50);
    order.setShuffle(true, 17, 42);
    std::vector<int> rest = order.upcoming(17, 100);
    ASSERT_EQ(rest.size(), 49u); // stops at the end: repeat is off
    EXPECT_FALSE(std::is_sorted(rest.begin(), rest.end()));
    rest.push_back(17);
    std::sort(rest.begin(), rest.end());
    std::vector<int> all(50);
    std::iota(all.begin(), all.end(), 0);
    EXPECT_EQ(rest, all);
    EXPECT_EQ(order.previous(17), std::nullopt); // the current song is first in the new order
}

TEST(PlayOrder, ShuffleIsReproducibleWithTheSameSeed) {
    PlayOrder a;
    PlayOrder b;
    a.reset(20);
    b.reset(20);
    a.setShuffle(true, 0, 7);
    b.setShuffle(true, 0, 7);
    EXPECT_EQ(a.upcoming(0, 19), b.upcoming(0, 19));
}

TEST(PlayOrder, ShuffleOffGoesBackToListOrder) {
    PlayOrder order;
    order.reset(5);
    order.setShuffle(true, 2, 3);
    order.setShuffle(false, 2, 0);
    EXPECT_EQ(order.upcoming(2, 10), (std::vector<int>{3, 4}));
    EXPECT_EQ(order.previous(2), 1);
}

TEST(PlayOrder, UnknownEntriesHaveNoNeighbours) {
    PlayOrder order;
    order.reset(2);
    EXPECT_EQ(order.after(5), std::nullopt);
    EXPECT_EQ(order.next(-1), std::nullopt);
    EXPECT_TRUE(order.upcoming(9, 3).empty());
}

TEST(PlayOrder, AppendAddsToEndAndInsertAfterPlaysNext) {
    PlayOrder order;
    order.reset(3);
    const int appended = order.append();
    EXPECT_EQ(appended, 3);
    EXPECT_EQ(order.upcoming(0, 5), (std::vector<int>{1, 2, 3}));

    const int nextUp = order.insertAfter(0);
    EXPECT_EQ(nextUp, 4);
    EXPECT_EQ(order.upcoming(0, 5), (std::vector<int>{4, 1, 2, 3}));
    EXPECT_EQ(order.previous(4), 0);
    EXPECT_EQ(order.previous(1), 4);
}

TEST(PlayOrder, RemoveDropsEntryAndKeepsRemainingOrderIntact) {
    PlayOrder order;
    order.reset(4);
    EXPECT_TRUE(order.remove(1));
    EXPECT_FALSE(order.remove(1)); // already removed
    EXPECT_EQ(order.upcoming(0, 5), (std::vector<int>{2, 3}));
    EXPECT_EQ(order.previous(2), 0);

    // Turning shuffle on/off never resurrects the removed entry.
    order.setShuffle(true, 0, 11);
    order.setShuffle(false, 0, 0);
    EXPECT_EQ(order.upcoming(0, 5), (std::vector<int>{2, 3}));

    // Appending after removal allocates a fresh entry ID (4) without colliding.
    EXPECT_EQ(order.append(), 4);
    EXPECT_EQ(order.upcoming(0, 5), (std::vector<int>{2, 3, 4}));
}

TEST(PlayOrder, MoveReordersUpcomingWithoutCrossingCurrentAnchor) {
    PlayOrder order;
    order.reset(5);
    // Current playing is 0; move 2 up before 1 -> [0, 2, 1, 3, 4].
    EXPECT_TRUE(order.move(2, -1, 0));
    EXPECT_EQ(order.upcoming(0, 5), (std::vector<int>{2, 1, 3, 4}));

    // Cannot cross current anchor (0) or move out of bounds.
    EXPECT_FALSE(order.move(2, -1, 0));
    EXPECT_FALSE(order.move(0, 1, 0));
    EXPECT_FALSE(order.move(4, 1, 0));

    // Move 1 down past 3 -> [0, 2, 3, 1, 4].
    EXPECT_TRUE(order.move(1, 1, 0));
    EXPECT_EQ(order.upcoming(0, 5), (std::vector<int>{2, 3, 1, 4}));
}

TEST(PlayOrder, ReorderAfterAndShuffleAfterKeepCurrentAndHistoryUntouched) {
    PlayOrder order;
    order.reset(6); // [0, 1, 2, 3, 4, 5], playing anchor = 1
    EXPECT_EQ(order.entriesAfter(1), (std::vector<int>{2, 3, 4, 5}));

    // Reorder tail after 1 -> [5, 3] first, remaining [2, 4] preserved in order; 0 and 1 untouched.
    const std::vector<int> custom{5, 3, 0, 99};
    EXPECT_TRUE(order.reorderAfter(1, custom));
    EXPECT_EQ(order.entriesAfter(1), (std::vector<int>{5, 3, 2, 4}));
    EXPECT_EQ(order.previous(1), 0);
    EXPECT_EQ(order.after(1), 5);
    EXPECT_EQ(order.previous(5), 1);

    // Shuffle tail after 1 preserves exact set {2,3,4,5} and never moves 0 or 1.
    EXPECT_TRUE(order.shuffleAfter(1, 42));
    auto shuffled = order.entriesAfter(1);
    EXPECT_EQ(order.previous(1), 0);
    std::sort(shuffled.begin(), shuffled.end());
    EXPECT_EQ(shuffled, (std::vector<int>{2, 3, 4, 5}));

    // Reverse tail after 1 flips upcoming order while leaving anchor and history intact.
    order.reset(6); // [0, 1, 2, 3, 4, 5]
    EXPECT_TRUE(order.reverseAfter(1));
    EXPECT_EQ(order.entriesAfter(1), (std::vector<int>{5, 4, 3, 2}));
    EXPECT_EQ(order.previous(1), 0);
    EXPECT_EQ(order.after(1), 5);
    EXPECT_EQ(order.previous(5), 1);

    // Trim tail after 1 drops all upcoming entries while keeping 0 and 1 intact.
    EXPECT_TRUE(order.trimAfter(1));
    EXPECT_TRUE(order.entriesAfter(1).empty());
    EXPECT_FALSE(order.trimAfter(1));
    EXPECT_EQ(order.previous(1), 0);
    EXPECT_EQ(order.after(1), std::nullopt);
}

TEST(PlayOrder, InterleaveByGroupSpreadsConsecutiveSameArtistTracksCleanly) {
    // Clumped queue: [A, A, A, B, B, C] following an already-playing "A" track.
    const std::vector<int> entries{10, 11, 12, 20, 21, 30};
    const std::vector<std::string> keys{"xi", "xi", "xi", "camellia", "camellia", "sakuzyo"};

    const auto spread = interleaveByGroup(entries, keys, "xi");
    ASSERT_EQ(spread.size(), entries.size());

    // Build reverse map entry -> artist to verify zero adjacent duplicates & no repeat of previous "xi".
    auto artistOf = [&](int id) -> std::string {
        for (std::size_t i = 0; i < entries.size(); ++i) {
            if (entries[i] == id) {
                return keys[i];
            }
        }
        return {};
    };

    EXPECT_NE(artistOf(spread.front()), "xi");
    for (std::size_t i = 1; i < spread.size(); ++i) {
        EXPECT_NE(artistOf(spread[i - 1]), artistOf(spread[i])) << "Adjacent duplicate at index " << i;
    }

    // Exact multiset of entries preserved.
    auto sortedSpread = spread;
    std::sort(sortedSpread.begin(), sortedSpread.end());
    EXPECT_EQ(sortedSpread, entries);
}

} // namespace
} // namespace opus::audio
