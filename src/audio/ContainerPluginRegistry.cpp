// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/ContainerPluginRegistry.h"

#include "opus/audio/ContainerPluginApi.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>

#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace opus::audio {

struct LoadedContainerModule {
#if defined(_WIN32)
    HMODULE library = nullptr;
#else
    void* library = nullptr;
#endif
    const OpusContainerPluginV1* vtable = nullptr;
    std::string pluginId;
    std::vector<std::string> extensions;

    ~LoadedContainerModule() {
        if (library != nullptr) {
#if defined(_WIN32)
            ::FreeLibrary(library);
#else
            ::dlclose(library);
#endif
            library = nullptr;
        }
    }
};

namespace {

std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

std::string pathToUtf8(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return {reinterpret_cast<const char*>(u8.data()), u8.size()};
}

std::string lowerExtFromPath(const std::filesystem::path& p) {
    const std::u8string u8 = p.extension().u8string();
    return toLowerAscii(std::string_view(reinterpret_cast<const char*>(u8.data()), u8.size()));
}

struct RegistryState {
    mutable std::shared_mutex mutex;
    std::unordered_map<std::string, std::shared_ptr<LoadedContainerModule>> byPluginId;
    std::unordered_map<std::string, std::shared_ptr<LoadedContainerModule>> byExtension;
};

RegistryState& state() {
    static RegistryState s;
    return s;
}

void collectMetadataCallback(void* ctx, const char* title, const char* artist, const char* album,
                             const char* containerName, double durationSeconds, std::int64_t bitRate,
                             int hasCover) {
    auto* meta = static_cast<ContainerMetadata*>(ctx);
    if (meta == nullptr) {
        return;
    }
    if (title != nullptr) {
        meta->title = title;
    }
    if (artist != nullptr) {
        meta->artist = artist;
    }
    if (album != nullptr) {
        meta->album = album;
    }
    if (containerName != nullptr) {
        meta->containerName = containerName;
    }
    if (durationSeconds > 0.0) {
        meta->durationSeconds = durationSeconds;
    }
    if (bitRate > 0) {
        meta->bitRate = bitRate;
    }
    meta->hasCover = (hasCover != 0);
}

void collectCoverCallback(void* ctx, const std::uint8_t* data, std::size_t size) {
    auto* out = static_cast<std::vector<std::uint8_t>*>(ctx);
    if (out == nullptr || data == nullptr || size == 0 || size > 32u * 1024u * 1024u) {
        return;
    }
    out->assign(data, data + size);
}

} // namespace

ContainerStream::ContainerStream(std::shared_ptr<LoadedContainerModule> module, void* handle)
    : m_module(std::move(module))
    , m_handle(handle) {
    if (m_module && m_module->vtable && m_module->vtable->read_metadata != nullptr && m_handle != nullptr) {
        if (m_module->vtable->read_metadata(m_handle, &m_meta, &collectMetadataCallback) != 0) {
            m_hasMeta = true;
        }
    }
}

ContainerStream::~ContainerStream() {
    if (m_module && m_module->vtable && m_module->vtable->close != nullptr && m_handle != nullptr) {
        m_module->vtable->close(m_handle);
    }
    m_handle = nullptr;
}

std::string ContainerStream::formatFilenameHint() const {
    if (m_module && m_module->vtable && m_module->vtable->format_hint != nullptr && m_handle != nullptr) {
        if (const char* hint = m_module->vtable->format_hint(m_handle); hint != nullptr && hint[0] != '\0') {
            return hint;
        }
    }
    return "stream.bin";
}

std::int64_t ContainerStream::audioSize() const {
    if (!m_module || !m_module->vtable || m_module->vtable->seek == nullptr || m_handle == nullptr) {
        return -1;
    }
    return m_module->vtable->seek(m_handle, 0, OPUS_CONTAINER_SEEK_SIZE);
}

std::size_t ContainerStream::read(std::uint8_t* dst, std::size_t maxBytes) {
    if (!m_module || !m_module->vtable || m_module->vtable->read == nullptr || m_handle == nullptr ||
        dst == nullptr || maxBytes == 0) {
        return 0;
    }
    const std::int64_t got = m_module->vtable->read(m_handle, dst, static_cast<std::int64_t>(maxBytes));
    return got > 0 ? static_cast<std::size_t>(got) : 0;
}

std::int64_t ContainerStream::seek(std::int64_t offset, int whence) {
    if (!m_module || !m_module->vtable || m_module->vtable->seek == nullptr || m_handle == nullptr) {
        return -1;
    }
    int abiWhence = OPUS_CONTAINER_SEEK_SET;
    if (whence == OPUS_CONTAINER_SEEK_SIZE) {
        abiWhence = OPUS_CONTAINER_SEEK_SIZE;
    } else if (whence == SEEK_CUR) {
        abiWhence = OPUS_CONTAINER_SEEK_CUR;
    } else if (whence == SEEK_END) {
        abiWhence = OPUS_CONTAINER_SEEK_END;
    }
    return m_module->vtable->seek(m_handle, offset, abiWhence);
}

Result<std::vector<std::uint8_t>> ContainerStream::readCover() {
    if (!m_module || !m_module->vtable || m_module->vtable->read_cover == nullptr || m_handle == nullptr) {
        return makeError(ErrorCode::NotFound, "container plugin does not provide embedded cover");
    }
    std::vector<std::uint8_t> bytes;
    const int ok = m_module->vtable->read_cover(m_handle, &bytes, &collectCoverCallback);
    if (ok == 0 || bytes.empty()) {
        return makeError(ErrorCode::NotFound, "no embedded cover in container");
    }
    return bytes;
}

ContainerPluginRegistry& ContainerPluginRegistry::instance() {
    static ContainerPluginRegistry reg;
    return reg;
}

Result<std::vector<std::string>>
ContainerPluginRegistry::loadPlugin(std::string_view pluginId, const std::filesystem::path& modulePath) {
    if (pluginId.empty()) {
        return makeError(ErrorCode::InvalidArgument, "empty container plugin id");
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(modulePath, ec)) {
        return makeError(ErrorCode::NotFound, "container plugin binary not found: " + pathToUtf8(modulePath));
    }

    auto mod = std::make_shared<LoadedContainerModule>();
    mod->pluginId = std::string(pluginId);

#if defined(_WIN32)
    mod->library = ::LoadLibraryExW(modulePath.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (mod->library == nullptr) {
        mod->library = ::LoadLibraryW(modulePath.c_str());
    }
    if (mod->library == nullptr) {
        return makeError(ErrorCode::IoError,
                         "failed to load container plugin DLL: " + pathToUtf8(modulePath));
    }
    auto entry = reinterpret_cast<OpusContainerPluginEntryFn>(
        ::GetProcAddress(mod->library, OPUS_CONTAINER_PLUGIN_SYMBOL));
#else
    mod->library = ::dlopen(modulePath.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (mod->library == nullptr) {
        return makeError(ErrorCode::IoError, "failed to load container plugin: " + pathToUtf8(modulePath));
    }
    auto entry =
        reinterpret_cast<OpusContainerPluginEntryFn>(::dlsym(mod->library, OPUS_CONTAINER_PLUGIN_SYMBOL));
#endif
    if (entry == nullptr) {
        return makeError(ErrorCode::Unsupported, "missing exported symbol " OPUS_CONTAINER_PLUGIN_SYMBOL);
    }

    const OpusContainerPluginV1* vt = entry();
    if (vt == nullptr || vt->abi_version != OPUS_CONTAINER_ABI_VERSION) {
        return makeError(ErrorCode::Unsupported, "incompatible container plugin ABI version");
    }
    if (vt->open == nullptr || vt->close == nullptr || vt->read == nullptr || vt->seek == nullptr ||
        vt->extensions == nullptr) {
        return makeError(ErrorCode::Corrupt, "incomplete container plugin vtable");
    }

    std::vector<std::string> exts;
    for (std::size_t i = 0; vt->extensions[i] != nullptr && i < 64; ++i) {
        std::string ext = toLowerAscii(vt->extensions[i]);
        if (ext.size() >= 2 && ext[0] == '.' && std::find(exts.begin(), exts.end(), ext) == exts.end()) {
            exts.push_back(std::move(ext));
        }
    }
    if (exts.empty()) {
        return makeError(ErrorCode::InvalidArgument, "container plugin declared no valid extensions");
    }

    mod->vtable = vt;
    mod->extensions = exts;

    auto& s = state();
    std::unique_lock lock(s.mutex);
    // Replace any previous registration for the same pluginId cleanly.
    if (auto prev = s.byPluginId.find(mod->pluginId); prev != s.byPluginId.end()) {
        for (const std::string& oldExt : prev->second->extensions) {
            if (auto it = s.byExtension.find(oldExt);
                it != s.byExtension.end() && it->second == prev->second) {
                s.byExtension.erase(it);
            }
        }
        s.byPluginId.erase(prev);
    }
    for (const std::string& ext : mod->extensions) {
        s.byExtension[ext] = mod;
    }
    s.byPluginId[mod->pluginId] = mod;
    return exts;
}

void ContainerPluginRegistry::unloadPlugin(std::string_view pluginId) {
    auto& s = state();
    std::shared_ptr<LoadedContainerModule> released;
    {
        std::unique_lock lock(s.mutex);
        auto it = s.byPluginId.find(std::string(pluginId));
        if (it == s.byPluginId.end()) {
            return;
        }
        released = std::move(it->second);
        s.byPluginId.erase(it);
        for (const std::string& ext : released->extensions) {
            if (auto eIt = s.byExtension.find(ext); eIt != s.byExtension.end() && eIt->second == released) {
                s.byExtension.erase(eIt);
            }
        }
    }
    // Destroy outside the lock so FreeLibrary/dlclose never runs under mutex.
    released.reset();
}

void ContainerPluginRegistry::unloadAll() {
    auto& s = state();
    std::vector<std::shared_ptr<LoadedContainerModule>> released;
    {
        std::unique_lock lock(s.mutex);
        released.reserve(s.byPluginId.size());
        for (auto& [_, mod] : s.byPluginId) {
            released.push_back(std::move(mod));
        }
        s.byPluginId.clear();
        s.byExtension.clear();
    }
    released.clear();
}

bool ContainerPluginRegistry::hasExtension(std::string_view lowerExtWithDot) const {
    if (lowerExtWithDot.empty()) {
        return false;
    }
    const auto& s = state();
    std::shared_lock lock(s.mutex);
    return s.byExtension.find(toLowerAscii(lowerExtWithDot)) != s.byExtension.end();
}

bool ContainerPluginRegistry::hasExtensionForPath(const std::filesystem::path& path) const {
    const std::string ext = lowerExtFromPath(path);
    if (ext.empty()) {
        return false;
    }
    const auto& s = state();
    std::shared_lock lock(s.mutex);
    return s.byExtension.find(ext) != s.byExtension.end();
}

std::vector<std::string> ContainerPluginRegistry::registeredExtensions() const {
    const auto& s = state();
    std::shared_lock lock(s.mutex);
    std::vector<std::string> out;
    out.reserve(s.byExtension.size());
    for (const auto& [ext, _] : s.byExtension) {
        out.push_back(ext);
    }
    std::sort(out.begin(), out.end());
    return out;
}

Result<std::unique_ptr<ContainerStream>>
ContainerPluginRegistry::openStream(const std::filesystem::path& path) const {
    const std::string ext = lowerExtFromPath(path);
    std::shared_ptr<LoadedContainerModule> mod;
    {
        const auto& s = state();
        std::shared_lock lock(s.mutex);
        auto it = s.byExtension.find(ext);
        if (it == s.byExtension.end()) {
            return makeError(ErrorCode::Unsupported, "no container plugin registered for " + ext);
        }
        mod = it->second;
    }
    const std::string utf8 = pathToUtf8(path);
    void* handle = mod->vtable->open(utf8.c_str());
    if (handle == nullptr) {
        return makeError(ErrorCode::Corrupt, "container plugin failed to open: " + utf8);
    }
    return std::make_unique<ContainerStream>(std::move(mod), handle);
}

Result<std::vector<std::uint8_t>>
ContainerPluginRegistry::readCoverFast(const std::filesystem::path& path) const {
    auto stream = openStream(path);
    if (!stream) {
        return tl::unexpected(stream.error());
    }
    return (*stream)->readCover();
}

} // namespace opus::audio
