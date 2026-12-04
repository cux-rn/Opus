// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtCore/QVariantList>
#include <QtQml/qqmlregistration.h>

class QNetworkAccessManager;
class QNetworkReply;

namespace opus::ui {

/// Opt-in, strictly on-demand MusicBrainz WS/2 + Cover Art Archive metadata lookup client
/// (FEATURE_MATRIX §5). Never runs automatically in the background and never writes to user audio
/// files: candidates are returned solely to pre-fill Opus's read-only user.db metadata overrides.
/// [thread: ui]
class MusicBrainzClient : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(bool searching READ searching NOTIFY stateChanged)
    Q_PROPERTY(QVariantList results READ results NOTIFY stateChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)

public:
    explicit MusicBrainzClient(QObject* parent = nullptr);
    ~MusicBrainzClient() override;

    [[nodiscard]] bool searching() const { return m_searching; }
    [[nodiscard]] QVariantList results() const { return m_results; }
    [[nodiscard]] QString error() const { return m_error; }

    /// Queries MusicBrainz WS/2 for matching recordings; honors optional HTTP/SOCKS5 `proxyUrl`.
    Q_INVOKABLE void lookupRecording(const QString& title, const QString& artist = {},
                                     const QString& proxyUrl = {});
    Q_INVOKABLE void clear();

    /// Redirects API requests to a local loopback test server (unit tests only).
    void setBaseUrlForTests(const QString& baseUrl);

signals:
    void stateChanged();
    void lookupFinished(bool ok);

private:
    QNetworkAccessManager* m_nam = nullptr;
    QPointer<QNetworkReply> m_activeReply;
    QString m_baseUrl = QStringLiteral("https://musicbrainz.org");
    bool m_searching = false;
    QVariantList m_results;
    QString m_error;
};

} // namespace opus::ui
