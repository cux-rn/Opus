// SPDX-License-Identifier: GPL-3.0-or-later
#include "UpdateChecker.h"

#include "AppSettings.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSettings>
#include <QtCore/QVersionNumber>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

namespace opus::ui {

namespace {

/// The project's repository: its newest published release is the update on offer.
constexpr auto kLatestReleaseUrl = "https://api.github.com/repos/cux-rn/Opus/releases/latest";
constexpr qint64 kCheckIntervalMs = 24LL * 60 * 60 * 1000;
constexpr int kTimeoutMs = 15000;

// Keys in settings.ini.
constexpr auto kAutoCheckKey = "updates/autoCheck";
constexpr auto kLastCheckKey = "updates/lastCheckMs";
constexpr auto kLatestVersionKey = "updates/latestVersion";
constexpr auto kLatestUrlKey = "updates/latestUrl";
constexpr auto kSkippedKey = "updates/skippedVersion";

QString normalizedVersion(QString version) {
    version = version.trimmed();
    if (version.startsWith(u'v') || version.startsWith(u'V')) {
        version.remove(0, 1);
    }
    return version;
}

QSettings openSettings() {
    return {AppSettings::filePath(), QSettings::IniFormat};
}

} // namespace

UpdateChecker::UpdateChecker(QObject* parent)
    : QObject(parent)
    , m_endpoint(QString::fromLatin1(kLatestReleaseUrl))
    , m_currentVersion(normalizedVersion(QCoreApplication::applicationVersion())) {
    // A newer release found on an earlier day stays on offer without asking GitHub again.
    const QSettings settings = openSettings();
    const QString version = settings.value(QLatin1String(kLatestVersionKey)).toString();
    const QUrl url = settings.value(QLatin1String(kLatestUrlKey)).toUrl();
    if (url.isValid() && isNewer(version, m_currentVersion)) {
        m_latest = {version, url, {}};
        m_state = QStringLiteral("available");
    }
}

std::optional<UpdateChecker::Release> UpdateChecker::parseRelease(const QByteArray& json) {
    const QJsonDocument doc = QJsonDocument::fromJson(json);
    if (!doc.isObject()) {
        return std::nullopt;
    }
    const QJsonObject release = doc.object();
    if (release.value(QLatin1String("draft")).toBool() ||
        release.value(QLatin1String("prerelease")).toBool()) {
        return std::nullopt;
    }
    const QString version = normalizedVersion(release.value(QLatin1String("tag_name")).toString());
    const QUrl url(release.value(QLatin1String("html_url")).toString());
    if (QVersionNumber::fromString(version).isNull() || !url.isValid() ||
        url.scheme() != QLatin1String("https")) {
        return std::nullopt;
    }
    return Release{version, url, release.value(QLatin1String("body")).toString()};
}

bool UpdateChecker::isNewer(const QString& candidate, const QString& current) {
    const QVersionNumber next = QVersionNumber::fromString(normalizedVersion(candidate));
    if (next.isNull()) {
        return false;
    }
    return QVersionNumber::compare(next, QVersionNumber::fromString(normalizedVersion(current))) > 0;
}

bool UpdateChecker::showNotice() const {
    return m_state == QLatin1String("available") &&
           openSettings().value(QLatin1String(kSkippedKey)).toString() != m_latest.version;
}

bool UpdateChecker::autoCheck() const {
    return openSettings().value(QLatin1String(kAutoCheckKey), true).toBool();
}

void UpdateChecker::setAutoCheck(bool enabled) {
    if (enabled == autoCheck()) {
        return;
    }
    openSettings().setValue(QLatin1String(kAutoCheckKey), enabled);
    emit autoCheckChanged();
    if (enabled) {
        checkIfDue();
    }
}

void UpdateChecker::checkNow() {
    start();
}

void UpdateChecker::checkIfDue() {
    if (!autoCheck()) {
        return;
    }
    const qint64 last = openSettings().value(QLatin1String(kLastCheckKey), 0).toLongLong();
    if (QDateTime::currentMSecsSinceEpoch() - last < kCheckIntervalMs) {
        return;
    }
    start();
}

void UpdateChecker::skipLatest() {
    if (m_latest.version.isEmpty()) {
        return;
    }
    openSettings().setValue(QLatin1String(kSkippedKey), m_latest.version);
    emit changed();
}

void UpdateChecker::setCurrentVersionForTests(const QString& version) {
    m_currentVersion = normalizedVersion(version);
    emit changed();
}

void UpdateChecker::start() {
    if (m_reply) {
        return; // already asking
    }
    m_network.setProxy(
        AppSettings::parseNetworkProxy(openSettings().value(QStringLiteral("net/proxyUrl")).toString()));
    QNetworkRequest request(m_endpoint);
    request.setRawHeader("User-Agent", "Opus/" + m_currentVersion.toUtf8());
    request.setRawHeader("Accept", "application/vnd.github+json");
    request.setTransferTimeout(kTimeoutMs);
    m_reply = m_network.get(request);
    connect(m_reply, &QNetworkReply::finished, this, [this, reply = m_reply.data()] { finish(reply); });
    setState(QStringLiteral("checking"));
}

void UpdateChecker::finish(QNetworkReply* reply) {
    reply->deleteLater();
    m_reply = nullptr;
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    // 404: the repository has no published release yet.
    if (reply->error() != QNetworkReply::NoError && status != 404) {
        setState(QStringLiteral("error"), reply->errorString());
        return;
    }
    QSettings settings = openSettings();
    settings.setValue(QLatin1String(kLastCheckKey), QDateTime::currentMSecsSinceEpoch());
    const std::optional<Release> release = status == 404 ? std::nullopt : parseRelease(reply->readAll());
    if (release && isNewer(release->version, m_currentVersion)) {
        m_latest = *release;
        settings.setValue(QLatin1String(kLatestVersionKey), m_latest.version);
        settings.setValue(QLatin1String(kLatestUrlKey), m_latest.url);
        setState(QStringLiteral("available"));
    } else {
        m_latest = {};
        settings.remove(QLatin1String(kLatestVersionKey));
        settings.remove(QLatin1String(kLatestUrlKey));
        setState(QStringLiteral("upToDate"));
    }
}

void UpdateChecker::setState(const QString& state, const QString& errorText) {
    m_state = state;
    m_errorText = errorText;
    emit changed();
}

} // namespace opus::ui
