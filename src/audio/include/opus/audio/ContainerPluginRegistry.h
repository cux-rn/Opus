// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/core/Result.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace opus::audio {

/// Metadata optionally provided by a read-only native audio container plugin.
struct ContainerMetadata {
    std::string title;
    std::string artist;
    std::string album;
    std::string containerName;
    double durationSeconds = 0.0;
    std::int64_t bitRate = 0;
    bool hasCover = false;
};

struct LoadedContainerModule;

/// RAII handle to an open, strictly read-only stream backed by a native container plugin.
/// Holds a `shared_ptr` to the plugin module so unloading the plugin never unmaps code in use.
/// [thread: worker]
class ContainerStream {
public:
    ContainerStream(std::shared_ptr<LoadedContainerModule> module, void* handle);
    ~ContainerStream();

    ContainerStream(const ContainerStream&) = delete;
    ContainerStream& operator=(const ContainerStream&) = delete;

    [[nodiscard]] const ContainerMetadata& metadata() const noexcept { return m_meta; }
    [[nodiscard]] bool hasMetadata() const noexcept { return m_hasMeta; }
    [[nodiscard]] std::string formatFilenameHint() const;
    [[nodiscard]] std::int64_t audioSize() const;

    [[nodiscard]] std::size_t read(std::uint8_t* dst, std::size_t maxBytes);
    [[nodiscard]] std::int64_t seek(std::int64_t offset, int whence);
    [[nodiscard]] Result<std::vector<std::uint8_t>> readCover();

private:
    std::shared_ptr<LoadedContainerModule> m_module;
    void* m_handle = nullptr;
    ContainerMetadata m_meta;
    bool m_hasMeta = false;
};

/// Process-wide, thread-safe registry of user-enabled native audio container plugins (ADR-0004).
/// Pure C++, zero Qt dependencies (domain layer).
class ContainerPluginRegistry {
public:
    [[nodiscard]] static ContainerPluginRegistry& instance();

    /// Loads `modulePath`, resolves `opus_container_plugin_v1`, validates ABI v1, and registers
    /// all declared lowercase dotted extensions under `pluginId`.
    [[nodiscard]] Result<std::vector<std::string>> loadPlugin(std::string_view pluginId,
                                                              const std::filesystem::path& modulePath);

    /// Unregisters and releases `pluginId`. Existing open streams keep the library mapped until closed.
    void unloadPlugin(std::string_view pluginId);

    /// Unregisters and releases all loaded container plugins.
    void unloadAll();

    /// Returns true if `lowerExtWithDot` (e.g. `".foo"`) is handled by an enabled container plugin.
    [[nodiscard]] bool hasExtension(std::string_view lowerExtWithDot) const;

    /// Returns true if `path`'s extension (case-insensitive) is handled by an enabled container plugin.
    [[nodiscard]] bool hasExtensionForPath(const std::filesystem::path& path) const;

    /// Returns all currently registered lowercase dotted extensions (sorted, deduplicated).
    [[nodiscard]] std::vector<std::string> registeredExtensions() const;

    /// Opens `path` through its registered container plugin. Returns Unsupported when no plugin matches.
    [[nodiscard]] Result<std::unique_ptr<ContainerStream>>
    openStream(const std::filesystem::path& path) const;

    /// Fast standalone cover extraction without initializing FFmpeg.
    [[nodiscard]] Result<std::vector<std::uint8_t>> readCoverFast(const std::filesystem::path& path) const;

private:
    ContainerPluginRegistry() = default;
};

} // namespace opus::audio
