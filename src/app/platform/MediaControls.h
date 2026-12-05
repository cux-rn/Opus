// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QObject>
#include <QtGui/QImage>

#include <memory>

class QWindow;

namespace opus::app::platform {

/// The operating system's now-playing integration (PRODUCT §3.12): media keys, and the card the
/// system shows for the playing song. Windows: System Media Transport Controls, which also fill
/// the media panel of the volume flyout and the lock screen.
/// [thread: ui] for every method; the signals arrive on the UI thread.
class MediaControls : public QObject {
    Q_OBJECT

public:
    /// nullptr when the platform has no such service or it cannot be reached.
    [[nodiscard]] static std::unique_ptr<MediaControls> create(QWindow* window);
    ~MediaControls() override = default;

    virtual void setTrack(const QString& title, const QString& artist) = 0;
    /// A null image clears the picture.
    virtual void setCover(const QImage& cover) = 0;
    /// Accepts pre-encoded PNG bytes prepared on a worker thread so the UI thread never encodes PNGs.
    virtual void setCoverPng(const QByteArray& png) {
        QImage img;
        if (!png.isEmpty()) {
            img.loadFromData(png, "PNG");
        }
        setCover(img);
    }
    virtual void setPlaying(bool hasTrack, bool playing) = 0;
    virtual void setTimeline(double positionSeconds, double durationSeconds) = 0;

signals:
    void playRequested();
    void pauseRequested();
    void nextRequested();
    void previousRequested();
    void seekRequested(double seconds);

protected:
    MediaControls() = default;
};

} // namespace opus::app::platform
