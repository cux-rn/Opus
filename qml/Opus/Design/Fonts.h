// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtQml/qqmlregistration.h>

namespace opus::design {

/// Picks exactly one font family per text (DESIGN_SYSTEM §3.1).
///
/// Why one family: as soon as a text needs Qt's multi-font fallback, Qt asks the system for its
/// fallback list, which costs ~350 ms the first time on Windows. A single
/// family that covers the whole string never triggers that, and it also fixes Han glyph shapes:
/// a Japanese title is set in a Japanese face, a Chinese one in a Chinese face.
///
/// - UI text (translated strings) uses `uiFamily`, which follows the interface language.
/// - Content text (titles, artists, lyrics) uses `familyFor(text)`, chosen from the string itself.
/// [thread: ui]
class Fonts : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(QString uiFamily READ uiFamily NOTIFY changed)
    Q_PROPERTY(QString latinFamily READ latinFamily CONSTANT)

public:
    explicit Fonts(QObject* parent = nullptr);

    /// Interface language code ("en", "zh_CN", "ja"). Called before QML loads and on every switch.
    static void setLanguage(const QString& language);

    [[nodiscard]] QString uiFamily() const;
    [[nodiscard]] QString latinFamily() const;

    /// The family that covers `text` best: Inter for Latin, a Japanese face when there is kana, a
    /// Korean face for Hangul, and for Han-only text the CJK face matching the UI language.
    Q_INVOKABLE QString familyFor(const QString& text) const;
    /// The same, for C++ models that hand the family to their delegates as a role.
    [[nodiscard]] static QString familyForText(const QString& text);

signals:
    void changed();
};

} // namespace opus::design
