// SPDX-License-Identifier: GPL-3.0-or-later
#include "TrayBinder.h"

#include "AppSettings.h"
#include "LanguageManager.h"
#include "PlaybackController.h"

#include <QtCore/QEvent>
#include <QtGui/QCursor>
#include <QtGui/QGuiApplication>
#include <QtQuick/QQuickWindow>

namespace opus::app {

TrayBinder::TrayBinder(QQuickWindow* window, ui::PlaybackController* playback, ui::AppSettings* settings,
                       ui::LanguageManager* language, QObject* parent)
    : QObject(parent)
    , m_window(window)
    , m_playback(playback)
    , m_settings(settings) {
    if (m_window == nullptr) {
        return;
    }

    platform::SystemTrayCallbacks cb;
    cb.onShowHide = [this] {
        if (m_window == nullptr) {
            return;
        }
        if (m_window->isVisible() && m_window->windowState() != Qt::WindowMinimized) {
            m_window->raise();
            m_window->requestActivate();
        } else {
            m_window->showNormal();
            m_window->raise();
            m_window->requestActivate();
        }
    };
    cb.onTogglePlay = [this] {
        if (m_playback != nullptr && m_playback->hasTrack()) {
            m_playback->togglePlay();
        }
    };
    cb.onPrevious = [this] {
        if (m_playback != nullptr && m_playback->hasTrack()) {
            m_playback->previous();
        }
    };
    cb.onNext = [this] {
        if (m_playback != nullptr && m_playback->hasTrack()) {
            m_playback->next();
        }
    };
    cb.onToggleDesktopLyrics = [this] {
        if (m_settings != nullptr) {
            m_settings->setDesktopLyricsOpen(!m_settings->desktopLyricsOpen());
        }
    };
    cb.onQuit = [this] {
        m_quitting = true;
        if (m_window != nullptr) {
            m_window->setProperty("_opusForceQuit", true);
            m_window->hide();
        }
        if (m_settings != nullptr) {
            m_settings->setDesktopLyricsOpen(false);
        }
        QCoreApplication::exit(0);
    };
    cb.onContextMenuRequested = [this](int /*physX*/, int /*physY*/) {
        if (m_settings != nullptr) {
            const QPoint pos = QCursor::pos();
            m_settings->openTrayMenu(pos.x(), pos.y());
        }
    };

    m_tray = platform::SystemTray::create(std::move(cb));
    m_window->installEventFilter(this);

    if (m_playback != nullptr) {
        connect(m_playback, &ui::PlaybackController::trackChanged, this, &TrayBinder::updateTooltip);
        connect(m_playback, &ui::PlaybackController::stateChanged, this, &TrayBinder::updateLabels);
    }
    if (language != nullptr) {
        connect(language, &ui::LanguageManager::languageChanged, this, &TrayBinder::updateLabels);
    }
    updateTooltip();
    updateLabels();
}

bool TrayBinder::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_window && event->type() == QEvent::Close && !m_quitting &&
        !m_window->property("_opusForceQuit").toBool() && m_settings != nullptr &&
        !m_settings->askOnClose() && m_settings->closeToTray()) {
        event->ignore();
        m_window->hide();
        return true;
    }
    return QObject::eventFilter(watched, event);
}

void TrayBinder::updateTooltip() {
    if (!m_tray) {
        return;
    }
    if (m_playback != nullptr && m_playback->hasTrack()) {
        const QString tip =
            m_playback->artist().isEmpty()
                ? QStringLiteral("Opus · %1").arg(m_playback->title())
                : QStringLiteral("Opus · %1 — %2").arg(m_playback->title(), m_playback->artist());
        m_tray->setTooltip(tip);
    } else {
        m_tray->setTooltip(QStringLiteral("Opus"));
    }
}

void TrayBinder::updateLabels() {
    if (!m_tray) {
        return;
    }
    const bool playing = m_playback != nullptr && m_playback->playing();
    m_tray->setLabels({
        .showWindow = tr("Show Opus"),
        .playPause = playing ? tr("Pause") : tr("Play"),
        .previous = tr("Previous"),
        .next = tr("Next"),
        .desktopLyrics = tr("Desktop Lyrics"),
        .quit = tr("Quit"),
    });
}

} // namespace opus::app
