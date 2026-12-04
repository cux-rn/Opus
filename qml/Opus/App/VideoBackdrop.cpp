// SPDX-License-Identifier: GPL-3.0-or-later
#include "VideoBackdrop.h"

#include "opus/render/VideoDecoder.h"

#include <QtCore/QMetaObject>
#include <QtQuick/QQuickWindow>
#include <QtQuick/QSGSimpleTextureNode>

#include <cmath>
#include <cstring>
#include <filesystem>

namespace opus::ui {

VideoBackdrop::VideoBackdrop(QQuickItem* parent)
    : QQuickItem(parent) {
    setFlag(ItemHasContents, true);
}

VideoBackdrop::~VideoBackdrop() {
    stopWorker();
}

void VideoBackdrop::setSource(const QString& source) {
    if (source == m_source) {
        return;
    }
    m_source = source;
    emit sourceChanged();
    {
        std::lock_guard lock(m_mutex);
        ++m_generation;
        m_workerSource = m_source;
        m_dirtySource = true;
        m_readyImage = {};
        m_imageDirty = true;
    }
    if (m_hasFrame) {
        m_hasFrame = false;
        emit hasFrameChanged();
    }
    update();
    if (m_active && !m_source.isEmpty()) {
        startWorkerIfNeeded();
    }
    notifyWorker();
}

void VideoBackdrop::setOffsetMs(int offsetMs) {
    if (offsetMs == m_offsetMs) {
        return;
    }
    m_offsetMs = offsetMs;
    emit offsetMsChanged();
    notifyWorker();
}

void VideoBackdrop::setPosition(double seconds) {
    if (std::abs(seconds - m_position) < 0.001) {
        return;
    }
    m_position = seconds;
    emit positionChanged();
    notifyWorker();
}

void VideoBackdrop::setActive(bool active) {
    if (active == m_active) {
        return;
    }
    m_active = active;
    emit activeChanged();
    if (m_active && !m_source.isEmpty()) {
        startWorkerIfNeeded();
    }
    {
        std::lock_guard lock(m_mutex);
        m_workerActive = m_active;
        if (!m_active) {
            ++m_generation;
            m_dirtySource = true;
            m_readyImage = {};
            m_imageDirty = true;
        }
    }
    if (!m_active && m_hasFrame) {
        m_hasFrame = false;
        emit hasFrameChanged();
        update();
    }
    notifyWorker();
}

void VideoBackdrop::startWorkerIfNeeded() {
    if (m_worker.joinable()) {
        return;
    }
    m_stop = false;
    m_worker = std::thread([this] { workerLoop(); });
}

void VideoBackdrop::stopWorker() {
    {
        std::lock_guard lock(m_mutex);
        m_stop = true;
    }
    m_cv.notify_all();
    if (m_worker.joinable()) {
        m_worker.join();
    }
}

void VideoBackdrop::notifyWorker() {
    if (!m_worker.joinable()) {
        return;
    }
    {
        std::lock_guard lock(m_mutex);
        m_workerActive = m_active;
        m_workerTargetSec = m_position - static_cast<double>(m_offsetMs) / 1000.0;
        m_dirtyPosition = true;
    }
    m_cv.notify_one();
}

void VideoBackdrop::workerLoop() {
    render::VideoDecoder decoder;
    render::VideoFrame frame;
    QString openPath;

    while (true) {
        QString wantPath;
        double targetSec = -1.0;
        bool active = false;
        bool reopen = false;
        std::uint64_t gen = 0;

        {
            std::unique_lock lock(m_mutex);
            m_cv.wait(lock, [this] { return m_stop || m_dirtySource || m_dirtyPosition; });
            if (m_stop) {
                break;
            }
            wantPath = m_workerSource;
            targetSec = m_workerTargetSec;
            active = m_workerActive;
            reopen = m_dirtySource;
            gen = m_generation;
            m_dirtySource = false;
            m_dirtyPosition = false;
        }

        if (!active || wantPath.isEmpty()) {
            if (decoder.isOpen()) {
                decoder.close();
                openPath.clear();
            }
            continue;
        }

        if (reopen || wantPath != openPath || !decoder.isOpen()) {
            decoder.close();
            openPath.clear();
            const std::filesystem::path fsPath(wantPath.toStdWString());
            if (decoder.open(fsPath, 1280, 720)) {
                openPath = wantPath;
            } else {
                QMetaObject::invokeMethod(
                    this, [this, gen] { onFrameDelivered(gen, false); }, Qt::QueuedConnection);
                continue;
            }
        }

        const double vidDuration = decoder.durationSeconds();
        if (targetSec < 0.0 || (vidDuration > 0.0 && targetSec > vidDuration + 0.15)) {
            // Audio is before the video's start offset or past its end: hide the video layer cleanly
            // (matches osu! behavior where finished intro videos yield cleanly to the storyboard).
            {
                std::lock_guard lock(m_mutex);
                if (gen == m_generation && !m_readyImage.isNull()) {
                    m_readyImage = {};
                    m_imageDirty = true;
                }
            }
            QMetaObject::invokeMethod(
                this, [this, gen] { onFrameDelivered(gen, false); }, Qt::QueuedConnection);
            continue;
        }

        if (decoder.decodeAt(targetSec, frame) && frame.width > 0 && frame.height > 0) {
            QImage img(frame.width, frame.height, QImage::Format_RGBA8888);
            const auto rowBytes = static_cast<std::size_t>(frame.width) * 4u;
            for (int y = 0; y < frame.height; ++y) {
                std::memcpy(img.scanLine(y), frame.rgba.data() + static_cast<std::size_t>(y) * rowBytes,
                            rowBytes);
            }
            {
                std::lock_guard lock(m_mutex);
                if (gen != m_generation) {
                    continue;
                }
                m_readyImage = std::move(img);
                m_imageDirty = true;
            }
            QMetaObject::invokeMethod(
                this, [this, gen] { onFrameDelivered(gen, true); }, Qt::QueuedConnection);
        }
    }
    decoder.close();
}

void VideoBackdrop::onFrameDelivered(std::uint64_t generation, bool valid) {
    {
        std::lock_guard lock(m_mutex);
        if (generation != m_generation) {
            return;
        }
    }
    if (m_hasFrame != valid) {
        m_hasFrame = valid;
        emit hasFrameChanged();
    }
    update();
}

QSGNode* VideoBackdrop::updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData*) {
    QImage img;
    bool dirty = false;
    {
        std::lock_guard lock(m_mutex);
        dirty = m_imageDirty;
        if (dirty) {
            img = m_readyImage;
            m_imageDirty = false;
        }
    }

    auto* node = static_cast<QSGSimpleTextureNode*>(oldNode);
    const QRectF bounds = boundingRect();
    if (bounds.width() <= 0.0 || bounds.height() <= 0.0) {
        delete node;
        return nullptr;
    }

    if (dirty) {
        if (img.isNull()) {
            delete node;
            return nullptr;
        }
        if (node == nullptr) {
            node = new QSGSimpleTextureNode();
            node->setOwnsTexture(true);
            node->setFiltering(QSGTexture::Linear);
        }
        if (window() != nullptr) {
            node->setTexture(window()->createTextureFromImage(img));
        }
    }

    if (node == nullptr || node->texture() == nullptr) {
        return node;
    }

    // Aspect-fill (PreserveAspectCrop) so the video fills the Now Playing stage cleanly.
    const QSize texSize = node->texture()->textureSize();
    if (texSize.width() > 0 && texSize.height() > 0) {
        const double itemAspect = bounds.width() / bounds.height();
        const double texAspect = static_cast<double>(texSize.width()) / static_cast<double>(texSize.height());
        QRectF srcRect(0.0, 0.0, texSize.width(), texSize.height());
        if (texAspect > itemAspect) {
            const double cropW = texSize.height() * itemAspect;
            srcRect.setX((texSize.width() - cropW) * 0.5);
            srcRect.setWidth(cropW);
        } else {
            const double cropH = texSize.width() / itemAspect;
            srcRect.setY((texSize.height() - cropH) * 0.5);
            srcRect.setHeight(cropH);
        }
        node->setSourceRect(srcRect);
    }
    node->setRect(bounds);
    return node;
}

} // namespace opus::ui
