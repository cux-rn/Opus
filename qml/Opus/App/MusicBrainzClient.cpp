// SPDX-License-Identifier: GPL-3.0-or-later
#include "MusicBrainzClient.h"

#include "AppSettings.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QUrl>
#include <QtCore/QUrlQuery>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

namespace opus::ui {

namespace {

QString escapeLucenePhrase(QString value) {
    value.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    value.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    return value.trimmed();
}

QString formatArtistCredit(const QJsonArray& credits) {
    QString out;
    for (const QJsonValue& v : credits) {
        const QJsonObject obj = v.toObject();
        QString name = obj.value(QStringLiteral("name")).toString();
        if (name.isEmpty()) {
            name = obj.value(QStringLiteral("artist")).toObject().value(QStringLiteral("name")).toString();
        }
        out.append(name);
        out.append(obj.value(QStringLiteral("joinphrase")).toString());
    }
    return out.trimmed();
}

} // namespace

MusicBrainzClient::MusicBrainzClient(QObject* parent)
    : QObject(parent)
    , m_nam(new QNetworkAccessManager(this)) {}

MusicBrainzClient::~MusicBrainzClient() = default;

void MusicBrainzClient::setBaseUrlForTests(const QString& baseUrl) {
    m_baseUrl = baseUrl.trimmed();
    while (m_baseUrl.endsWith(QLatin1Char('/'))) {
        m_baseUrl.chop(1);
    }
    if (m_baseUrl.isEmpty()) {
        m_baseUrl = QStringLiteral("https://musicbrainz.org");
    }
}

void MusicBrainzClient::clear() {
    if (m_activeReply) {
        m_activeReply->abort();
        m_activeReply->deleteLater();
        m_activeReply.clear();
    }
    if (!m_searching && m_results.isEmpty() && m_error.isEmpty()) {
        return;
    }
    m_searching = false;
    m_results.clear();
    m_error.clear();
    emit stateChanged();
}

void MusicBrainzClient::lookupRecording(const QString& title, const QString& artist,
                                        const QString& proxyUrl) {
    const QString cleanedTitle = escapeLucenePhrase(title);
    const QString cleanedArtist = escapeLucenePhrase(artist);
    if (cleanedTitle.isEmpty() && cleanedArtist.isEmpty()) {
        return;
    }

    if (m_activeReply) {
        m_activeReply->abort();
        m_activeReply->deleteLater();
        m_activeReply.clear();
    }

    QString lucene;
    if (!cleanedTitle.isEmpty()) {
        lucene += QStringLiteral("recording:\"") + cleanedTitle + QLatin1Char('"');
    }
    if (!cleanedArtist.isEmpty()) {
        if (!lucene.isEmpty()) {
            lucene += QStringLiteral(" AND ");
        }
        lucene += QStringLiteral("artist:\"") + cleanedArtist + QLatin1Char('"');
    }

    QUrl url(m_baseUrl + QStringLiteral("/ws/2/recording/"));
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("query"), lucene);
    q.addQueryItem(QStringLiteral("fmt"), QStringLiteral("json"));
    q.addQueryItem(QStringLiteral("limit"), QStringLiteral("5"));
    url.setQuery(q);

    m_nam->setProxy(AppSettings::parseNetworkProxy(proxyUrl));

    QNetworkRequest req{url};
    req.setRawHeader("Accept", QByteArrayLiteral("application/json"));
    req.setRawHeader("User-Agent", QByteArrayLiteral("Opus/0.1 (https://github.com/cux-rn/Opus)"));
    req.setTransferTimeout(10000);

    m_searching = true;
    m_results.clear();
    m_error.clear();
    emit stateChanged();

    QNetworkReply* reply = m_nam->get(req);
    m_activeReply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        if (m_activeReply != reply) {
            reply->deleteLater();
            return;
        }
        m_activeReply.clear();
        m_searching = false;

        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool ok = reply->error() == QNetworkReply::NoError && status >= 200 && status < 300;
        const QByteArray payload = reply->readAll();
        const QString netErr = reply->errorString();
        reply->deleteLater();

        if (!ok) {
            m_error = status > 0 ? tr("MusicBrainz request failed (HTTP %1)").arg(status) : netErr;
            emit stateChanged();
            emit lookupFinished(false);
            return;
        }

        const QJsonDocument doc = QJsonDocument::fromJson(payload);
        const QJsonArray recordings = doc.object().value(QStringLiteral("recordings")).toArray();
        QVariantList parsed;
        parsed.reserve(recordings.size());
        for (const QJsonValue& val : recordings) {
            const QJsonObject rec = val.toObject();
            const QString recTitle = rec.value(QStringLiteral("title")).toString().trimmed();
            if (recTitle.isEmpty()) {
                continue;
            }
            const QString recArtist =
                formatArtistCredit(rec.value(QStringLiteral("artist-credit")).toArray());
            QString album;
            QString date;
            QString releaseId;
            const QJsonArray releases = rec.value(QStringLiteral("releases")).toArray();
            if (!releases.isEmpty()) {
                const QJsonObject rel = releases.first().toObject();
                album = rel.value(QStringLiteral("title")).toString().trimmed();
                date = rel.value(QStringLiteral("date")).toString().trimmed();
                releaseId = rel.value(QStringLiteral("id")).toString().trimmed();
            }
            const QString coverUrl = !releaseId.isEmpty()
                                         ? QStringLiteral("https://coverartarchive.org/release/") +
                                               releaseId + QStringLiteral("/front-500")
                                         : QString();
            parsed.append(QVariantMap{
                {QStringLiteral("title"), recTitle},
                {QStringLiteral("artist"), recArtist},
                {QStringLiteral("album"), album},
                {QStringLiteral("date"), date},
                {QStringLiteral("score"), rec.value(QStringLiteral("score")).toInt()},
                {QStringLiteral("recordingId"), rec.value(QStringLiteral("id")).toString()},
                {QStringLiteral("releaseId"), releaseId},
                {QStringLiteral("coverArtUrl"), coverUrl},
            });
        }
        m_results = std::move(parsed);
        if (m_results.isEmpty()) {
            m_error = tr("No matching recordings found on MusicBrainz.");
        }
        emit stateChanged();
        emit lookupFinished(true);
    });
}

} // namespace opus::ui
