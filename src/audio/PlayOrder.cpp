// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/PlayOrder.h"

#include <queue>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numeric>
#include <random>
#include <unordered_map>

namespace opus::audio {

void PlayOrder::reset(int count) {
    m_order.resize(static_cast<std::size_t>(std::max(0, count)));
    std::iota(m_order.begin(), m_order.end(), 0);
    m_position = m_order;
    m_shuffle = false;
}

int PlayOrder::append() {
    const int entry = static_cast<int>(m_position.size());
    m_order.push_back(entry);
    m_position.push_back(static_cast<int>(m_order.size()) - 1);
    return entry;
}

int PlayOrder::insertAfter(int current) {
    const int entry = static_cast<int>(m_position.size());
    const int pos = positionOf(current);
    const auto insertPos = pos >= 0 ? static_cast<std::size_t>(pos + 1) : m_order.size();
    m_order.insert(m_order.begin() + static_cast<std::ptrdiff_t>(insertPos), entry);
    m_position.push_back(-1);
    for (std::size_t p = insertPos; p < m_order.size(); ++p) {
        m_position[static_cast<std::size_t>(m_order[p])] = static_cast<int>(p);
    }
    return entry;
}

bool PlayOrder::remove(int entry) {
    const int pos = positionOf(entry);
    if (pos < 0 || m_order.size() <= 1) {
        return false;
    }
    m_order.erase(m_order.begin() + pos);
    m_position[static_cast<std::size_t>(entry)] = -1;
    for (std::size_t p = static_cast<std::size_t>(pos); p < m_order.size(); ++p) {
        m_position[static_cast<std::size_t>(m_order[p])] = static_cast<int>(p);
    }
    return true;
}

bool PlayOrder::move(int entry, int delta, int anchor) {
    if (delta == 0) {
        return false;
    }
    const int from = positionOf(entry);
    if (from < 0) {
        return false;
    }
    const int to = from + delta;
    if (to < 0 || to >= count()) {
        return false;
    }
    if (anchor >= 0) {
        const int anchorPos = positionOf(anchor);
        if (anchorPos >= 0 && (from == anchorPos || to == anchorPos)) {
            return false;
        }
        if (anchorPos >= 0 &&
            ((from > anchorPos && to < anchorPos) || (from < anchorPos && to > anchorPos))) {
            return false;
        }
    }
    m_order.erase(m_order.begin() + from);
    m_order.insert(m_order.begin() + to, entry);
    const std::size_t lo = static_cast<std::size_t>(std::min(from, to));
    const std::size_t hi = static_cast<std::size_t>(std::max(from, to));
    for (std::size_t p = lo; p <= hi; ++p) {
        m_position[static_cast<std::size_t>(m_order[p])] = static_cast<int>(p);
    }
    return true;
}

std::vector<int> PlayOrder::entriesAfter(int anchor) const {
    const int anchorPos = positionOf(anchor);
    if (anchorPos < 0 || anchorPos + 1 >= count()) {
        return {};
    }
    return {m_order.begin() + anchorPos + 1, m_order.end()};
}

bool PlayOrder::reorderAfter(int anchor, std::span<const int> newTailOrder) {
    const int anchorPos = positionOf(anchor);
    if (anchorPos < 0) {
        return false;
    }
    const std::size_t start = static_cast<std::size_t>(anchorPos + 1);
    if (start + 1 >= m_order.size()) {
        return false;
    }

    std::vector<int> currentTail(m_order.begin() + static_cast<std::ptrdiff_t>(start), m_order.end());
    std::vector<bool> inTail(m_position.size(), false);
    for (int e : currentTail) {
        if (e >= 0 && static_cast<std::size_t>(e) < inTail.size()) {
            inTail[static_cast<std::size_t>(e)] = true;
        }
    }

    std::vector<int> nextTail;
    nextTail.reserve(currentTail.size());
    std::vector<bool> placed(m_position.size(), false);
    for (int e : newTailOrder) {
        if (e >= 0 && static_cast<std::size_t>(e) < inTail.size() && inTail[static_cast<std::size_t>(e)] &&
            !placed[static_cast<std::size_t>(e)]) {
            nextTail.push_back(e);
            placed[static_cast<std::size_t>(e)] = true;
        }
    }
    for (int e : currentTail) {
        if (e >= 0 && static_cast<std::size_t>(e) < placed.size() && !placed[static_cast<std::size_t>(e)]) {
            nextTail.push_back(e);
            placed[static_cast<std::size_t>(e)] = true;
        }
    }
    if (nextTail == currentTail) {
        return false;
    }
    std::copy(nextTail.begin(), nextTail.end(), m_order.begin() + static_cast<std::ptrdiff_t>(start));
    for (std::size_t p = start; p < m_order.size(); ++p) {
        m_position[static_cast<std::size_t>(m_order[p])] = static_cast<int>(p);
    }
    return true;
}

bool PlayOrder::shuffleAfter(int anchor, std::uint64_t seed) {
    const int anchorPos = positionOf(anchor);
    if (anchorPos < 0) {
        return false;
    }
    const std::size_t start = static_cast<std::size_t>(anchorPos + 1);
    if (start + 1 >= m_order.size()) {
        return false;
    }
    std::mt19937_64 rng(seed);
    for (std::size_t i = m_order.size() - 1; i > start; --i) {
        std::uniform_int_distribution<std::size_t> pick(start, i);
        std::swap(m_order[i], m_order[pick(rng)]);
    }
    for (std::size_t p = start; p < m_order.size(); ++p) {
        m_position[static_cast<std::size_t>(m_order[p])] = static_cast<int>(p);
    }
    return true;
}

bool PlayOrder::reverseAfter(int anchor) {
    const int anchorPos = positionOf(anchor);
    if (anchorPos < 0) {
        return false;
    }
    const std::size_t start = static_cast<std::size_t>(anchorPos + 1);
    if (start + 1 >= m_order.size()) {
        return false;
    }
    std::reverse(m_order.begin() + static_cast<std::ptrdiff_t>(start), m_order.end());
    for (std::size_t p = start; p < m_order.size(); ++p) {
        m_position[static_cast<std::size_t>(m_order[p])] = static_cast<int>(p);
    }
    return true;
}

bool PlayOrder::trimAfter(int anchor) {
    const int anchorPos = positionOf(anchor);
    if (anchorPos < 0) {
        return false;
    }
    const std::size_t start = static_cast<std::size_t>(anchorPos + 1);
    if (start >= m_order.size()) {
        return false;
    }
    for (std::size_t p = start; p < m_order.size(); ++p) {
        m_position[static_cast<std::size_t>(m_order[p])] = -1;
    }
    m_order.resize(start);
    return true;
}

void PlayOrder::setShuffle(bool shuffle, int current, std::uint64_t seed) {
    m_shuffle = shuffle;
    std::sort(m_order.begin(), m_order.end());
    if (shuffle && !m_order.empty()) {
        // The current song first, then the rest in a fresh random order (Fisher-Yates).
        const auto it = std::find(m_order.begin(), m_order.end(), current);
        if (it != m_order.end()) {
            std::swap(m_order[0], *it);
        }
        std::mt19937_64 random(seed);
        for (std::size_t i = m_order.size() - 1; i > 1; --i) {
            std::uniform_int_distribution<std::size_t> pick(1, i);
            std::swap(m_order[i], m_order[pick(random)]);
        }
    }
    for (std::size_t p = 0; p < m_order.size(); ++p) {
        m_position[static_cast<std::size_t>(m_order[p])] = static_cast<int>(p);
    }
}

int PlayOrder::positionOf(int entry) const {
    return entry >= 0 && entry < static_cast<int>(m_position.size())
               ? m_position[static_cast<std::size_t>(entry)]
               : -1;
}

std::optional<int> PlayOrder::step(int current, int delta, bool wrap) const {
    const int at = positionOf(current);
    if (at < 0) {
        return std::nullopt;
    }
    int to = at + delta;
    if (to < 0 || to >= count()) {
        if (!wrap) {
            return std::nullopt;
        }
        to = (to % count() + count()) % count();
    }
    return m_order[static_cast<std::size_t>(to)];
}

std::optional<int> PlayOrder::after(int current) const {
    if (m_repeat == RepeatMode::One && positionOf(current) >= 0) {
        return current;
    }
    return step(current, 1, m_repeat == RepeatMode::All);
}

std::optional<int> PlayOrder::next(int current) const {
    return step(current, 1, m_repeat != RepeatMode::Off);
}

std::optional<int> PlayOrder::previous(int current) const {
    return step(current, -1, m_repeat == RepeatMode::All);
}

std::vector<int> PlayOrder::upcoming(int current, int limit) const {
    std::vector<int> out;
    std::optional<int> entry = after(current);
    while (entry && static_cast<int>(out.size()) < limit) {
        out.push_back(*entry);
        entry = after(*entry);
    }
    return out;
}

double computeSmartCrossfadeSeconds(double currentBpm, double nextBpm, double currentDurationSeconds,
                                    double nextDurationSeconds, bool sameAlbum) noexcept {
    if (sameAlbum) {
        return 0.0;
    }
    if ((currentDurationSeconds > 0.0 && currentDurationSeconds < 20.0) ||
        (nextDurationSeconds > 0.0 && nextDurationSeconds < 20.0)) {
        return 0.0;
    }
    const bool hasCurrentBpm = std::isfinite(currentBpm) && currentBpm >= 40.0 && currentBpm <= 300.0;
    const bool hasNextBpm = std::isfinite(nextBpm) && nextBpm >= 40.0 && nextBpm <= 300.0;
    if (hasCurrentBpm && hasNextBpm) {
        const double hi = std::max(currentBpm, nextBpm);
        const double lo = std::min(currentBpm, nextBpm);
        const double ratio = hi / lo;
        const double diff1x = std::abs(ratio - 1.0);
        const double diff2x = std::abs(ratio - 2.0) * 0.5;
        const double mismatch = std::min(diff1x, diff2x);
        const double effectiveBpm = (diff2x < diff1x) ? (lo * 2.0 + hi) * 0.5 : (lo + hi) * 0.5;
        const double beatSec = 60.0 / effectiveBpm;
        if (mismatch <= 0.08) {
            return std::clamp(beatSec * 8.0, 2.5, 6.5);
        }
        if (mismatch <= 0.18) {
            return std::clamp(beatSec * 4.0, 2.0, 4.5);
        }
        return 1.8;
    }
    if ((currentDurationSeconds > 0.0 && currentDurationSeconds < 60.0) ||
        (nextDurationSeconds > 0.0 && nextDurationSeconds < 60.0)) {
        return 1.5;
    }
    return 3.0;
}

std::vector<int> interleaveByGroup(std::span<const int> entries, std::span<const std::string> groupKeys,
                                   std::string_view previousKey) {
    if (entries.size() != groupKeys.size() || entries.size() <= 1) {
        return {entries.begin(), entries.end()};
    }

    struct Bucket {
        std::string key;
        std::vector<int> items;
        std::size_t cursor = 0;
        std::size_t firstIndex = 0;
    };

    std::vector<Bucket> buckets;
    std::unordered_map<std::string, std::size_t> byKey;
    byKey.reserve(entries.size());
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const std::string& k = groupKeys[i];
        auto it = byKey.find(k);
        if (it == byKey.end()) {
            byKey.emplace(k, buckets.size());
            buckets.push_back(Bucket{k, {entries[i]}, 0, i});
        } else {
            buckets[it->second].items.push_back(entries[i]);
        }
    }

    if (buckets.size() <= 1) {
        return {entries.begin(), entries.end()};
    }

    struct HeapNode {
        std::size_t remaining = 0;
        std::size_t firstIndex = 0;
        std::size_t bucketIndex = 0;
        bool operator<(const HeapNode& other) const noexcept {
            if (remaining != other.remaining) {
                return remaining < other.remaining; // max-heap by remaining items
            }
            return firstIndex > other.firstIndex; // deterministic tie-break: earlier original order first
        }
    };

    std::priority_queue<HeapNode> heap;
    for (std::size_t bi = 0; bi < buckets.size(); ++bi) {
        heap.push(HeapNode{buckets[bi].items.size(), buckets[bi].firstIndex, bi});
    }

    std::vector<int> out;
    out.reserve(entries.size());
    std::string lastKey(previousKey);

    while (!heap.empty()) {
        HeapNode top = heap.top();
        heap.pop();

        // Avoid repeating the previous key whenever another group is available.
        if (!lastKey.empty() && buckets[top.bucketIndex].key == lastKey && !heap.empty()) {
            HeapNode alt = heap.top();
            heap.pop();
            heap.push(top);
            top = alt;
        }

        Bucket& b = buckets[top.bucketIndex];
        out.push_back(b.items[b.cursor++]);
        lastKey = b.key;

        if (b.cursor < b.items.size()) {
            heap.push(HeapNode{b.items.size() - b.cursor, b.firstIndex, top.bucketIndex});
        }
    }
    return out;
}

} // namespace opus::audio
