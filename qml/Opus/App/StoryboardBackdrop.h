// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/storyboard/Storyboard.h"

#include <QtCore/QSizeF>
#include <QtCore/QString>
#include <QtGui/QImage>
#include <QtQml/qqmlregistration.h>
#include <QtQuick/QQuickItem>

#include <atomic>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <unordered_map>
#include <vector>

namespace opus::ui {

/// GPU-accelerated osu! storyboard renderer (DESIGN_SYSTEM §9.5).
/// Parses `.osu` / `.osb` and reads sprite header dimensions asynchronously on a worker thread,
/// streams full-resolution sprite textures on demand with a lookahead window and bounded GPU LRU
/// cache (no forced 720p/540p crushing and no dropped scenes on 1-2 GB showcase storyboards),
/// evaluates active sprites in osu!'s 640×480 (16:9 widescreen-capable) logical coordinate space
/// on each display vsync frame, and draws them via batched custom GPU shaders with per-vertex RGB
/// tint, GPU mipmaps / trilinear filtering, and hardware additive blending (`P,A`).
/// [thread: ui / render]
class StoryboardBackdrop : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QString source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(double position READ position WRITE setPosition NOTIFY positionChanged)
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    Q_PROPERTY(bool loaded READ loaded NOTIFY loadedChanged)
    Q_PROPERTY(bool hasSprites READ hasSprites NOTIFY hasSpritesChanged)
    Q_PROPERTY(bool hidesBeatmapBackground READ hidesBeatmapBackground NOTIFY hidesBeatmapBackgroundChanged)

public:
    explicit StoryboardBackdrop(QQuickItem* parent = nullptr);
    ~StoryboardBackdrop() override;

    [[nodiscard]] QString source() const { return m_source; }
    void setSource(const QString& source);

    [[nodiscard]] double position() const { return m_position; }
    void setPosition(double seconds);

    [[nodiscard]] bool active() const { return m_active; }
    void setActive(bool active);

    [[nodiscard]] bool loaded() const { return m_loaded; }
    [[nodiscard]] bool hasSprites() const { return m_hasSprites; }
    [[nodiscard]] bool hidesBeatmapBackground() const { return m_storyboard.hidesBackground; }

signals:
    void sourceChanged();
    void positionChanged();
    void activeChanged();
    void loadedChanged();
    void hasSpritesChanged();
    void hidesBeatmapBackgroundChanged();

protected:
    QSGNode* updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData* data) override;

private:
    enum class AssetState : std::uint8_t {
        Unloaded,
        Queued,
        Loading,
        Uploaded,
    };

    struct SpriteAsset {
        std::filesystem::path filePath;
        QSizeF logicalSize;
        AssetState state = AssetState::Unloaded;
        std::size_t gpuBytes = 0;
        std::uint64_t lastUsedSeq = 0;
    };

    struct SpriteTextureRef {
        int staticTexId = -1;
        std::uint32_t animOffset = 0;
        std::uint16_t animCount = 0;
    };

    void reloadAsync();
    void clearLoaded();
    void evaluateCurrent();
    void schedulePrefetch(bool forceWindowSweep);
    void queueAssetLoad(int texId, bool highPriority);
    void drainDecodeQueue();
    void onAssetDecoded(std::uint64_t gen, int texId, QImage img, QSizeF origLogical);
    void evictIfOverBudget();
    void recoverFromContextReset();
    [[nodiscard]] int resolveTextureId(std::size_t spriteIndex, int frameIndex) const noexcept;

    QString m_source;
    double m_position = 0.0;
    bool m_active = false;
    bool m_loaded = false;
    bool m_hasSprites = false;

    std::uint64_t m_generation = 0;
    std::shared_ptr<std::atomic_bool> m_cancel;

    storyboard::Storyboard m_storyboard;
    std::vector<SpriteAsset> m_assets;
    std::vector<SpriteTextureRef> m_spriteTextures;
    std::vector<int> m_animFrameTexIds;
    std::vector<storyboard::SpriteState> m_states;

    std::deque<int> m_decodeQueue;
    int m_inFlightDecodes = 0;
    std::size_t m_loadedGpuBytes = 0;
    std::uint64_t m_useSeq = 0;
    std::uint64_t m_protectedSeq = 0;
    double m_lastPrefetchMs = -1e9;

    // Transferred from GUI thread to render thread inside updatePaintNode() while GUI thread is synced.
    std::unordered_map<int, QImage> m_pendingUploads;
    std::vector<int> m_pendingEvictions;
    bool m_resetTextures = false;
    bool m_contextRecoveryQueued = false;
};

} // namespace opus::ui
