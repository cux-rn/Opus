/* SPDX-License-Identifier: MIT OR GPL-3.0-or-later */
/*
 * Opus Native Audio Container Plugin C ABI (v1).
 *
 * Pure C, zero external dependencies, zero cross-DLL heap allocation transfers.
 * A plugin shared library (.dll / .so / .dylib) exports a single C symbol:
 *
 *     OPUS_CONTAINER_PLUGIN_EXPORT const OpusContainerPluginV1* opus_container_plugin_v1(void);
 *
 * All container handles must be strictly read-only: plugins must never modify,
 * delete, or move user audio files.
 */
#ifndef OPUS_AUDIO_CONTAINER_PLUGIN_API_H
#define OPUS_AUDIO_CONTAINER_PLUGIN_API_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
#define OPUS_CONTAINER_PLUGIN_EXPORT __declspec(dllexport)
#else
#define OPUS_CONTAINER_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif

#define OPUS_CONTAINER_ABI_VERSION 1u
#define OPUS_CONTAINER_PLUGIN_SYMBOL "opus_container_plugin_v1"

/* Seek origins matching POSIX SEEK_SET/CUR/END plus AVSEEK_SIZE. */
#define OPUS_CONTAINER_SEEK_SET 0
#define OPUS_CONTAINER_SEEK_CUR 1
#define OPUS_CONTAINER_SEEK_END 2
#define OPUS_CONTAINER_SEEK_SIZE 0x10000

/*
 * Synchronous callback invoked by `read_metadata` so the host copies UTF-8
 * strings into its own memory without any cross-DLL heap ownership transfer.
 * Any string pointer may be NULL or empty if unavailable.
 */
typedef void (*OpusContainerMetaCallback)(void* ctx, const char* title, const char* artist, const char* album,
                                          const char* container_name, double duration_seconds,
                                          int64_t bit_rate, int has_cover);

/*
 * Synchronous callback invoked by `read_cover` so the host copies raw encoded
 * image bytes (JPEG/PNG/WebP) into its own buffer.
 */
typedef void (*OpusContainerCoverCallback)(void* ctx, const uint8_t* data, size_t size);

typedef struct OpusContainerPluginV1 {
    uint32_t abi_version;          /* Must equal OPUS_CONTAINER_ABI_VERSION (1). */
    const char* plugin_id;         /* Stable ASCII identifier (e.g. "custom-container"). */
    const char* display_name;      /* Human-readable name. */
    const char* const* extensions; /* NULL-terminated lowercase dotted extensions (e.g. ".foo"). */

    /* Opens `utf8_path` strictly read-only. Returns opaque handle, or NULL on error/unsupported. */
    void* (*open)(const char* utf8_path);
    /* Closes a handle returned by `open`. Safe to ignore NULL. */
    void (*close)(void* handle);

    /* Reads up to `size` bytes of underlying audio container payload into `dst`.
     * Returns bytes read (> 0), or 0 on EOF / < 0 on error. */
    int64_t (*read)(void* handle, uint8_t* dst, int64_t size);

    /* Seeks within the underlying audio stream.
     * When `whence == OPUS_CONTAINER_SEEK_SIZE`, returns total payload byte length.
     * Returns new byte offset (>= 0), or < 0 on error. */
    int64_t (*seek)(void* handle, int64_t offset, int whence);

    /* Optional filename/extension hint for demuxer probing (e.g. "stream.flac"), valid until close(). */
    const char* (*format_hint)(void* handle);

    /* Optional metadata hook. Returns non-zero if `cb` was invoked with container metadata. */
    int (*read_metadata)(void* handle, void* ctx, OpusContainerMetaCallback cb);

    /* Optional embedded artwork hook. Returns non-zero if `cb` was invoked with image bytes. */
    int (*read_cover)(void* handle, void* ctx, OpusContainerCoverCallback cb);
} OpusContainerPluginV1;

typedef const OpusContainerPluginV1* (*OpusContainerPluginEntryFn)(void);

#ifdef __cplusplus
}
#endif

#endif /* OPUS_AUDIO_CONTAINER_PLUGIN_API_H */
