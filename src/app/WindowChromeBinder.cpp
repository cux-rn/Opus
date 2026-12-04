// SPDX-License-Identifier: GPL-3.0-or-later
#include "WindowChromeBinder.h"

#include "platform/WindowChrome.h"

#include <QtGui/QColor>
#include <QtQuick/QQuickWindow>

namespace opus::app {

WindowChromeBinder::WindowChromeBinder(QQuickWindow* window, QObject* parent)
    : QObject(parent)
    , m_window(window)
    , m_dark(window, QStringLiteral("darkChrome"))
    , m_color(window, QStringLiteral("chromeColor"))
    , m_mica(window, QStringLiteral("micaChrome")) {
    m_dark.connectNotifySignal(this, SLOT(apply()));
    m_color.connectNotifySignal(this, SLOT(apply()));
    if (m_mica.isValid()) {
        m_mica.connectNotifySignal(this, SLOT(apply()));
    }
    if (window != nullptr) {
        if (window->metaObject()->indexOfSignal("nativeFullScreenRequested(bool,bool)") >= 0) {
            window->setProperty("nativeFullScreenHandled", true);
            connect(window, SIGNAL(nativeFullScreenRequested(bool, bool)), this,
                    SLOT(handleFullScreenRequest(bool, bool)));
        }
    }
    apply();
}

void WindowChromeBinder::apply() {
    platform::applyWindowChrome(m_window, m_dark.read().toBool(), m_color.read().value<QColor>(),
                                m_mica.isValid() && m_mica.read().toBool());
}

void WindowChromeBinder::handleFullScreenRequest(bool enter, bool restoreMaximized) {
    platform::setWindowFullScreen(m_window, enter, restoreMaximized);
    if (!enter) {
        apply();
    }
}

} // namespace opus::app
