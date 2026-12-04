// SPDX-License-Identifier: GPL-3.0-or-later
#include "ListenBrainzScrobbler.h"

#include "AppSettings.h"
#include "PlaybackController.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>
#include <QtCore/QUrl>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <algorithm>
#include <cmath>

namespace opus::ui {

namespace {

constexpr std::size_t kMaxQueuedListens = 500;

QString defaultQueuePath() {
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) +
           QStringLiteral("/scrobble_queue.json");
}

QJsonObject buildTrackMetadataJson(const QString& title, const QString& artist, const QString& album,
                                   int durationMs) {
    QJsonObject meta;
    meta.insert(QStringLiteral("artist_name"), artist);
    meta.insert(QStringLiteral("track_name"), title);
    if (!album.isEmpty()) {
        meta.insert(QStringLiteral("release_name"), album);
    }
    QJsonObject info;
    info.insert(QStringLiteral("media_player"), QStringLiteral("Opus"));
    if (durationMs > 0) {
        info.insert(QStringLiteral("duration_ms"), durationMs);
    }
    meta.insert(QStringLiteral("additional_info"), info);
    return meta;
}

QByteArray buildPlayingNowBody(const QString& title, const QString& artist, const QString& album,
                               int durationMs) {
    QJsonObject item;
    item.insert(QStringLiteral("track_metadata"), buildTrackMetadataJson(title, artist, album, durationMs));
    QJsonObject root;
    root.insert(QStringLiteral("listen_type"), QStringLiteral("playing_now"));
    root.insert(QStringLiteral("payload"), QJsonArray{item});
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

QByteArray buildListensBody(const QString& listenType,
                            const std::vector<ListenBrainzScrobbler::QueuedListen>& listens) {
    QJsonArray payload;
    for (const auto& l : listens) {
        QJsonObject item;
        item.insert(QStringLiteral("listened_at"), static_cast<qint64>(l.listenedAt));
        item.insert(QStringLiteral("track_metadata"),
                    buildTrackMetadataJson(l.title, l.artist, l.album, l.durationMs));
        payload.append(item);
    }
    QJsonObject root;
    root.insert(QStringLiteral("listen_type"), listenType);
    root.insert(QStringLiteral("payload"), payload);
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

} // namespace

ListenBrainzScrobbler::ListenBrainzScrobbler(PlaybackController* playback, AppSettings* settings,
                                             QObject* parent)
    : QObject(parent)
    , m_playback(playback)
    , m_settings(settings)
    , m_nam(new QNetworkAccessManager(this))
    , m_queueFilePath(defaultQueuePath())
    , m_minTrackSeconds(30.0) {
    loadQueueFromDisk();
    syncFromSettings();

    if (m_settings) {
        connect(m_settings, &AppSettings::listenBrainzChanged, this,
                &ListenBrainzScrobbler::syncFromSettings);
        connect(m_settings, &AppSettings::networkProxyChanged, this,
                &ListenBrainzScrobbler::syncFromSettings);
    }
    if (m_playback) {
        connect(m_playback, &PlaybackController::trackChanged, this,
                &ListenBrainzScrobbler::handleAppTrackChanged);
        connect(m_playback, &PlaybackController::stateChanged, this,
                &ListenBrainzScrobbler::handleAppStateChanged);
    }
}

ListenBrainzScrobbler::ListenBrainzScrobbler(QString serverUrl, QString token, QString queueFilePath,
                                             double minTrackSeconds, QObject* parent)
    : QObject(parent)
    , m_nam(new QNetworkAccessManager(this))
    , m_enabled(true)
    , m_serverUrl(std::move(serverUrl))
    , m_token(std::move(token))
    , m_queueFilePath(std::move(queueFilePath))
    , m_minTrackSeconds(std::max(0.1, minTrackSeconds)) {
    while (m_serverUrl.endsWith(QLatin1Char('/'))) {
        m_serverUrl.chop(1);
    }
    loadQueueFromDisk();
}

ListenBrainzScrobbler::~ListenBrainzScrobbler() = default;

void ListenBrainzScrobbler::setEnabled(bool enabled) {
    m_enabled = enabled;
}

void ListenBrainzScrobbler::setToken(const QString& token) {
    m_token = token.trimmed();
}

void ListenBrainzScrobbler::setServerUrl(const QString& serverUrl) {
    m_serverUrl = serverUrl.trimmed();
    while (m_serverUrl.endsWith(QLatin1Char('/'))) {
        m_serverUrl.chop(1);
    }
    if (m_serverUrl.isEmpty()) {
        m_serverUrl = QStringLiteral("https://api.listenbrainz.org");
    }
}

void ListenBrainzScrobbler::setProxy(const QNetworkProxy& proxy) {
    if (m_nam != nullptr) {
        m_nam->setProxy(proxy);
    }
}

void ListenBrainzScrobbler::syncFromSettings() {
    if (!m_settings) {
        return;
    }
    m_enabled = m_settings->listenBrainzEnabled();
    m_token = m_settings->listenBrainzToken();
    setServerUrl(m_settings->listenBrainzServerUrl());
    setProxy(AppSettings::parseNetworkProxy(m_settings->networkProxyUrl()));
    if (m_enabled && !m_token.isEmpty() && !m_queue.empty()) {
        flushQueue();
    }
}

void ListenBrainzScrobbler::handleAppTrackChanged() {
    if (!m_playback || !m_playback->hasTrack()) {
        m_activeKey.clear();
        m_playingNowSent = false;
        m_scrobbled = false;
        return;
    }
    const QString key = m_playback->currentPath();
    if (key == m_activeKey) {
        return;
    }
    m_activeKey = key;
    m_activeTitle = m_playback->title().trimmed();
    m_activeArtist = m_playback->artist().trimmed();
    m_activeAlbum.clear();
    m_activeDuration = m_playback->duration();
    m_activeStartedAt = QDateTime::currentSecsSinceEpoch();
    m_playingNowSent = false;
    m_scrobbled = false;

    if (m_playback->playing()) {
        notifyTrackPlaying(m_activeTitle, m_activeArtist, m_activeAlbum, m_activeDuration);
    }
}

void ListenBrainzScrobbler::handleAppStateChanged() {
    if (!m_playback || !m_playback->hasTrack()) {
        return;
    }
    if (m_activeKey != m_playback->currentPath()) {
        handleAppTrackChanged();
    }
    if (m_activeDuration <= 0.0 && m_playback->duration() > 0.0) {
        m_activeDuration = m_playback->duration();
    }
    if (m_playback->playing() && !m_playingNowSent && !m_activeTitle.isEmpty() && !m_activeArtist.isEmpty()) {
        notifyTrackPlaying(m_activeTitle, m_activeArtist, m_activeAlbum, m_activeDuration);
    }
    notifyProgress(m_playback->position(), m_playback->playing());
}

void ListenBrainzScrobbler::notifyTrackPlaying(const QString& title, const QString& artist,
                                               const QString& album, double durationSeconds) {
    m_activeTitle = title.trimmed();
    m_activeArtist = artist.trimmed();
    m_activeAlbum = album.trimmed();
    m_activeDuration = std::max(0.0, durationSeconds);
    m_activeStartedAt = QDateTime::currentSecsSinceEpoch();
    m_scrobbled = false;
    m_playingNowSent = false;

    if (!m_enabled || m_token.isEmpty() || m_activeTitle.isEmpty() || m_activeArtist.isEmpty()) {
        return;
    }
    m_playingNowSent = true;
    const int durMs = static_cast<int>(std::llround(m_activeDuration * 1000.0));
    submitPayload(buildPlayingNowBody(m_activeTitle, m_activeArtist, m_activeAlbum, durMs),
                  QStringLiteral("playing_now"), {}, false);

    if (!m_queue.empty()) {
        flushQueue();
    }
}

void ListenBrainzScrobbler::notifyProgress(double positionSeconds, bool playing) {
    if (!playing || m_scrobbled || !m_enabled || m_token.isEmpty()) {
        return;
    }
    if (m_activeTitle.isEmpty() || m_activeArtist.isEmpty() || m_activeDuration < m_minTrackSeconds) {
        return;
    }
    // Official ListenBrainz rule: 50% of track duration OR 4 minutes (240 s), whichever comes first.
    const double threshold = std::min(m_activeDuration * 0.5, 240.0);
    if (positionSeconds < threshold) {
        return;
    }

    m_scrobbled = true;
    QueuedListen listen;
    listen.listenedAt = m_activeStartedAt > 0 ? m_activeStartedAt : QDateTime::currentSecsSinceEpoch();
    listen.title = m_activeTitle;
    listen.artist = m_activeArtist;
    listen.album = m_activeAlbum;
    listen.durationMs = static_cast<int>(std::llround(m_activeDuration * 1000.0));

    std::vector<QueuedListen> batch{listen};
    const QByteArray body = buildListensBody(QStringLiteral("single"), batch);
    submitPayload(body, QStringLiteral("single"), std::move(batch), false);
}

void ListenBrainzScrobbler::flushQueue() {
    if (m_flushing || !m_enabled || m_token.isEmpty() || m_queue.empty()) {
        return;
    }
    m_flushing = true;
    const std::vector<QueuedListen> batch = m_queue;
    submitPayload(buildListensBody(QStringLiteral("import"), batch), QStringLiteral("import"), batch, true);
}

QString ListenBrainzScrobbler::submitEndpoint() const {
    return m_serverUrl + QStringLiteral("/1/submit-listens");
}

void ListenBrainzScrobbler::submitPayload(const QByteArray& jsonBody, const QString& kind,
                                          std::vector<QueuedListen> fallbackListens, bool isBatchFlush) {
    if (m_nam == nullptr || !m_enabled || m_token.isEmpty()) {
        if (isBatchFlush) {
            m_flushing = false;
        }
        return;
    }

    QNetworkRequest req{QUrl{submitEndpoint()}};
    req.setHeader(QNetworkRequest::ContentTypeHeader, QByteArrayLiteral("application/json"));
    req.setRawHeader("Authorization", ("Token " + m_token).toUtf8());
    req.setRawHeader("User-Agent", QByteArrayLiteral("Opus/0.1 (GPL-3.0-or-later)"));
    req.setTransferTimeout(10000);

    QNetworkReply* reply = m_nam->post(req, jsonBody);
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, kind, fallbackListens = std::move(fallbackListens), isBatchFlush]() mutable {
                const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                const bool ok = reply->error() == QNetworkReply::NoError && status >= 200 && status < 300;
                reply->deleteLater();

                if (isBatchFlush) {
                    m_flushing = false;
                    if (ok) {
                        const std::size_t removeCount = std::min(fallbackListens.size(), m_queue.size());
                        m_queue.erase(m_queue.begin(),
                                      m_queue.begin() + static_cast<std::ptrdiff_t>(removeCount));
                        saveQueueToDisk();
                        emit pendingCountChanged();
                    }
                } else if (!ok && !fallbackListens.empty() && status != 400) {
                    for (auto& item : fallbackListens) {
                        m_queue.push_back(std::move(item));
                    }
                    if (m_queue.size() > kMaxQueuedListens) {
                        m_queue.erase(m_queue.begin(),
                                      m_queue.begin() +
                                          static_cast<std::ptrdiff_t>(m_queue.size() - kMaxQueuedListens));
                    }
                    saveQueueToDisk();
                    emit pendingCountChanged();
                }

                emit submissionFinished(ok, kind);
            });
}

void ListenBrainzScrobbler::loadQueueFromDisk() {
    m_queue.clear();
    if (m_queueFilePath.isEmpty()) {
        return;
    }
    QFile file(m_queueFilePath);
    if (!file.open(QIODevice::ReadOnly)) {
        return;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isArray()) {
        return;
    }
    for (const QJsonValue& val : doc.array()) {
        const QJsonObject obj = val.toObject();
        QueuedListen item;
        item.listenedAt = static_cast<std::int64_t>(obj.value(QStringLiteral("listened_at")).toInteger());
        item.title = obj.value(QStringLiteral("title")).toString();
        item.artist = obj.value(QStringLiteral("artist")).toString();
        item.album = obj.value(QStringLiteral("album")).toString();
        item.durationMs = obj.value(QStringLiteral("duration_ms")).toInt();
        if (item.listenedAt > 0 && !item.title.isEmpty() && !item.artist.isEmpty()) {
            m_queue.push_back(std::move(item));
        }
    }
}

void ListenBrainzScrobbler::saveQueueToDisk() const {
    if (m_queueFilePath.isEmpty()) {
        return;
    }
    const QFileInfo fi(m_queueFilePath);
    if (!fi.dir().exists()) {
        (void)fi.dir().mkpath(QStringLiteral("."));
    }
    QJsonArray arr;
    for (const QueuedListen& item : m_queue) {
        QJsonObject obj;
        obj.insert(QStringLiteral("listened_at"), static_cast<qint64>(item.listenedAt));
        obj.insert(QStringLiteral("title"), item.title);
        obj.insert(QStringLiteral("artist"), item.artist);
        obj.insert(QStringLiteral("album"), item.album);
        obj.insert(QStringLiteral("duration_ms"), item.durationMs);
        arr.append(obj);
    }
    QSaveFile out(m_queueFilePath);
    if (out.open(QIODevice::WriteOnly)) {
        out.write(QJsonDocument(arr).toJson(QJsonDocument::Compact));
        (void)out.commit();
    }
}

} // namespace opus::ui
