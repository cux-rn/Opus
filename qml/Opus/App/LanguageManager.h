// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtCore/QObject>
#include <QtCore/QStringList>
#include <QtQml/qqmlregistration.h>

namespace opus::ui {

/// Chooses the interface language and switches it at runtime without a restart.
/// Codes: "system" (follow Windows), "en", "zh_CN", "ja". Source strings are English;
/// translations live in i18n/opus_<code>.ts and are compiled into the executable.
/// [thread: ui]
class LanguageManager : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(QString language READ language WRITE setLanguage NOTIFY languageChanged)
    Q_PROPERTY(QString effectiveLanguage READ effectiveLanguage NOTIFY languageChanged)
    Q_PROPERTY(QStringList languageCodes READ languageCodes CONSTANT)
    Q_PROPERTY(QStringList languageNames READ languageNames NOTIFY languageChanged)

public:
    explicit LanguageManager(QObject* parent = nullptr);

    /// Installs the translators for `code` before any QML is loaded.
    static void applyStartupLanguage(const QString& code);

    [[nodiscard]] QString language() const;
    void setLanguage(const QString& code);

    /// The language actually shown: "system" resolved to one of the supported codes.
    [[nodiscard]] QString effectiveLanguage() const;

    /// Selectable codes, "system" first; languageNames() holds their native names in the same order.
    [[nodiscard]] QStringList languageCodes() const;
    [[nodiscard]] QStringList languageNames() const;

signals:
    void languageChanged();
};

} // namespace opus::ui
