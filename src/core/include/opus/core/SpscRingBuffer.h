// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <span>
#include <type_traits>
#include <vector>

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324) // padding from alignas(64) is the point: no false sharing
#endif

namespace opus::core {

/// Lock-free single-producer / single-consumer ring buffer (ARCHITECTURE §3).
/// One thread may call write(), one other thread may call read(); neither ever blocks or
/// allocates, so the consumer may be the real-time audio thread.
template <typename T>
class SpscRingBuffer {
    static_assert(std::is_trivially_copyable_v<T>);

public:
    /// Capacity is rounded up to a power of two. Allocates here, never afterwards.
    explicit SpscRingBuffer(std::size_t capacity)
        : m_buffer(std::bit_ceil(std::max<std::size_t>(capacity, 2)))
        , m_mask(m_buffer.size() - 1) {}

    SpscRingBuffer(const SpscRingBuffer&) = delete;
    SpscRingBuffer& operator=(const SpscRingBuffer&) = delete;

    [[nodiscard]] std::size_t capacity() const noexcept { return m_buffer.size(); }

    /// Items the consumer can read now. [thread: any]
    [[nodiscard]] std::size_t readable() const noexcept {
        return m_writeIndex.load(std::memory_order_acquire) - m_readIndex.load(std::memory_order_acquire);
    }

    /// Free slots the producer can fill now. [thread: any]
    [[nodiscard]] std::size_t writable() const noexcept { return capacity() - readable(); }

    /// Copies as much of `items` as fits; returns the number written. [thread: producer]
    std::size_t write(std::span<const T> items) noexcept {
        const std::size_t write = m_writeIndex.load(std::memory_order_relaxed);
        const std::size_t read = m_readIndex.load(std::memory_order_acquire);
        const std::size_t count = std::min(items.size(), capacity() - (write - read));
        for (std::size_t i = 0; i < count; ++i) {
            m_buffer[(write + i) & m_mask] = items[i];
        }
        m_writeIndex.store(write + count, std::memory_order_release);
        return count;
    }

    /// Moves up to out.size() items into `out`; returns the number read. [thread: consumer]
    std::size_t read(std::span<T> out) noexcept {
        const std::size_t read = m_readIndex.load(std::memory_order_relaxed);
        const std::size_t write = m_writeIndex.load(std::memory_order_acquire);
        const std::size_t count = std::min(out.size(), write - read);
        for (std::size_t i = 0; i < count; ++i) {
            out[i] = m_buffer[(read + i) & m_mask];
        }
        m_readIndex.store(read + count, std::memory_order_release);
        return count;
    }

    /// Copies the oldest item into `out` without consuming it; false when empty. [thread: consumer]
    bool peek(T& out) const noexcept {
        const std::size_t read = m_readIndex.load(std::memory_order_relaxed);
        if (m_writeIndex.load(std::memory_order_acquire) == read) {
            return false;
        }
        out = m_buffer[read & m_mask];
        return true;
    }

    /// Drops up to `count` of the oldest items; returns the number dropped. [thread: consumer]
    std::size_t skip(std::size_t count) noexcept {
        const std::size_t read = m_readIndex.load(std::memory_order_relaxed);
        const std::size_t write = m_writeIndex.load(std::memory_order_acquire);
        const std::size_t n = std::min(count, write - read);
        m_readIndex.store(read + n, std::memory_order_release);
        return n;
    }

    /// Drops everything. Only while neither side is running (e.g. between two plays). [thread: any]
    void reset() noexcept {
        m_readIndex.store(m_writeIndex.load(std::memory_order_acquire), std::memory_order_release);
    }

private:
    std::vector<T> m_buffer;
    std::size_t m_mask;
    alignas(64) std::atomic<std::size_t> m_writeIndex{0};
    alignas(64) std::atomic<std::size_t> m_readIndex{0};
};

} // namespace opus::core

#ifdef _MSC_VER
#pragma warning(pop)
#endif
