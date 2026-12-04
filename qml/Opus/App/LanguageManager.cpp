// SPDX-License-Identifier: GPL-3.0-or-later
#include "LanguageManager.h"

#include "AppSettings.h"
#include "Fonts.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QLibraryInfo>
#include <QtCore/QLocale>
#include <QtCore/QTranslator>
#include <QtQml/QQmlEngine>

namespace opus::ui {

namespace {

const QStringList kSupported{QStringLiteral("en"), QStringLiteral("zh_CN"), QStringLiteral("ja")};

struct LanguageState {
    QString requested = QStringLiteral("system");
    QString effective = QStringLiteral("en");
    QTranslator* appTranslator = nullptr;
    QTranslator* qtTranslator = nullptr;
};

LanguageState& state() {
    static LanguageState s;
    return s;
}

QString resolve(const QString& code) {
    if (kSupported.contains(code)) {
        return code;
    }
    // "system" (or anything unknown): follow the Windows display language.
    const QStringList uiLanguages = QLocale::system().uiLanguages();
    for (const QString& tag : uiLanguages) {
        const QString lower = tag.toLower();
        if (lower.startsWith(QLatin1String("zh"))) {
            return QStringLiteral("zh_CN"); // only Simplified Chinese is translated so far
        }
        if (lower.startsWith(QLatin1String("ja"))) {
            return QStringLiteral("ja");
        }
        if (lower.startsWith(QLatin1String("en"))) {
            return QStringLiteral("en");
        }
    }
    return QStringLiteral("en");
}

void install(const QString& effective) {
    // Interface text is set in one face per language; see Fonts.h for why not a fallback chain.
    design::Fonts::setLanguage(effective);
    LanguageState& s = state();
    auto* app = QCoreApplication::instance();
    if (s.appTranslator == nullptr) {
        s.appTranslator = new QTranslator(app);
        s.qtTranslator = new QTranslator(app);
    }
    QCoreApplication::removeTranslator(s.appTranslator);
    QCoreApplication::removeTranslator(s.qtTranslator);

    s.effective = effective;
    QLocale::setDefault(QLocale(effective));
    // English is the source language, but its file still holds the plural forms ("1 song").
    if (s.appTranslator->load(QStringLiteral(":/i18n/opus_%1.qm").arg(effective))) {
        QCoreApplication::installTranslator(s.appTranslator);
    }
    if (effective == QLatin1String("en")) {
        return;
    }
    if (s.qtTranslator->load(QStringLiteral("qtbase_%1").arg(effective),
                             QLibraryInfo::path(QLibraryInfo::TranslationsPath))) {
        QCoreApplication::installTranslator(s.qtTranslator);
    }
}

} // namespace

LanguageManager::LanguageManager(QObject* parent)
    : QObject(parent) {}

void LanguageManager::applyStartupLanguage(const QString& code) {
    state().requested = code.isEmpty() ? QStringLiteral("system") : code;
    install(resolve(state().requested));
}

QString LanguageManager::language() const {
    return state().requested;
}

void LanguageManager::setLanguage(const QString& code) {
    const QString normalized = kSupported.contains(code) ? code : QStringLiteral("system");
    if (normalized == state().requested) {
        return;
    }
    state().requested = normalized;
    AppSettings::saveLanguage(normalized);
    install(resolve(normalized));
    if (QQmlEngine* engine = qmlEngine(this)) {
        engine->retranslate();
    }
    emit languageChanged();
}

QString LanguageManager::effectiveLanguage() const {
    return state().effective;
}

QStringList LanguageManager::languageCodes() const {
    return {QStringLiteral("system"), QStringLiteral("en"), QStringLiteral("zh_CN"), QStringLiteral("ja")};
}

QStringList LanguageManager::languageNames() const {
    // Native names are never translated, so people can always find their own language.
    return {tr("System"), QStringLiteral("English"), QStringLiteral("简体中文"), QStringLiteral("日本語")};
}

} // namespace opus::ui
