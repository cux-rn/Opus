// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtCore/QObject>
#include <QtQml/QQmlProperty>

class QQuickWindow;

namespace opus::app {

/// Keeps the native title bar in step with the theme. Reads `darkChrome` and `chromeColor` from
/// the root QML window and re-applies them whenever they change.
/// [thread: ui]
class WindowChromeBinder : public QObject {
    Q_OBJECT

public:
    explicit WindowChromeBinder(QQuickWindow* window, QObject* parent = nullptr);

private slots:
    void apply();
    void handleFullScreenRequest(bool enter, bool restoreMaximized);

private:
    QQuickWindow* m_window;
    QQmlProperty m_dark;
    QQmlProperty m_color;
    QQmlProperty m_mica;
};

} // namespace opus::app
