// SPDX-License-Identifier: GPL-3.0-or-later
#include "PodcastClient.h"

#include "AppSettings.h"

#include <QtCore/QRegularExpression>
#include <QtCore/QUrl>
#include <QtCore/QVariantMap>
#include <QtCore/QXmlStreamReader>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkProxy>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

namespace opus::ui {

namespace {

constexpr int kMaxEpisodes = 100;

bool isAudioEnclosure(const QString& url, const QString& mimeType) {
    if (!url.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) &&
        !url.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
        return false;
    }
    if (mimeType.startsWith(QLatin1String("audio/"), Qt::CaseInsensitive)) {
        return true;
    }
    const QString lower = QUrl(url).path().toLower();
    return lower.endsWith(QLatin1String(".mp3")) || lower.endsWith(QLatin1String(".m4a")) ||
           lower.endsWith(QLatin1String(".aac")) || lower.endsWith(QLatin1String(".ogg")) ||
           lower.endsWith(QLatin1String(".opus")) || lower.endsWith(QLatin1String(".flac")) ||
           lower.endsWith(QLatin1String(".wav"));
}

QString stripHtmlAndTrim(const QString& input) {
    static const QRegularExpression kTagRe(QStringLiteral("<[^>]*>"));
    static const QRegularExpression kWsRe(QStringLiteral("\\s+"));
    QString out = input;
    out.replace(kTagRe, QStringLiteral(" "));
    out.replace(kWsRe, QStringLiteral(" "));
    out = out.trimmed();
    if (out.size() > 180) {
        out = out.left(177).trimmed() + QStringLiteral("…");
    }
    return out;
}

QString compactPubDate(const QString& raw) {
    const QString trimmed = raw.trimmed();
    // Typical RFC 2822: "Mon, 15 Jan 2026 10:00:00 +0000" -> keep date portion cleanly.
    const QStringList parts = trimmed.split(u' ', Qt::SkipEmptyParts);
    if (parts.size() >= 4 && parts[0].endsWith(u',')) {
        return QStringLiteral("%1 %2 %3").arg(parts[1], parts[2], parts[3]);
    }
    return trimmed.left(24);
}

} // namespace

PodcastClient::PodcastClient(QObject* parent)
    : QObject(parent)
    , m_nam(new QNetworkAccessManager(this)) {}

PodcastClient::~PodcastClient() = default;

int PodcastClient::parseDurationSeconds(const QString& text) {
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) {
        return 0;
    }
    if (!trimmed.contains(u':')) {
        bool ok = false;
        const double secs = trimmed.toDouble(&ok);
        return (ok && secs > 0.0) ? static_cast<int>(secs) : 0;
    }
    const QStringList parts = trimmed.split(u':');
    int total = 0;
    for (const QString& part : parts) {
        bool ok = false;
        const int v = part.trimmed().toInt(&ok);
        if (!ok || v < 0) {
            return 0;
        }
        total = total * 60 + v;
    }
    return total;
}

QString PodcastClient::formatDuration(int seconds) {
    if (seconds <= 0) {
        return {};
    }
    const int hrs = seconds / 3600;
    const int mins = (seconds % 3600) / 60;
    const int secs = seconds % 60;
    if (hrs > 0) {
        return QStringLiteral("%1:%2:%3")
            .arg(hrs)
            .arg(mins, 2, 10, QLatin1Char('0'))
            .arg(secs, 2, 10, QLatin1Char('0'));
    }
    return QStringLiteral("%1:%2").arg(mins).arg(secs, 2, 10, QLatin1Char('0'));
}

PodcastClient::ParsedFeed PodcastClient::parseRssXml(const QByteArray& xml) {
    ParsedFeed feed;
    if (xml.trimmed().isEmpty()) {
        feed.error = tr("Empty podcast RSS response.");
        return feed;
    }

    QXmlStreamReader reader(xml);
    bool inChannel = false;
    bool inItem = false;
    bool inChannelImage = false;
    ParsedEpisode current;

    while (!reader.atEnd()) {
        const auto token = reader.readNext();
        if (token == QXmlStreamReader::StartElement) {
            const QString name = reader.name().toString().toLower();
            const QString qname = reader.qualifiedName().toString().toLower();

            if (name == QLatin1String("channel")) {
                inChannel = true;
            } else if (inChannel && !inItem && name == QLatin1String("image")) {
                inChannelImage = true;
            } else if (inChannel && name == QLatin1String("item")) {
                inItem = true;
                current = ParsedEpisode{};
            } else if (inChannel && !inItem && !inChannelImage) {
                if (name == QLatin1String("title") && feed.title.isEmpty()) {
                    feed.title = reader.readElementText(QXmlStreamReader::IncludeChildElements).trimmed();
                } else if ((qname == QLatin1String("itunes:author") || name == QLatin1String("author") ||
                            name == QLatin1String("managingeditor")) &&
                           feed.author.isEmpty()) {
                    feed.author = reader.readElementText(QXmlStreamReader::IncludeChildElements).trimmed();
                }
            } else if (inItem) {
                if (name == QLatin1String("title") && current.title.isEmpty()) {
                    current.title = reader.readElementText(QXmlStreamReader::IncludeChildElements).trimmed();
                } else if (name == QLatin1String("pubdate") && current.pubDate.isEmpty()) {
                    current.pubDate =
                        compactPubDate(reader.readElementText(QXmlStreamReader::IncludeChildElements));
                } else if ((qname == QLatin1String("itunes:duration") || name == QLatin1String("duration")) &&
                           current.durationSeconds == 0) {
                    const QString raw =
                        reader.readElementText(QXmlStreamReader::IncludeChildElements).trimmed();
                    current.durationSeconds = parseDurationSeconds(raw);
                    current.durationText = formatDuration(current.durationSeconds);
                } else if ((name == QLatin1String("description") ||
                            qname == QLatin1String("itunes:summary")) &&
                           current.summary.isEmpty()) {
                    current.summary =
                        stripHtmlAndTrim(reader.readElementText(QXmlStreamReader::IncludeChildElements));
                } else if (name == QLatin1String("enclosure") && current.audioUrl.isEmpty()) {
                    const auto attrs = reader.attributes();
                    const QString url = attrs.value(QLatin1String("url")).toString().trimmed();
                    const QString type = attrs.value(QLatin1String("type")).toString().trimmed();
                    if (isAudioEnclosure(url, type)) {
                        current.audioUrl = url;
                    }
                }
            }
        } else if (token == QXmlStreamReader::EndElement) {
            const QString name = reader.name().toString().toLower();
            if (name == QLatin1String("image") && inChannelImage) {
                inChannelImage = false;
            } else if (name == QLatin1String("item") && inItem) {
                inItem = false;
                if (!current.audioUrl.isEmpty() && feed.episodes.size() < kMaxEpisodes) {
                    if (current.title.isEmpty()) {
                        current.title = current.audioUrl;
                    }
                    feed.episodes.append(std::move(current));
                }
            } else if (name == QLatin1String("channel")) {
                inChannel = false;
            }
        }
    }

    if (reader.hasError() && feed.episodes.isEmpty()) {
        feed.error = tr("Invalid podcast RSS XML: %1").arg(reader.errorString());
        return feed;
    }
    if (feed.episodes.isEmpty()) {
        feed.error = tr("No playable audio episodes found in this RSS feed.");
    }
    return feed;
}

void PodcastClient::clear() {
    if (m_reply) {
        m_reply->abort();
        m_reply->deleteLater();
        m_reply = nullptr;
    }
    const bool changed = m_loading || !m_feedUrl.isEmpty() || !m_feedTitle.isEmpty() ||
                         !m_feedAuthor.isEmpty() || !m_episodes.isEmpty() || !m_error.isEmpty();
    m_loading = false;
    m_feedUrl.clear();
    m_feedTitle.clear();
    m_feedAuthor.clear();
    m_episodes.clear();
    m_error.clear();
    if (changed) {
        emit stateChanged();
    }
}

void PodcastClient::fetchFeed(const QString& url, const QString& proxyUrl) {
    const QString cleanedUrl = url.trimmed();
    if (!cleanedUrl.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) &&
        !cleanedUrl.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
        m_loading = false;
        m_error = tr("Podcast feed URL must start with http:// or https://.");
        emit stateChanged();
        return;
    }

    if (m_reply) {
        m_reply->abort();
        m_reply->deleteLater();
        m_reply = nullptr;
    }

    m_nam->setProxy(AppSettings::parseNetworkProxy(proxyUrl));

    QNetworkRequest req{QUrl{cleanedUrl}};
    req.setRawHeader("Accept", "application/rss+xml, application/xml, text/xml, */*");
    req.setRawHeader("User-Agent", "OpusMusicPlayer/0.1 (https://github.com/cux-rn/Opus)");
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(15000);

    m_loading = true;
    m_feedUrl = cleanedUrl;
    m_error.clear();
    m_episodes.clear();
    emit stateChanged();

    QNetworkReply* reply = m_nam->get(req);
    m_reply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, cleanedUrl]() {
        const bool isCurrent = (m_reply == reply);
        const auto netErr = reply->error();
        const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray body = reply->readAll();
        reply->deleteLater();
        if (!isCurrent) {
            return;
        }
        m_reply = nullptr;
        m_loading = false;

        if (netErr != QNetworkReply::NoError || (httpStatus > 0 && (httpStatus < 200 || httpStatus >= 300))) {
            m_error = httpStatus > 0 ? tr("Failed to load podcast feed (HTTP %1).").arg(httpStatus)
                                     : tr("Failed to load podcast feed: %1").arg(reply->errorString());
            emit stateChanged();
            return;
        }

        const ParsedFeed parsed = parseRssXml(body);
        m_feedTitle = parsed.title.isEmpty() ? cleanedUrl : parsed.title;
        m_feedAuthor = parsed.author;
        m_error = parsed.error;

        QVariantList out;
        out.reserve(parsed.episodes.size());
        for (const ParsedEpisode& ep : parsed.episodes) {
            out.append(QVariantMap{{QStringLiteral("title"), ep.title},
                                   {QStringLiteral("audioUrl"), ep.audioUrl},
                                   {QStringLiteral("pubDate"), ep.pubDate},
                                   {QStringLiteral("durationSeconds"), ep.durationSeconds},
                                   {QStringLiteral("durationText"), ep.durationText},
                                   {QStringLiteral("summary"), ep.summary}});
        }
        m_episodes = std::move(out);
        emit stateChanged();
        if (m_error.isEmpty()) {
            emit feedLoaded(cleanedUrl, m_feedTitle, m_feedAuthor);
        }
    });
}

} // namespace opus::ui
