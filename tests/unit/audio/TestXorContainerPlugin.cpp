// SPDX-License-Identifier: GPL-3.0-or-later
// Zero-copyright synthetic test-only native container plugin (.oxor) verifying Opus's C ABI v1.
// File format: [4B "OXOR"][4B little-endian coverLen][coverBytes][WAV payload XOR 0x5A].

#include "opus/audio/ContainerPluginApi.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <vector>

namespace {

constexpr std::uint8_t kMask = 0x5Au;

struct XorHandle {
    std::ifstream file;
    std::uint64_t coverOffset = 0;
    std::uint32_t coverSize = 0;
    std::uint64_t audioOffset = 0;
    std::uint64_t audioSize = 0;
    std::uint64_t pos = 0;
};

void* oxorOpen(const char* utf8Path) {
    if (utf8Path == nullptr || utf8Path[0] == '\0') {
        return nullptr;
    }
    const std::filesystem::path p(std::u8string(reinterpret_cast<const char8_t*>(utf8Path)));
    std::error_code ec;
    const auto totalSize = std::filesystem::file_size(p, ec);
    if (ec || totalSize < 8) {
        return nullptr;
    }
    auto* h = new XorHandle();
    h->file.open(p, std::ios::in | std::ios::binary);
    if (!h->file.is_open()) {
        delete h;
        return nullptr;
    }
    std::array<std::uint8_t, 8> hdr{};
    h->file.read(reinterpret_cast<char*>(hdr.data()), static_cast<std::streamsize>(hdr.size()));
    if (h->file.gcount() != 8 || hdr[0] != 'O' || hdr[1] != 'X' || hdr[2] != 'O' || hdr[3] != 'R') {
        delete h;
        return nullptr;
    }
    const std::uint32_t coverLen =
        static_cast<std::uint32_t>(hdr[4]) | (static_cast<std::uint32_t>(hdr[5]) << 8) |
        (static_cast<std::uint32_t>(hdr[6]) << 16) | (static_cast<std::uint32_t>(hdr[7]) << 24);
    if (8ull + coverLen >= totalSize) {
        delete h;
        return nullptr;
    }
    h->coverOffset = 8;
    h->coverSize = coverLen;
    h->audioOffset = 8ull + coverLen;
    h->audioSize = static_cast<std::uint64_t>(totalSize) - h->audioOffset;
    h->pos = 0;
    h->file.seekg(static_cast<std::streamoff>(h->audioOffset), std::ios::beg);
    return h;
}

void oxorClose(void* handle) {
    delete static_cast<XorHandle*>(handle);
}

std::int64_t oxorRead(void* handle, std::uint8_t* dst, std::int64_t size) {
    auto* h = static_cast<XorHandle*>(handle);
    if (h == nullptr || dst == nullptr || size <= 0 || h->pos >= h->audioSize) {
        return 0;
    }
    const std::uint64_t rem = h->audioSize - h->pos;
    const auto toRead =
        static_cast<std::size_t>(std::min<std::uint64_t>(static_cast<std::uint64_t>(size), rem));
    h->file.read(reinterpret_cast<char*>(dst), static_cast<std::streamsize>(toRead));
    const std::streamsize got = h->file.gcount();
    if (got <= 0) {
        h->file.clear();
        return 0;
    }
    for (std::streamsize i = 0; i < got; ++i) {
        dst[static_cast<std::size_t>(i)] ^= kMask;
    }
    h->pos += static_cast<std::uint64_t>(got);
    return static_cast<std::int64_t>(got);
}

std::int64_t oxorSeek(void* handle, std::int64_t offset, int whence) {
    auto* h = static_cast<XorHandle*>(handle);
    if (h == nullptr) {
        return -1;
    }
    if (whence == OPUS_CONTAINER_SEEK_SIZE) {
        return static_cast<std::int64_t>(h->audioSize);
    }
    std::int64_t target = 0;
    if (whence == OPUS_CONTAINER_SEEK_SET) {
        target = offset;
    } else if (whence == OPUS_CONTAINER_SEEK_CUR) {
        target = static_cast<std::int64_t>(h->pos) + offset;
    } else if (whence == OPUS_CONTAINER_SEEK_END) {
        target = static_cast<std::int64_t>(h->audioSize) + offset;
    } else {
        return -1;
    }
    if (target < 0 || static_cast<std::uint64_t>(target) > h->audioSize) {
        return -1;
    }
    h->file.clear();
    h->file.seekg(static_cast<std::streamoff>(h->audioOffset + static_cast<std::uint64_t>(target)),
                  std::ios::beg);
    if (!h->file) {
        return -1;
    }
    h->pos = static_cast<std::uint64_t>(target);
    return target;
}

const char* oxorFormatHint(void*) {
    return "stream.wav";
}

int oxorReadMetadata(void* handle, void* ctx, OpusContainerMetaCallback cb) {
    auto* h = static_cast<XorHandle*>(handle);
    if (h == nullptr || cb == nullptr) {
        return 0;
    }
    cb(ctx, "Synthetic OXOR", "Opus Test", "Plugin Album", "OXOR", 1.0, 1411200, h->coverSize > 0 ? 1 : 0);
    return 1;
}

int oxorReadCover(void* handle, void* ctx, OpusContainerCoverCallback cb) {
    auto* h = static_cast<XorHandle*>(handle);
    if (h == nullptr || cb == nullptr || h->coverSize == 0) {
        return 0;
    }
    const std::uint64_t savedPos = h->pos;
    std::vector<std::uint8_t> cover(h->coverSize);
    h->file.clear();
    h->file.seekg(static_cast<std::streamoff>(h->coverOffset), std::ios::beg);
    h->file.read(reinterpret_cast<char*>(cover.data()), static_cast<std::streamsize>(cover.size()));
    const bool ok = h->file.gcount() == static_cast<std::streamsize>(cover.size());
    h->file.clear();
    h->file.seekg(static_cast<std::streamoff>(h->audioOffset + savedPos), std::ios::beg);
    if (!ok) {
        return 0;
    }
    cb(ctx, cover.data(), cover.size());
    return 1;
}

const char* const kExtensions[] = {".oxor", nullptr};

const OpusContainerPluginV1 kVTable = {
    OPUS_CONTAINER_ABI_VERSION,
    "test-oxor",
    "Test OXOR Container",
    kExtensions,
    &oxorOpen,
    &oxorClose,
    &oxorRead,
    &oxorSeek,
    &oxorFormatHint,
    &oxorReadMetadata,
    &oxorReadCover,
};

} // namespace

extern "C" OPUS_CONTAINER_PLUGIN_EXPORT const OpusContainerPluginV1* opus_container_plugin_v1(void) {
    return &kVTable;
}
