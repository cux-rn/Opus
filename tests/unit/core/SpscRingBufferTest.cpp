// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/core/SpscRingBuffer.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <thread>
#include <vector>

namespace opus::core {
namespace {

TEST(SpscRingBuffer, CapacityIsAPowerOfTwo) {
    EXPECT_EQ(SpscRingBuffer<float>(1000).capacity(), 1024u);
    EXPECT_EQ(SpscRingBuffer<float>(1024).capacity(), 1024u);
}

TEST(SpscRingBuffer, WriteIsLimitedByFreeSpace) {
    SpscRingBuffer<int> ring(4);
    const std::array<int, 6> data{1, 2, 3, 4, 5, 6};
    EXPECT_EQ(ring.write(data), 4u);
    EXPECT_EQ(ring.readable(), 4u);
    EXPECT_EQ(ring.writable(), 0u);

    std::array<int, 3> out{};
    EXPECT_EQ(ring.read(out), 3u);
    EXPECT_EQ(out, (std::array<int, 3>{1, 2, 3}));
    EXPECT_EQ(ring.write(std::span<const int>(data).subspan(4)), 2u); // wraps around
    std::array<int, 8> rest{};
    EXPECT_EQ(ring.read(rest), 3u);
    EXPECT_EQ(rest[0], 4);
    EXPECT_EQ(rest[1], 5);
    EXPECT_EQ(rest[2], 6);
}

TEST(SpscRingBuffer, ResetEmptiesTheBuffer) {
    SpscRingBuffer<int> ring(8);
    const std::array<int, 5> data{1, 2, 3, 4, 5};
    ring.write(data);
    ring.reset();
    EXPECT_EQ(ring.readable(), 0u);
}

TEST(SpscRingBuffer, PeekLooksWithoutConsumingAndSkipDrops) {
    SpscRingBuffer<int> ring(8);
    int front = 0;
    EXPECT_FALSE(ring.peek(front));
    const std::array<int, 5> data{1, 2, 3, 4, 5};
    ring.write(data);
    ASSERT_TRUE(ring.peek(front));
    EXPECT_EQ(front, 1);
    EXPECT_EQ(ring.readable(), 5u);
    EXPECT_EQ(ring.skip(3), 3u);
    ASSERT_TRUE(ring.peek(front));
    EXPECT_EQ(front, 4);
    EXPECT_EQ(ring.skip(10), 2u); // never past what was written
    EXPECT_EQ(ring.readable(), 0u);
}

TEST(SpscRingBuffer, ProducerAndConsumerThreadsSeeEveryItemInOrder) {
    SpscRingBuffer<std::uint32_t> ring(256);
    constexpr std::uint32_t kCount = 200000;
    std::thread producer([&] {
        std::uint32_t next = 0;
        std::array<std::uint32_t, 37> chunk{};
        while (next < kCount) {
            std::size_t n = 0;
            while (n < chunk.size() && next + n < kCount) {
                chunk[n] = next + static_cast<std::uint32_t>(n);
                ++n;
            }
            const std::size_t written = ring.write(std::span<const std::uint32_t>(chunk.data(), n));
            next += static_cast<std::uint32_t>(written);
        }
    });
    std::uint32_t expected = 0;
    bool inOrder = true;
    std::array<std::uint32_t, 53> out{};
    while (expected < kCount) {
        const std::size_t n = ring.read(out);
        for (std::size_t i = 0; i < n; ++i) {
            inOrder = inOrder && out[i] == expected;
            ++expected;
        }
    }
    producer.join();
    EXPECT_TRUE(inOrder);
    EXPECT_EQ(expected, kCount);
}

} // namespace
} // namespace opus::core
