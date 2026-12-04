// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtCore/QString>
#include <QtGui/QImage>
#include <QtQml/qqmlregistration.h>
#include <QtQuick/QQuickItem>

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

namespace opus::ui {

/// Hardware-textured background video player synced to PlaybackController.position (with osu!
/// start offset support). All FFmpeg demuxing, decoding and RGBA conversion runs on a private
/// worker thread so the UI thread stays completely lock- and stall-free.
/// [thread: ui / render]
class VideoBackdrop : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QString source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(int offsetMs READ offsetMs WRITE setOffsetMs NOTIFY offsetMsChanged)
    Q_PROPERTY(double position READ position WRITE setPosition NOTIFY positionChanged)
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    Q_PROPERTY(bool hasFrame READ hasFrame NOTIFY hasFrameChanged)

public:
    explicit VideoBackdrop(QQuickItem* parent = nullptr);
    ~VideoBackdrop() override;

    [[nodiscard]] QString source() const { return m_source; }
    void setSource(const QString& source);

    [[nodiscard]] int offsetMs() const { return m_offsetMs; }
    void setOffsetMs(int offsetMs);

    [[nodiscard]] double position() const { return m_position; }
    void setPosition(double seconds);

    [[nodiscard]] bool active() const { return m_active; }
    void setActive(bool active);

    [[nodiscard]] bool hasFrame() const { return m_hasFrame; }

signals:
    void sourceChanged();
    void offsetMsChanged();
    void positionChanged();
    void activeChanged();
    void hasFrameChanged();

protected:
    QSGNode* updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData* data) override;

private:
    void startWorkerIfNeeded();
    void stopWorker();
    void notifyWorker();
    void workerLoop();
    void onFrameDelivered(std::uint64_t generation, bool valid);

    QString m_source;
    int m_offsetMs = 0;
    double m_position = 0.0;
    bool m_active = false;
    bool m_hasFrame = false;

    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::thread m_worker;
    bool m_stop = false;
    bool m_dirtySource = false;
    bool m_dirtyPosition = false;
    std::uint64_t m_generation = 0;
    QString m_workerSource;
    double m_workerTargetSec = -1.0;
    bool m_workerActive = false;

    QImage m_readyImage;
    bool m_imageDirty = false;
};

} // namespace opus::ui
