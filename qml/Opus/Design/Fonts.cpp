// SPDX-License-Identifier: GPL-3.0-or-later
#include "Fonts.h"

#include <QtCore/QPointer>

namespace opus::design {

namespace {

struct Faces {
    QString latin = QStringLiteral("Inter");
#if defined(Q_OS_WIN)
    QString chinese = QStringLiteral("Microsoft YaHei UI");
    QString japanese = QStringLiteral("Yu Gothic UI");
    QString korean = QStringLiteral("Malgun Gothic");
#elif defined(Q_OS_MACOS)
    QString chinese = QStringLiteral("PingFang SC");
    QString japanese = QStringLiteral("Hiragino Sans");
    QString korean = QStringLiteral("Apple SD Gothic Neo");
#else
    QString chinese = QStringLiteral("Noto Sans CJK SC");
    QString japanese = QStringLiteral("Noto Sans CJK JP");
    QString korean = QStringLiteral("Noto Sans CJK KR");
#endif
};

struct FontState {
    Faces faces;
    QString language = QStringLiteral("en");
    QPointer<Fonts> instance;
};

FontState& state() {
    static FontState s;
    return s;
}

bool isKana(char32_t c) {
    return (c >= 0x3040 && c <= 0x30FF) || (c >= 0x31F0 && c <= 0x31FF) || (c >= 0xFF66 && c <= 0xFF9F);
}
bool isHangul(char32_t c) {
    return (c >= 0xAC00 && c <= 0xD7AF) || (c >= 0x1100 && c <= 0x11FF) || (c >= 0x3130 && c <= 0x318F);
}
bool isHan(char32_t c) {
    return (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0x3400 && c <= 0x4DBF) || (c >= 0xF900 && c <= 0xFAFF) ||
           (c >= 0x20000 && c <= 0x2FA1F) || (c >= 0x3000 && c <= 0x303F) || (c >= 0xFF00 && c <= 0xFF65);
}

QString cjkForLanguage(const FontState& s) {
    return s.language == QLatin1String("ja") ? s.faces.japanese : s.faces.chinese;
}

} // namespace

Fonts::Fonts(QObject* parent)
    : QObject(parent) {
    state().instance = this;
}

void Fonts::setLanguage(const QString& language) {
    FontState& s = state();
    if (s.language == language) {
        return;
    }
    s.language = language;
    if (Fonts* fonts = s.instance) {
        emit fonts->changed();
    }
}

QString Fonts::uiFamily() const {
    const FontState& s = state();
    return s.language == QLatin1String("en") ? s.faces.latin : cjkForLanguage(s);
}

QString Fonts::latinFamily() const {
    return state().faces.latin;
}

QString Fonts::familyFor(const QString& text) const {
    return familyForText(text);
}

QString Fonts::familyForText(const QString& text) {
    const FontState& s = state();
    bool han = false;
    bool hangul = false;
    for (const char32_t c : text.toUcs4()) {
        if (c < 0x2E80) {
            continue;
        }
        if (isKana(c)) {
            return s.faces.japanese; // kana settles it: the string is Japanese
        }
        hangul = hangul || isHangul(c);
        han = han || isHan(c);
    }
    if (hangul) {
        return s.faces.korean;
    }
    if (han) {
        return cjkForLanguage(s);
    }
    return s.faces.latin;
}

} // namespace opus::design
