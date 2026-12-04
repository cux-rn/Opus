// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtCore/QObject>
#include <QtQml/qqmlregistration.h>

namespace opus::design {

/// Tracks whether the user is navigating with the keyboard, like the web's :focus-visible.
/// Focus rings show only while `keyboard` is true; any mouse or touch press turns it off.
/// [thread: ui]
class InputModality : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(bool keyboard READ keyboard NOTIFY keyboardChanged)

public:
    explicit InputModality(QObject* parent = nullptr);

    [[nodiscard]] bool keyboard() const { return m_keyboard; }

signals:
    void keyboardChanged();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void setKeyboard(bool keyboard);

    bool m_keyboard = false;
};

} // namespace opus::design
