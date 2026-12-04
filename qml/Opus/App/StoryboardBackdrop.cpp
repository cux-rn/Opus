// SPDX-License-Identifier: GPL-3.0-or-later
#include "StoryboardBackdrop.h"

#include "opus/sources/OsuLazerScanner.h"
#include "opus/sources/Text.h"
#include "opus/storyboard/StoryboardEvaluator.h"
#include "opus/storyboard/StoryboardParser.h"

#include <QtCore/QMetaObject>
#include <QtCore/QPointer>
#include <QtCore/QThreadPool>
#include <QtGui/QImageReader>
#include <QtQuick/QQuickWindow>
#include <QtQuick/QSGClipNode>
#include <QtQuick/QSGGeometry>
#include <QtQuick/QSGGeometryNode>
#include <QtQuick/QSGMaterial>
#include <QtQuick/QSGMaterialShader>
#include <QtQuick/QSGTexture>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <mutex>
#include <unordered_map>

static void initOpusStoryboardShaders() {
    static std::once_flag s_once;
    std::call_once(s_once, [] { Q_INIT_RESOURCE(opus_storyboard_shaders); });
}

namespace opus::ui {

namespace {

constexpr std::size_t kMaxTextures = 8192;
constexpr int kMaxAnimFrames = 512;
constexpr std::size_t kMaxDrawSpritesPerFrame = 8192;
constexpr std::size_t kPoolShrinkThreshold = 64;
constexpr std::size_t kActiveGpuBudgetBytes = 384ull * 1024 * 1024;
constexpr int kMaxTextureEdgeW = 2560;
constexpr int kMaxTextureEdgeH = 1440;
constexpr double kPrefetchBehindMs = 400.0;
constexpr double kPrefetchAheadMs = 4500.0;
constexpr double kPrefetchSweepIntervalMs = 250.0;
constexpr int kMaxInFlightDecodes = 8;

struct SpriteVertex {
    float x;
    float y;
    float u;
    float v;
    float r;
    float g;
    float b;
    float a;
};

const QSGGeometry::AttributeSet& spriteVertexAttributes() {
    static const QSGGeometry::Attribute kAttrs[] = {
        QSGGeometry::Attribute::createWithAttributeType(0, 2, QSGGeometry::FloatType,
                                                        QSGGeometry::PositionAttribute),
        QSGGeometry::Attribute::createWithAttributeType(1, 2, QSGGeometry::FloatType,
                                                        QSGGeometry::TexCoordAttribute),
        QSGGeometry::Attribute::createWithAttributeType(2, 4, QSGGeometry::FloatType,
                                                        QSGGeometry::ColorAttribute),
    };
    static const QSGGeometry::AttributeSet kAttrSet = {3, sizeof(SpriteVertex), kAttrs};
    return kAttrSet;
}

class StoryboardSpriteMaterial;

class StoryboardSpriteShader final : public QSGMaterialShader {
public:
    StoryboardSpriteShader() {
        setShaderFileName(VertexStage, QStringLiteral(":/opus/shaders/storyboard_sprite.vert.qsb"));
        setShaderFileName(FragmentStage, QStringLiteral(":/opus/shaders/storyboard_sprite.frag.qsb"));
    }

    bool updateUniformData(RenderState& state, QSGMaterial*, QSGMaterial*) override {
        bool changed = false;
        QByteArray* buf = state.uniformData();
        if (buf == nullptr || buf->size() < 68) {
            return false;
        }
        if (state.isMatrixDirty()) {
            const QMatrix4x4 m = state.combinedMatrix();
            std::memcpy(buf->data(), m.constData(), 64);
            changed = true;
        }
        if (state.isOpacityDirty()) {
            const float opacity = state.opacity();
            std::memcpy(buf->data() + 64, &opacity, 4);
            changed = true;
        }
        return changed;
    }

    void updateSampledImage(RenderState& state, int binding, QSGTexture** texture, QSGMaterial* newMaterial,
                            QSGMaterial*) override;
};

class StoryboardSpriteMaterial final : public QSGMaterial {
public:
    StoryboardSpriteMaterial() {
        setFlag(QSGMaterial::Blending, true);
        // StoryboardBatchNode already batches consecutive same-texture sprites into one vertex
        // buffer, so opt out of Qt's vertex-rewriting batcher (avoids redundant CPU copies and
        // uses the standard QShader variant directly).
        setFlag(QSGMaterial::NoBatching, true);
    }

    QSGMaterialType* type() const override {
        static QSGMaterialType s_type;
        return &s_type;
    }

    QSGMaterialShader* createShader(QSGRendererInterface::RenderMode) const override {
        return new StoryboardSpriteShader();
    }

    int compare(const QSGMaterial* other) const override {
        const auto* o = static_cast<const StoryboardSpriteMaterial*>(other);
        if (m_texture == o->m_texture) {
            return 0;
        }
        return m_texture < o->m_texture ? -1 : 1;
    }

    void setTexture(QSGTexture* tex) noexcept { m_texture = tex; }
    [[nodiscard]] QSGTexture* texture() const noexcept { return m_texture; }

private:
    QSGTexture* m_texture = nullptr;
};

void StoryboardSpriteShader::updateSampledImage(RenderState& state, int binding, QSGTexture** texture,
                                                QSGMaterial* newMaterial, QSGMaterial*) {
    if (binding != 1) {
        return;
    }
    auto* mat = static_cast<StoryboardSpriteMaterial*>(newMaterial);
    QSGTexture* tex = mat->texture();
    if (tex != nullptr) {
        tex->commitTextureOperations(state.rhi(), state.resourceUpdateBatch());
    }
    *texture = tex;
}

/// Reusable GPU quad-batch node: draws 1..N consecutive storyboard sprites sharing one QSGTexture
/// in a single draw call, with per-vertex RGB tint, opacity, and hardware additive blending.
class StoryboardBatchNode final : public QSGGeometryNode {
public:
    StoryboardBatchNode()
        : m_geometry(spriteVertexAttributes(), 0, 0, QSGGeometry::UnsignedShortType) {
        m_geometry.setDrawingMode(QSGGeometry::DrawTriangles);
        m_geometry.setVertexDataPattern(QSGGeometry::StreamPattern);
        m_geometry.setIndexDataPattern(QSGGeometry::StreamPattern);
        setGeometry(&m_geometry);
        setMaterial(&m_material);
        // Owned by StoryboardRootNode::pool (never by QSGNode parent linkage).
        setFlag(QSGNode::OwnedByParent, false);
    }

    void clearTextureIf(const QSGTexture* deadTex) noexcept {
        if (m_material.texture() == deadTex) {
            m_material.setTexture(nullptr);
            markDirty(QSGNode::DirtyMaterial);
        }
    }

    void updateBatch(QSGTexture* texture, const std::vector<SpriteVertex>& vertices) {
        if (m_material.texture() != texture) {
            m_material.setTexture(texture);
            markDirty(QSGNode::DirtyMaterial);
        }
        const int vertexCount = static_cast<int>(vertices.size());
        const int quadCount = vertexCount / 4;
        const int indexCount = quadCount * 6;
        m_geometry.allocate(vertexCount, indexCount);
        if (vertexCount > 0) {
            std::memcpy(m_geometry.vertexData(), vertices.data(),
                        static_cast<std::size_t>(vertexCount) * sizeof(SpriteVertex));
            auto* idx = m_geometry.indexDataAsUShort();
            for (int q = 0; q < quadCount; ++q) {
                const auto base = static_cast<quint16>(q * 4);
                const int o = q * 6;
                idx[o + 0] = base + 0;
                idx[o + 1] = base + 1;
                idx[o + 2] = base + 2;
                idx[o + 3] = base + 0;
                idx[o + 4] = base + 2;
                idx[o + 5] = base + 3;
            }
        }
        markDirty(QSGNode::DirtyGeometry);
    }

private:
    QSGGeometry m_geometry;
    StoryboardSpriteMaterial m_material;
};

/// Root SceneGraph node owning all cached GPU textures, optional 4:3 clip node, and pooled batch
/// nodes so nothing ever leaks per frame and textures always outlive every node referencing them.
class StoryboardRootNode final : public QSGNode {
public:
    std::vector<std::unique_ptr<QSGTexture>> textures;
    std::unique_ptr<QSGClipNode> clipNode;
    std::vector<std::unique_ptr<StoryboardBatchNode>> pool;
    std::vector<SpriteVertex> scratchVertices;

    ~StoryboardRootNode() override {
        detachAll();
        pool.clear();
        clipNode.reset();
        textures.clear();
    }

    void detachAll() {
        if (clipNode) {
            clipNode->removeAllChildNodes();
        }
        removeAllChildNodes();
    }
};

std::string normalizePathKey(const std::string& relPath) {
    return QString::fromUtf8(relPath.data(), static_cast<qsizetype>(relPath.size())).toLower().toStdString();
}

int layerRank(storyboard::Layer layer) noexcept {
    switch (layer) {
    case storyboard::Layer::Background:
        return 0;
    case storyboard::Layer::Pass:
        return 1;
    case storyboard::Layer::Foreground:
        return 2;
    case storyboard::Layer::Overlay:
        return 3;
    case storyboard::Layer::Fail:
        return 4;
    }
    return 4;
}

std::string normalizeLazerRelKey(std::string_view raw) {
    std::string out = sources::text::toLowerAscii(sources::text::trim(raw));
    for (char& ch : out) {
        if (ch == '\\') {
            ch = '/';
        }
    }
    while (out.starts_with("./")) {
        out.erase(0, 2);
    }
    while (!out.empty() && out.front() == '/') {
        out.erase(0, 1);
    }
    return out;
}

bool readTextFile(const std::filesystem::path& path, std::uintmax_t maxBytes, std::string& out) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        return false;
    }
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec || size == 0 || size > maxBytes) {
        return false;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return false;
    }
    out.assign(static_cast<std::size_t>(size), '\0');
    return static_cast<bool>(in.read(out.data(), static_cast<std::streamsize>(out.size())));
}

bool tryLoadOsuLazerStoryboard(const std::filesystem::path& osuHashPath, storyboard::Storyboard& outSb,
                               std::unordered_map<std::string, std::filesystem::path>& outFileMap) {
    // osu! lazer stores beatmap assets at `<lazerRoot>/files/<h[0]>/<h[0..1]>/<sha256>`.
    const auto p1 = osuHashPath.parent_path();
    const auto p2 = p1.parent_path();
    const auto filesDir = p2.parent_path();
    const auto lazerRoot = filesDir.parent_path();
    if (lazerRoot.empty() ||
        sources::text::toLowerAscii(sources::text::toUtf8(filesDir.filename())) != "files" ||
        !sources::isOsuLazerRoot(lazerRoot)) {
        return false;
    }
    const std::string targetHash = sources::text::toLowerAscii(sources::text::toUtf8(osuHashPath.filename()));
    if (targetHash.size() < 4) {
        return false;
    }

    constexpr std::uintmax_t kMaxRealmBytes = 512ull * 1024 * 1024;
    constexpr std::uintmax_t kMaxSbTextBytes = 128ull * 1024 * 1024;
    const std::filesystem::path realmPath = lazerRoot / "client.realm";
    std::error_code ec;
    const std::uintmax_t realmSize = std::filesystem::file_size(realmPath, ec);
    if (ec || realmSize == 0 || realmSize > kMaxRealmBytes) {
        return false;
    }
    std::ifstream in(realmPath, std::ios::binary);
    if (!in) {
        return false;
    }
    std::vector<std::uint8_t> realmBytes(static_cast<std::size_t>(realmSize));
    if (!in.read(reinterpret_cast<char*>(realmBytes.data()),
                 static_cast<std::streamsize>(realmBytes.size()))) {
        return false;
    }
    const auto setsRes = sources::parseOsuLazerRealmBytes(realmBytes);
    if (!setsRes) {
        return false;
    }

    for (const auto& set : *setsRes) {
        bool matchesSet = false;
        for (const auto& [rel, hash] : set.files) {
            if (sources::text::toLowerAscii(hash) == targetHash) {
                matchesSet = true;
                break;
            }
        }
        if (!matchesSet) {
            continue;
        }
        std::vector<std::filesystem::path> osbPaths;
        for (const auto& [rel, hash] : set.files) {
            if (hash.size() < 2) {
                continue;
            }
            const std::string hLow = sources::text::toLowerAscii(hash);
            const std::filesystem::path realPath =
                lazerRoot / "files" / hLow.substr(0, 1) / hLow.substr(0, 2) / hLow;
            const std::string key = normalizeLazerRelKey(rel);
            if (!key.empty()) {
                outFileMap.emplace(key, realPath);
                if (key.ends_with(".osb")) {
                    osbPaths.push_back(realPath);
                }
            }
        }

        std::string osuText;
        (void)readTextFile(osuHashPath, kMaxSbTextBytes, osuText);
        std::string osbText;
        for (const auto& osbPath : osbPaths) {
            std::string chunk;
            if (readTextFile(osbPath, kMaxSbTextBytes, chunk)) {
                if (!osbText.empty()) {
                    osbText.push_back('\n');
                }
                osbText.append(chunk);
            }
        }
        outSb = storyboard::parseStoryboardText(osuText, osbText);
        return true;
    }
    return false;
}

std::filesystem::path
resolveSpriteFile(const std::filesystem::path& folder,
                  const std::unordered_map<std::string, std::filesystem::path>& lazerFileMap,
                  const std::string& relPath) {
    if (!lazerFileMap.empty()) {
        const std::string key = normalizeLazerRelKey(relPath);
        if (key.empty()) {
            return {};
        }
        if (const auto it = lazerFileMap.find(key); it != lazerFileMap.end()) {
            return it->second;
        }
        static constexpr std::array<const char*, 4> kExts{".png", ".jpg", ".jpeg", ".bmp"};
        for (const char* ext : kExts) {
            if (const auto it = lazerFileMap.find(key + ext); it != lazerFileMap.end()) {
                return it->second;
            }
        }
        return {};
    }

    std::string_view clean(relPath);
    while (!clean.empty() && (clean.front() == '/' || clean.front() == '\\')) {
        clean.remove_prefix(1);
    }
    if (clean.empty()) {
        return {};
    }
    const std::filesystem::path base =
        folder / std::filesystem::path(std::u8string(clean.begin(), clean.end()));
    std::error_code ec;
    if (std::filesystem::is_regular_file(base, ec)) {
        return base;
    }
    // osu! allows omitting the image extension in .osu/.osb sprite paths.
    static constexpr std::array<const char*, 4> kExts{".png", ".jpg", ".jpeg", ".bmp"};
    for (const char* ext : kExts) {
        auto candidate = base;
        candidate += ext;
        if (std::filesystem::is_regular_file(candidate, ec)) {
            return candidate;
        }
    }
    return {};
}

QPointF originFraction(storyboard::Origin origin) noexcept {
    switch (origin) {
    case storyboard::Origin::TopLeft:
        return {0.0, 0.0};
    case storyboard::Origin::TopCentre:
        return {0.5, 0.0};
    case storyboard::Origin::TopRight:
        return {1.0, 0.0};
    case storyboard::Origin::CentreLeft:
        return {0.0, 0.5};
    case storyboard::Origin::Centre:
        return {0.5, 0.5};
    case storyboard::Origin::CentreRight:
        return {1.0, 0.5};
    case storyboard::Origin::BottomLeft:
        return {0.0, 1.0};
    case storyboard::Origin::BottomCentre:
        return {0.5, 1.0};
    case storyboard::Origin::BottomRight:
        return {1.0, 1.0};
    }
    return {0.5, 0.5};
}

} // namespace

StoryboardBackdrop::StoryboardBackdrop(QQuickItem* parent)
    : QQuickItem(parent) {
    initOpusStoryboardShaders();
    setFlag(ItemHasContents, true);
    setClip(true);
}

StoryboardBackdrop::~StoryboardBackdrop() {
    ++m_generation;
    if (m_cancel) {
        m_cancel->store(true, std::memory_order_relaxed);
    }
}

void StoryboardBackdrop::setSource(const QString& source) {
    if (source == m_source) {
        return;
    }
    m_source = source;
    emit sourceChanged();
    reloadAsync();
}

void StoryboardBackdrop::setPosition(double seconds) {
    if (std::abs(seconds - m_position) < 1e-4) {
        return;
    }
    m_position = seconds;
    emit positionChanged();
    if (m_active && !m_storyboard.empty()) {
        evaluateCurrent();
    }
}

void StoryboardBackdrop::setActive(bool active) {
    if (active == m_active) {
        return;
    }
    m_active = active;
    emit activeChanged();
    if (!m_active) {
        clearLoaded();
    } else if (!m_source.isEmpty()) {
        reloadAsync();
    }
}

void StoryboardBackdrop::clearLoaded() {
    ++m_generation;
    if (m_cancel) {
        m_cancel->store(true, std::memory_order_relaxed);
    }
    const bool prevHides = m_storyboard.hidesBackground;
    m_storyboard = {};
    m_assets.clear();
    m_spriteTextures.clear();
    m_animFrameTexIds.clear();
    m_states.clear();
    m_decodeQueue.clear();
    m_inFlightDecodes = 0;
    m_loadedGpuBytes = 0;
    m_useSeq = 0;
    m_protectedSeq = 0;
    m_lastPrefetchMs = -1e9;
    m_pendingUploads.clear();
    m_pendingEvictions.clear();
    m_resetTextures = true;
    m_contextRecoveryQueued = false;
    if (m_loaded) {
        m_loaded = false;
        emit loadedChanged();
    }
    if (prevHides) {
        emit hidesBeatmapBackgroundChanged();
    }
    if (m_hasSprites) {
        m_hasSprites = false;
        emit hasSpritesChanged();
    }
    update();
}

int StoryboardBackdrop::resolveTextureId(std::size_t spriteIndex, int frameIndex) const noexcept {
    if (spriteIndex >= m_spriteTextures.size()) {
        return -1;
    }
    const SpriteTextureRef& ref = m_spriteTextures[spriteIndex];
    if (ref.animCount > 0) {
        if (frameIndex < 0 || frameIndex >= static_cast<int>(ref.animCount)) {
            return -1;
        }
        return m_animFrameTexIds[ref.animOffset + static_cast<std::size_t>(frameIndex)];
    }
    return ref.staticTexId;
}

void StoryboardBackdrop::reloadAsync() {
    clearLoaded();
    if (!m_active || m_source.isEmpty()) {
        return;
    }
    const std::uint64_t gen = ++m_generation;
    auto cancel = std::make_shared<std::atomic_bool>(false);
    m_cancel = cancel;
    const std::filesystem::path fsPath(m_source.toStdWString());
    const QPointer<StoryboardBackdrop> guard(this);

    QThreadPool::globalInstance()->start([guard, fsPath, gen, cancel] {
        storyboard::Storyboard loadedSb;
        std::unordered_map<std::string, std::filesystem::path> lazerFileMap;
        if (!tryLoadOsuLazerStoryboard(fsPath, loadedSb, lazerFileMap)) {
            auto parsed = storyboard::loadStoryboardFile(fsPath);
            if (!parsed) {
                return;
            }
            loadedSb = std::move(*parsed);
        }
        if (loadedSb.empty() || cancel->load(std::memory_order_relaxed)) {
            return;
        }

        // Pre-filter Fail layer and stable-sort into exact draw order once on the worker thread so
        // real-time 60-240 Hz evaluation takes a single linear pass with zero string work.
        auto& rawSprites = loadedSb.sprites;
        rawSprites.erase(
            std::remove_if(rawSprites.begin(), rawSprites.end(),
                           [](const storyboard::Sprite& s) { return s.layer == storyboard::Layer::Fail; }),
            rawSprites.end());
        std::stable_sort(rawSprites.begin(), rawSprites.end(),
                         [](const storyboard::Sprite& a, const storyboard::Sprite& b) {
                             return layerRank(a.layer) < layerRank(b.layer);
                         });

        // Index all referenced assets by reading ONLY lightweight image headers (no pixel decode yet!).
        // Actual full-resolution pixel decoding streams on demand around the playback cursor so even
        // 1-2 GB showcase storyboards keep 100% of scenes at native resolution without OOM.
        const std::filesystem::path folder = fsPath.parent_path();
        std::vector<SpriteAsset> assets;
        std::unordered_map<std::string, int> keyToTexId;

        auto indexPath = [&](const std::string& relPath) -> int {
            const std::string key = normalizePathKey(relPath);
            if (const auto it = keyToTexId.find(key); it != keyToTexId.end()) {
                return it->second;
            }
            if (assets.size() >= kMaxTextures) {
                keyToTexId.emplace(key, -1);
                return -1;
            }
            const auto resolved = resolveSpriteFile(folder, lazerFileMap, relPath);
            if (resolved.empty()) {
                keyToTexId.emplace(key, -1);
                return -1;
            }
            QImageReader reader(QString::fromStdWString(resolved.wstring()));
            reader.setDecideFormatFromContent(true);
            reader.setAutoTransform(true);
            const QSize orig = reader.size();
            const QSizeF logical =
                (orig.isValid() && orig.width() > 0 && orig.height() > 0) ? QSizeF(orig) : QSizeF(0.0, 0.0);
            const int texId = static_cast<int>(assets.size());
            assets.push_back(SpriteAsset{resolved, logical, AssetState::Unloaded, 0, 0});
            keyToTexId.emplace(key, texId);
            return texId;
        };

        std::vector<storyboard::Sprite> keptSprites;
        keptSprites.reserve(rawSprites.size());
        std::vector<SpriteTextureRef> spriteTextures;
        spriteTextures.reserve(rawSprites.size());
        std::vector<int> animFrameTexIds;

        for (storyboard::Sprite& s : rawSprites) {
            if (cancel->load(std::memory_order_relaxed)) {
                return;
            }
            if (s.isAnimation && s.frameCount > 1) {
                const int cappedFrames = std::min(s.frameCount, kMaxAnimFrames);
                const auto offset = static_cast<std::uint32_t>(animFrameTexIds.size());
                bool anyFound = false;
                for (int f = 0; f < cappedFrames; ++f) {
                    const int id = indexPath(storyboard::animationFramePath(s.filePath, f));
                    animFrameTexIds.push_back(id);
                    if (id >= 0) {
                        anyFound = true;
                    }
                }
                if (anyFound) {
                    spriteTextures.push_back(
                        SpriteTextureRef{-1, offset, static_cast<std::uint16_t>(cappedFrames)});
                    keptSprites.push_back(std::move(s));
                } else {
                    animFrameTexIds.resize(offset);
                }
            } else {
                const int id = indexPath(s.filePath);
                if (id >= 0) {
                    spriteTextures.push_back(SpriteTextureRef{id, 0, 0});
                    keptSprites.push_back(std::move(s));
                }
            }
        }

        if (assets.empty() || keptSprites.empty() || cancel->load(std::memory_order_relaxed) || !guard) {
            return;
        }
        loadedSb.sprites = std::move(keptSprites);

        QMetaObject::invokeMethod(
            guard.data(),
            [guard, gen, sb = std::move(loadedSb), assets = std::move(assets),
             texRefs = std::move(spriteTextures), animIds = std::move(animFrameTexIds)]() mutable {
                if (!guard || guard->m_generation != gen || !guard->m_active) {
                    return;
                }
                const bool prevHides = guard->m_storyboard.hidesBackground;
                guard->m_storyboard = std::move(sb);
                guard->m_assets = std::move(assets);
                guard->m_spriteTextures = std::move(texRefs);
                guard->m_animFrameTexIds = std::move(animIds);
                guard->m_resetTextures = true;
                guard->m_lastPrefetchMs = -1e9;
                const bool nowLoaded = guard->m_active && !guard->m_storyboard.empty();
                if (nowLoaded != guard->m_loaded) {
                    guard->m_loaded = nowLoaded;
                    emit guard->loadedChanged();
                }
                if (guard->m_storyboard.hidesBackground != prevHides) {
                    emit guard->hidesBeatmapBackgroundChanged();
                }
                guard->evaluateCurrent();
                guard->schedulePrefetch(/*forceWindowSweep=*/true);
            },
            Qt::QueuedConnection);
    });
}

void StoryboardBackdrop::evaluateCurrent() {
    storyboard::evaluateStoryboardIndexed(m_storyboard, m_position * 1000.0, m_states);
    bool anyVisible = false;
    for (const storyboard::SpriteState& st : m_states) {
        if (resolveTextureId(st.spriteIndex, st.frameIndex) >= 0) {
            anyVisible = true;
            break;
        }
    }
    if (anyVisible != m_hasSprites) {
        m_hasSprites = anyVisible;
        emit hasSpritesChanged();
    }
    schedulePrefetch(/*forceWindowSweep=*/false);
    update();
}

void StoryboardBackdrop::schedulePrefetch(bool forceWindowSweep) {
    if (m_assets.empty() || m_storyboard.sprites.empty()) {
        return;
    }

    const double nowMs = m_position * 1000.0;
    const bool doSweep = forceWindowSweep || std::abs(nowMs - m_lastPrefetchMs) >= kPrefetchSweepIntervalMs;

    if (doSweep) {
        m_lastPrefetchMs = nowMs;
        // Any asset touched in this sweep gets seq >= m_protectedSeq and will not be evicted.
        m_protectedSeq = ++m_useSeq;
    }

    // 1. High priority: every texture visible right now on screen.
    const std::uint64_t nowSeq = ++m_useSeq;
    for (const storyboard::SpriteState& st : m_states) {
        const int texId = resolveTextureId(st.spriteIndex, st.frameIndex);
        if (texId < 0 || static_cast<std::size_t>(texId) >= m_assets.size()) {
            continue;
        }
        SpriteAsset& asset = m_assets[static_cast<std::size_t>(texId)];
        asset.lastUsedSeq = nowSeq;
        if (asset.state == AssetState::Unloaded) {
            queueAssetLoad(texId, /*highPriority=*/true);
        }
    }

    // 2. Lookahead sweep: prefetch textures appearing in [now - 0.4s, now + 4.5s].
    if (doSweep) {
        const double winStart = nowMs - kPrefetchBehindMs;
        const double winEnd = nowMs + kPrefetchAheadMs;
        const std::size_t spriteCount = m_storyboard.sprites.size();
        for (std::size_t i = 0; i < spriteCount; ++i) {
            const storyboard::Sprite& s = m_storyboard.sprites[i];
            if (s.maxTimeMs < winStart || s.minTimeMs > winEnd) {
                continue;
            }
            const SpriteTextureRef& ref = m_spriteTextures[i];
            if (ref.animCount > 0) {
                // Only prefetch animation frames actually played inside the lookahead window.
                const double relStart = std::max(0.0, winStart - s.minTimeMs);
                const double relEnd = std::max(relStart, std::min(winEnd, s.maxTimeMs) - s.minTimeMs);
                const int f0 = static_cast<int>(std::floor(relStart / s.frameDelayMs));
                const int f1 = static_cast<int>(std::floor(relEnd / s.frameDelayMs));
                const int maxF = static_cast<int>(ref.animCount);
                const int span = std::min(maxF, f1 - f0 + 1);
                for (int k = 0; k < span; ++k) {
                    int fi = f0 + k;
                    if (s.loopType == storyboard::LoopType::LoopOnce) {
                        fi = std::clamp(fi, 0, maxF - 1);
                    } else {
                        fi = ((fi % maxF) + maxF) % maxF;
                    }
                    const int texId = m_animFrameTexIds[ref.animOffset + static_cast<std::size_t>(fi)];
                    if (texId < 0 || static_cast<std::size_t>(texId) >= m_assets.size()) {
                        continue;
                    }
                    SpriteAsset& asset = m_assets[static_cast<std::size_t>(texId)];
                    asset.lastUsedSeq = nowSeq;
                    if (asset.state == AssetState::Unloaded) {
                        queueAssetLoad(texId, /*highPriority=*/false);
                    }
                }
            } else if (ref.staticTexId >= 0 && static_cast<std::size_t>(ref.staticTexId) < m_assets.size()) {
                SpriteAsset& asset = m_assets[static_cast<std::size_t>(ref.staticTexId)];
                asset.lastUsedSeq = nowSeq;
                if (asset.state == AssetState::Unloaded) {
                    queueAssetLoad(ref.staticTexId, /*highPriority=*/false);
                }
            }
        }
    }

    drainDecodeQueue();
}

void StoryboardBackdrop::queueAssetLoad(int texId, bool highPriority) {
    if (texId < 0 || static_cast<std::size_t>(texId) >= m_assets.size()) {
        return;
    }
    SpriteAsset& asset = m_assets[static_cast<std::size_t>(texId)];
    if (asset.state != AssetState::Unloaded) {
        return;
    }
    asset.state = AssetState::Queued;
    if (highPriority) {
        m_decodeQueue.push_front(texId);
    } else {
        m_decodeQueue.push_back(texId);
    }
}

void StoryboardBackdrop::drainDecodeQueue() {
    while (m_inFlightDecodes < kMaxInFlightDecodes && !m_decodeQueue.empty()) {
        const int texId = m_decodeQueue.front();
        m_decodeQueue.pop_front();
        if (texId < 0 || static_cast<std::size_t>(texId) >= m_assets.size()) {
            continue;
        }
        SpriteAsset& asset = m_assets[static_cast<std::size_t>(texId)];
        if (asset.state != AssetState::Queued) {
            continue;
        }
        asset.state = AssetState::Loading;
        ++m_inFlightDecodes;

        const std::uint64_t gen = m_generation;
        const auto cancel = m_cancel;
        const std::filesystem::path filePath = asset.filePath;
        const QPointer<StoryboardBackdrop> guard(this);

        QThreadPool::globalInstance()->start([guard, gen, cancel, texId, filePath] {
            if ((cancel && cancel->load(std::memory_order_relaxed)) || !guard) {
                return;
            }
            QImageReader reader(QString::fromStdWString(filePath.wstring()));
            reader.setDecideFormatFromContent(true);
            reader.setAutoTransform(true);
            const QSize orig = reader.size();
            QImage img = reader.read();
            QSizeF logical =
                (orig.isValid() && orig.width() > 0 && orig.height() > 0) ? QSizeF(orig) : QSizeF(img.size());
            if (!img.isNull()) {
                // Keep 1:1 native pixel resolution up to 2560×1440 (matches osu! in-game sharpness);
                // only smoothly downscale extreme 4K+ textures so VRAM stays predictable.
                if (img.width() > kMaxTextureEdgeW || img.height() > kMaxTextureEdgeH) {
                    img = img.scaled(kMaxTextureEdgeW, kMaxTextureEdgeH, Qt::KeepAspectRatio,
                                     Qt::SmoothTransformation);
                }
                if (img.format() != QImage::Format_RGBA8888_Premultiplied) {
                    img = img.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
                }
            }
            if ((cancel && cancel->load(std::memory_order_relaxed)) || !guard) {
                return;
            }
            QMetaObject::invokeMethod(
                guard.data(),
                [guard, gen, texId, img = std::move(img), logical]() mutable {
                    if (guard) {
                        guard->onAssetDecoded(gen, texId, std::move(img), logical);
                    }
                },
                Qt::QueuedConnection);
        });
    }
}

void StoryboardBackdrop::onAssetDecoded(std::uint64_t gen, int texId, QImage img, QSizeF origLogical) {
    if (gen != m_generation || !m_active) {
        return;
    }
    m_inFlightDecodes = std::max(0, m_inFlightDecodes - 1);
    if (texId < 0 || static_cast<std::size_t>(texId) >= m_assets.size()) {
        drainDecodeQueue();
        return;
    }

    SpriteAsset& asset = m_assets[static_cast<std::size_t>(texId)];
    if (img.isNull()) {
        asset.state = AssetState::Unloaded;
        drainDecodeQueue();
        return;
    }

    if ((asset.logicalSize.width() <= 0.0 || asset.logicalSize.height() <= 0.0) &&
        origLogical.width() > 0.0 && origLogical.height() > 0.0) {
        asset.logicalSize = origLogical;
    }

    const auto baseBytes = static_cast<std::size_t>(img.sizeInBytes());
    // Account for ~33% mipmap pyramid overhead in GPU memory.
    const std::size_t estGpuBytes = baseBytes + baseBytes / 3u;
    if (asset.state == AssetState::Uploaded) {
        m_loadedGpuBytes = m_loadedGpuBytes >= asset.gpuBytes ? (m_loadedGpuBytes - asset.gpuBytes) : 0;
    }
    asset.gpuBytes = estGpuBytes;
    asset.state = AssetState::Uploaded;
    m_loadedGpuBytes += estGpuBytes;
    m_pendingUploads[texId] = std::move(img);

    evictIfOverBudget();
    update();
    drainDecodeQueue();
}

void StoryboardBackdrop::evictIfOverBudget() {
    while (m_loadedGpuBytes > kActiveGpuBudgetBytes) {
        int victim = -1;
        std::uint64_t oldestSeq = std::numeric_limits<std::uint64_t>::max();
        for (std::size_t i = 0; i < m_assets.size(); ++i) {
            const SpriteAsset& a = m_assets[i];
            if (a.state != AssetState::Uploaded) {
                continue;
            }
            if (a.lastUsedSeq >= m_protectedSeq) {
                continue; // Active in current frame or 4.5 s lookahead window.
            }
            if (a.lastUsedSeq < oldestSeq) {
                oldestSeq = a.lastUsedSeq;
                victim = static_cast<int>(i);
            }
        }
        if (victim < 0) {
            break; // All resident textures are actively needed in the current window.
        }
        SpriteAsset& v = m_assets[static_cast<std::size_t>(victim)];
        m_loadedGpuBytes = m_loadedGpuBytes >= v.gpuBytes ? (m_loadedGpuBytes - v.gpuBytes) : 0;
        v.gpuBytes = 0;
        v.state = AssetState::Unloaded;
        m_pendingUploads.erase(victim);
        m_pendingEvictions.push_back(victim);
    }
}

void StoryboardBackdrop::recoverFromContextReset() {
    m_contextRecoveryQueued = false;
    if (!m_active || m_assets.empty()) {
        return;
    }
    m_pendingUploads.clear();
    m_pendingEvictions.clear();
    m_decodeQueue.clear();
    m_loadedGpuBytes = 0;
    for (SpriteAsset& a : m_assets) {
        if (a.state == AssetState::Uploaded || a.state == AssetState::Queued) {
            a.state = AssetState::Unloaded;
            a.gpuBytes = 0;
        }
    }
    schedulePrefetch(/*forceWindowSweep=*/true);
}

QSGNode* StoryboardBackdrop::updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData*) {
    auto* root = static_cast<StoryboardRootNode*>(oldNode);
    const QRectF bounds = boundingRect();
    if (!m_active || bounds.width() <= 0.0 || bounds.height() <= 0.0) {
        delete root;
        return nullptr;
    }
    const bool recreatedNode = (root == nullptr);
    if (recreatedNode) {
        root = new StoryboardRootNode();
    }

    // Detach pooled nodes without leaking them (StoryboardRootNode owns all pooled nodes and clipNode).
    root->detachAll();

    if (m_resetTextures || root->textures.size() != m_assets.size()) {
        root->pool.clear();
        root->textures.clear();
        root->textures.resize(m_assets.size());
        m_pendingEvictions.clear();
        m_resetTextures = false;
        if (recreatedNode && !m_assets.empty() && m_pendingUploads.empty() && !m_contextRecoveryQueued) {
            m_contextRecoveryQueued = true;
            const QPointer<StoryboardBackdrop> guard(this);
            QMetaObject::invokeMethod(
                this,
                [guard] {
                    if (guard) {
                        guard->recoverFromContextReset();
                    }
                },
                Qt::QueuedConnection);
        }
    }

    // Apply LRU GPU texture evictions safely (clear any pooled batch node referencing a freed texture).
    if (!m_pendingEvictions.empty()) {
        for (const int evictId : m_pendingEvictions) {
            if (evictId < 0 || static_cast<std::size_t>(evictId) >= root->textures.size()) {
                continue;
            }
            if (QSGTexture* deadTex = root->textures[static_cast<std::size_t>(evictId)].get()) {
                for (const auto& batchNode : root->pool) {
                    batchNode->clearTextureIf(deadTex);
                }
                root->textures[static_cast<std::size_t>(evictId)].reset();
            }
        }
        m_pendingEvictions.clear();
    }

    // Upload newly decoded full-resolution QImages to GPU and release CPU pixel buffers immediately.
    if (!m_pendingUploads.empty() && window() != nullptr) {
        for (auto& [texId, img] : m_pendingUploads) {
            if (texId < 0 || static_cast<std::size_t>(texId) >= root->textures.size() || img.isNull()) {
                continue;
            }
            const bool wantMips = img.width() > 1 && img.height() > 1;
            QQuickWindow::CreateTextureOptions opts = QQuickWindow::TextureHasAlphaChannel;
            if (wantMips) {
                opts |= QQuickWindow::TextureHasMipmaps;
            }
            std::unique_ptr<QSGTexture> created(window()->createTextureFromImage(img, opts));
            if (!created) {
                continue;
            }
            created->setFiltering(QSGTexture::Linear);
            if (wantMips) {
                created->setMipmapFiltering(QSGTexture::Linear);
            }
            created->setHorizontalWrapMode(QSGTexture::ClampToEdge);
            created->setVerticalWrapMode(QSGTexture::ClampToEdge);
            if (QSGTexture* oldTex = root->textures[static_cast<std::size_t>(texId)].get()) {
                for (const auto& batchNode : root->pool) {
                    batchNode->clearTextureIf(oldTex);
                }
            }
            root->textures[static_cast<std::size_t>(texId)] = std::move(created);
        }
        m_pendingUploads.clear();
    }

    if (m_states.empty() || window() == nullptr) {
        return root;
    }

    // osu! logical playfield is 640×480 centered horizontally; 16:9 widescreen fills -107..747.
    // Per osu! wiki General Rules, `WidescreenStoryboard: 0` clips sprites to the 4:3 playfield.
    const double scale = bounds.height() / 480.0;
    const double offsetX = (bounds.width() - 640.0 * scale) * 0.5;
    QSGNode* drawParent = root;
    if (!m_storyboard.widescreen && bounds.width() > 640.0 * scale + 1.0) {
        if (!root->clipNode) {
            root->clipNode = std::make_unique<QSGClipNode>();
            root->clipNode->setIsRectangular(true);
            root->clipNode->setFlag(QSGNode::OwnedByParent, false);
        }
        root->clipNode->setClipRect(QRectF(offsetX, 0.0, 640.0 * scale, bounds.height()));
        root->appendChildNode(root->clipNode.get());
        drawParent = root->clipNode.get();
    }

    std::size_t drawn = 0;
    std::size_t batchCount = 0;
    int currentTexId = -1;
    QSGTexture* currentTex = nullptr;
    root->scratchVertices.clear();

    auto flushBatch = [&] {
        if (currentTex == nullptr || root->scratchVertices.empty()) {
            root->scratchVertices.clear();
            return;
        }
        if (batchCount >= root->pool.size()) {
            root->pool.push_back(std::make_unique<StoryboardBatchNode>());
        }
        StoryboardBatchNode* node = root->pool[batchCount].get();
        node->updateBatch(currentTex, root->scratchVertices);
        drawParent->appendChildNode(node);
        ++batchCount;
        root->scratchVertices.clear();
    };

    for (const storyboard::SpriteState& st : m_states) {
        if (drawn >= kMaxDrawSpritesPerFrame) {
            break;
        }
        const int texId = resolveTextureId(st.spriteIndex, st.frameIndex);
        if (texId < 0 || static_cast<std::size_t>(texId) >= m_assets.size()) {
            continue;
        }
        const auto idx = static_cast<std::size_t>(texId);
        QSGTexture* tex = root->textures[idx].get();
        if (tex == nullptr) {
            continue; // Still decoding asynchronously on worker thread; will appear as soon as ready.
        }

        const QSizeF logicalSize = m_assets[idx].logicalSize;
        if (logicalSize.width() <= 0.0 || logicalSize.height() <= 0.0) {
            continue;
        }

        if (texId != currentTexId) {
            flushBatch();
            currentTexId = texId;
            currentTex = tex;
        }

        const QPointF anchor = originFraction(st.origin);
        const double w = logicalSize.width();
        const double h = logicalSize.height();
        const double sx = st.scaleX * scale * (st.flipH ? -1.0 : 1.0);
        const double sy = st.scaleY * scale * (st.flipV ? -1.0 : 1.0);
        const double lx0 = -anchor.x() * w * sx;
        const double lx1 = (1.0 - anchor.x()) * w * sx;
        const double ly0 = -anchor.y() * h * sy;
        const double ly1 = (1.0 - anchor.y()) * h * sy;
        const double tx = offsetX + st.x * scale;
        const double ty = st.y * scale;
        const double c = std::abs(st.rotationRad) > 1e-5 ? std::cos(st.rotationRad) : 1.0;
        const double s = std::abs(st.rotationRad) > 1e-5 ? std::sin(st.rotationRad) : 0.0;

        const QRectF uv = tex->normalizedTextureSubRect();
        const float u0 = static_cast<float>(uv.left());
        const float v0 = static_cast<float>(uv.top());
        const float u1 = static_cast<float>(uv.right());
        const float v1 = static_cast<float>(uv.bottom());

        const float op = static_cast<float>(st.opacity);
        const float cr = st.r * op;
        const float cg = st.g * op;
        const float cb = st.b * op;
        const float ca = st.additive ? 0.0f : op;

        root->scratchVertices.push_back(SpriteVertex{static_cast<float>(tx + c * lx0 - s * ly0),
                                                     static_cast<float>(ty + s * lx0 + c * ly0), u0, v0, cr,
                                                     cg, cb, ca});
        root->scratchVertices.push_back(SpriteVertex{static_cast<float>(tx + c * lx1 - s * ly0),
                                                     static_cast<float>(ty + s * lx1 + c * ly0), u1, v0, cr,
                                                     cg, cb, ca});
        root->scratchVertices.push_back(SpriteVertex{static_cast<float>(tx + c * lx1 - s * ly1),
                                                     static_cast<float>(ty + s * lx1 + c * ly1), u1, v1, cr,
                                                     cg, cb, ca});
        root->scratchVertices.push_back(SpriteVertex{static_cast<float>(tx + c * lx0 - s * ly1),
                                                     static_cast<float>(ty + s * lx0 + c * ly1), u0, v1, cr,
                                                     cg, cb, ca});
        ++drawn;
    }

    flushBatch();

    if (root->pool.size() > batchCount + kPoolShrinkThreshold) {
        root->pool.resize(batchCount + kPoolShrinkThreshold);
    }

    return root;
}

} // namespace opus::ui
