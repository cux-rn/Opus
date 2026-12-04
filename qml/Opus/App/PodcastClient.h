// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtCore/QVariantList>
#include <QtQml/qqmlregistration.h>

class QNetworkAccessManager;
class QNetworkReply;

namespace opus::ui {

/// Opt-in, on-demand Podcast RSS 2.0 / iTunes feed fetcher and XML parser (FEATURE_MATRIX §10).
/// Zero background requests on startup; only fetches when the user explicitly loads a feed.
/// [thread: ui]
class PodcastClient : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(bool loading READ loading NOTIFY stateChanged)
    Q_PROPERTY(QString feedUrl READ feedUrl NOTIFY stateChanged)
    Q_PROPERTY(QString feedTitle READ feedTitle NOTIFY stateChanged)
    Q_PROPERTY(QString feedAuthor READ feedAuthor NOTIFY stateChanged)
    Q_PROPERTY(QVariantList episodes READ episodes NOTIFY stateChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)

public:
    struct ParsedEpisode {
        QString title;
        QString audioUrl;
        QString pubDate;
        int durationSeconds = 0;
        QString durationText;
        QString summary;
    };

    struct ParsedFeed {
        QString title;
        QString author;
        QList<ParsedEpisode> episodes;
        QString error;
    };

    explicit PodcastClient(QObject* parent = nullptr);
    ~PodcastClient() override;

    [[nodiscard]] bool loading() const { return m_loading; }
    [[nodiscard]] QString feedUrl() const { return m_feedUrl; }
    [[nodiscard]] QString feedTitle() const { return m_feedTitle; }
    [[nodiscard]] QString feedAuthor() const { return m_feedAuthor; }
    [[nodiscard]] QVariantList episodes() const { return m_episodes; }
    [[nodiscard]] QString error() const { return m_error; }

    /// Fetches and parses an HTTP(S) RSS 2.0 podcast feed on demand.
    Q_INVOKABLE void fetchFeed(const QString& url, const QString& proxyUrl = {});
    /// Clears the loaded episodes and cancels any in-flight request.
    Q_INVOKABLE void clear();

    /// Pure XML parser helper for RSS 2.0 / iTunes podcast feeds (unit-testable offline).
    [[nodiscard]] static ParsedFeed parseRssXml(const QByteArray& xml);
    /// Parses `<itunes:duration>` strings (`HH:MM:SS`, `MM:SS`, or seconds) into seconds.
    [[nodiscard]] static int parseDurationSeconds(const QString& text);
    /// Formats a duration in seconds as `M:SS` or `H:MM:SS`.
    [[nodiscard]] static QString formatDuration(int seconds);

signals:
    void stateChanged();
    void feedLoaded(const QString& url, const QString& title, const QString& author);

private:
    QNetworkAccessManager* m_nam = nullptr;
    QPointer<QNetworkReply> m_reply;
    bool m_loading = false;
    QString m_feedUrl;
    QString m_feedTitle;
    QString m_feedAuthor;
    QVariantList m_episodes;
    QString m_error;
};

} // namespace opus::ui
