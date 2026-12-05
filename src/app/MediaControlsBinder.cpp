// SPDX-License-Identifier: GPL-3.0-or-later
#include "MediaControlsBinder.h"

#include "CoverImageProvider.h"
#include "PlaybackController.h"

#include <QtCore/QBuffer>
#include <QtCore/QByteArray>
#include <QtCore/QCoreApplication>
#include <QtCore/QThreadPool>
#include <QtCore/QTimer>
#include <QtQuick/QQuickWindow>

#include <cmath>

namespace opus::app {

namespace {
constexpr int kCoverPixels = 300; // what the flyout and lock screen show, with room for scaling
}

MediaControlsBinder::MediaControlsBinder(QQuickWindow* window, ui::PlaybackController* playback,
                                         QObject* parent)
    : QObject(parent)
    , m_window(window)
    , m_playback(playback) {
    // After the first frame: activating the WinRT service loads system libraries.
    connect(window, &QQuickWindow::frameSwapped, this, &MediaControlsBinder::start, Qt::SingleShotConnection);
}

MediaControlsBinder::~MediaControlsBinder() = default;

void MediaControlsBinder::start() {
    if (!m_playback) {
        return;
    }
    // Queued: frameSwapped is emitted from the render loop; build the service on the UI thread.
    QTimer::singleShot(0, this, [this] {
        m_controls = platform::MediaControls::create(m_window);
        if (!m_controls) {
            return;
        }
        auto* playback = m_playback.data();
        connect(m_controls.get(), &platform::MediaControls::playRequested, playback, [playback] {
            if (!playback->playing()) {
                playback->togglePlay();
            }
        });
        connect(m_controls.get(), &platform::MediaControls::pauseRequested, playback, [playback] {
            if (playback->playing()) {
                playback->togglePlay();
            }
        });
        connect(m_controls.get(), &platform::MediaControls::nextRequested, playback,
                &ui::PlaybackController::next);
        connect(m_controls.get(), &platform::MediaControls::previousRequested, playback,
                &ui::PlaybackController::previous);
        connect(m_controls.get(), &platform::MediaControls::seekRequested, playback,
                &ui::PlaybackController::seek);
        connect(playback, &ui::PlaybackController::trackChanged, this, &MediaControlsBinder::trackChanged);
        connect(playback, &ui::PlaybackController::stateChanged, this, &MediaControlsBinder::stateChanged);
        connect(playback, &ui::PlaybackController::positionChanged, this,
                &MediaControlsBinder::positionChanged);
        trackChanged();
        stateChanged();
    });
}

void MediaControlsBinder::trackChanged() {
    const ui::PlaybackController::Track* track = m_playback ? m_playback->currentTrack() : nullptr;
    if (!m_controls) {
        return;
    }
    const int request = ++m_coverRequest;
    if (track == nullptr) {
        m_controls->setTrack({}, {});
        m_controls->setCover({});
        return;
    }
    m_controls->setTrack(track->title, track->artist);
    if (track->artworkFile.isEmpty()) {
        m_controls->setCover({});
        m_lastTimeline = -10.0;
        return;
    }
    // The picture can be a 1920 x 1080 osu! background or embedded in the audio: decode AND
    // PNG-encode it on a worker thread so the UI thread never stalls during track transitions.
    QThreadPool::globalInstance()->start([request, file = track->artworkFile,
                                          embedded = track->artworkEmbedded,
                                          guard = QPointer<MediaControlsBinder>(this)] {
        const QImage cover = ui::CoverImageProvider::load(file, embedded, QSize(kCoverPixels, kCoverPixels));
        QByteArray png;
        if (!cover.isNull()) {
            QBuffer buffer(&png);
            buffer.open(QIODevice::WriteOnly);
            cover.save(&buffer, "PNG");
        }
        QMetaObject::invokeMethod(
            qApp,
            [guard, request, png = std::move(png)] {
                if (guard && request == guard->m_coverRequest && guard->m_controls) {
                    guard->m_controls->setCoverPng(png);
                }
            },
            Qt::QueuedConnection);
    });
    m_lastTimeline = -10.0;
}

void MediaControlsBinder::stateChanged() {
    if (!m_controls || !m_playback) {
        return;
    }
    m_controls->setPlaying(m_playback->hasTrack(), m_playback->playing());
    m_lastTimeline = -10.0;
    positionChanged();
}

void MediaControlsBinder::positionChanged() {
    if (!m_controls || !m_playback || !m_playback->hasTrack()) {
        return;
    }
    // Once a second is plenty for a progress bar the system animates itself; jumps go at once.
    const double position = m_playback->position();
    if (std::abs(position - m_lastTimeline) >= 1.0) {
        m_lastTimeline = position;
        m_controls->setTimeline(position, m_playback->duration());
    }
}

} // namespace opus::app
