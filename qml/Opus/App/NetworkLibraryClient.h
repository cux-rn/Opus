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

/// On-demand client for remote music libraries: Subsonic / Navidrome (OpenSubsonic REST),
/// Jellyfin / Emby, and WebDAV / AList (PROPFIND). Strictly opt-in: zero network traffic until
/// the user browses or searches a configured server. Every track streams through Opus's full
/// 64-bit Hi-Fi DSP and variable-speed pipeline.
/// [thread: ui]
class NetworkLibraryClient : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(QString activeServerName READ activeServerName NOTIFY itemsChanged)
    Q_PROPERTY(QString activeKind READ activeKind NOTIFY itemsChanged)
    Q_PROPERTY(QString currentPath READ currentPath NOTIFY itemsChanged)
    Q_PROPERTY(bool canGoUp READ canGoUp NOTIFY itemsChanged)
    /// Remote entries: { isDir, title, artist, album, duration, streamUrl, path }.
    Q_PROPERTY(QVariantList items READ items NOTIFY itemsChanged)

public:
    explicit NetworkLibraryClient(QObject* parent = nullptr);
    ~NetworkLibraryClient() override;

    [[nodiscard]] bool busy() const { return m_busy; }
    [[nodiscard]] QString error() const { return m_error; }
    [[nodiscard]] QString activeServerName() const { return m_activeServerName; }
    [[nodiscard]] QString activeKind() const { return m_activeKind; }
    [[nodiscard]] QString currentPath() const { return m_currentPath; }
    [[nodiscard]] bool canGoUp() const {
        return m_activeKind == QLatin1String("webdav") && !m_pathStack.isEmpty();
    }
    [[nodiscard]] QVariantList items() const { return m_items; }

    /// Connects to a configured server and fetches its root listing or search results.
    Q_INVOKABLE void browseServer(const QString& name, const QString& kind, const QString& baseUrl,
                                  const QString& username, const QString& secret,
                                  const QString& searchQuery = {}, const QString& proxyUrl = {});
    /// Drills into a WebDAV subdirectory (no-op for Subsonic/Jellyfin).
    Q_INVOKABLE void openWebDavFolder(const QString& folderUrl, const QString& proxyUrl = {});
    /// Navigates back up one directory level on WebDAV.
    Q_INVOKABLE void goUp(const QString& proxyUrl = {});
    /// Cancels any active request and clears the browser state.
    Q_INVOKABLE void clear();

    /// Pure parsers exposed for deterministic unit testing.
    [[nodiscard]] static QVariantList parseSubsonicResponse(const QByteArray& json, const QString& baseUrl,
                                                            const QString& username, const QString& salt,
                                                            const QString& token,
                                                            QString* errorOut = nullptr);
    [[nodiscard]] static QVariantList parseJellyfinResponse(const QByteArray& json, const QString& baseUrl,
                                                            const QString& apiKey,
                                                            QString* errorOut = nullptr);
    [[nodiscard]] static QVariantList parseWebDavPropfind(const QByteArray& xml, const QString& requestUrl,
                                                          const QString& username, const QString& password,
                                                          QString* errorOut = nullptr);
    /// Builds a salted MD5 Subsonic API v1.16.1 authentication token: md5(password + salt).
    [[nodiscard]] static QString subsonicToken(const QString& password, const QString& salt);

signals:
    void busyChanged();
    void errorChanged();
    void itemsChanged();

private:
    void setBusy(bool busy);
    void setError(const QString& error);
    void sendWebDavPropfind(const QString& folderUrl, const QString& proxyUrl);
    void abortInFlight();

    QNetworkAccessManager* m_nam = nullptr;
    QPointer<QNetworkReply> m_reply;
    bool m_busy = false;
    QString m_error;
    QString m_activeServerName;
    QString m_activeKind;
    QString m_baseUrl;
    QString m_username;
    QString m_secret;
    QString m_currentPath;
    QStringList m_pathStack;
    QVariantList m_items;
};

} // namespace opus::ui
