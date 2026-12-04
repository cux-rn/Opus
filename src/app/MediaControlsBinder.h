// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "platform/MediaControls.h"

#include <QtCore/QObject>
#include <QtCore/QPointer>

#include <memory>

class QQuickWindow;

namespace opus::ui {
class PlaybackController;
}

namespace opus::app {

/// Connects the PlaybackController to the system media controls (media keys, the volume
/// flyout's playback card). Starts after the window's first frame so it costs startup nothing;
/// covers are decoded off the UI thread; the timeline is refreshed at most once a second.
/// [thread: ui]
class MediaControlsBinder : public QObject {
    Q_OBJECT

public:
    MediaControlsBinder(QQuickWindow* window, ui::PlaybackController* playback, QObject* parent = nullptr);
    ~MediaControlsBinder() override;

private:
    void start();
    void trackChanged();
    void stateChanged();
    void positionChanged();

    QQuickWindow* m_window;
    QPointer<ui::PlaybackController> m_playback;
    std::unique_ptr<platform::MediaControls> m_controls;
    int m_coverRequest = 0;        ///< Drops covers that arrive after the song changed again.
    double m_lastTimeline = -10.0; ///< Position last sent to the system.
};

} // namespace opus::app
