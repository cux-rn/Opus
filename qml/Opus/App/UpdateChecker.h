// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtCore/QUrl>
#include <QtNetwork/QNetworkAccessManager>
#include <QtQml/qqmlregistration.h>

#include <optional>

class QNetworkReply;

namespace opus::ui {

/// Tells the user when a newer Opus is out. Asks GitHub for the repository's latest release (no
/// pre-releases, no drafts), at most once a day when automatic checks are on, or when asked.
/// Sends nothing but the request itself (User-Agent "Opus/<version>"); honours the app proxy.
/// It never downloads or installs anything: the user gets a link to the release page.
/// [thread: ui]
class UpdateChecker : public QObject { // not final: QML registration derives from it
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    /// "idle", "checking", "upToDate", "available" or "error".
    Q_PROPERTY(QString state READ state NOTIFY changed)
    Q_PROPERTY(QString currentVersion READ currentVersion NOTIFY changed)
    Q_PROPERTY(QString latestVersion READ latestVersion NOTIFY changed)
    Q_PROPERTY(QUrl releaseUrl READ releaseUrl NOTIFY changed)
    /// Release notes (Markdown, as written on GitHub).
    Q_PROPERTY(QString releaseNotes READ releaseNotes NOTIFY changed)
    Q_PROPERTY(QString errorText READ errorText NOTIFY changed)
    /// A newer version the user has not skipped: the sidebar shows it.
    Q_PROPERTY(bool showNotice READ showNotice NOTIFY changed)
    Q_PROPERTY(bool autoCheck READ autoCheck WRITE setAutoCheck NOTIFY autoCheckChanged)

public:
    struct Release {
        QString version; ///< "0.2.0" (a leading "v" of the tag removed)
        QUrl url;
        QString notes;
    };

    explicit UpdateChecker(QObject* parent = nullptr);

    /// The release in a GitHub "latest release" response; nullopt for a draft, a pre-release, or
    /// anything malformed.
    [[nodiscard]] static std::optional<Release> parseRelease(const QByteArray& json);
    /// Whether version `candidate` is newer than `current` ("v" prefixes and "-suffixes" ignored).
    [[nodiscard]] static bool isNewer(const QString& candidate, const QString& current);

    [[nodiscard]] QString state() const { return m_state; }
    [[nodiscard]] QString currentVersion() const { return m_currentVersion; }
    [[nodiscard]] QString latestVersion() const { return m_latest.version; }
    [[nodiscard]] QUrl releaseUrl() const { return m_latest.url; }
    [[nodiscard]] QString releaseNotes() const { return m_latest.notes; }
    [[nodiscard]] QString errorText() const { return m_errorText; }
    [[nodiscard]] bool showNotice() const;
    [[nodiscard]] bool autoCheck() const;
    void setAutoCheck(bool enabled);

    /// Checks now (the "Check for Updates" button).
    Q_INVOKABLE void checkNow();
    /// The automatic check: only when automatic checks are on and the last one is a day old.
    Q_INVOKABLE void checkIfDue();
    /// Hides the notice for the version on offer ("Skip This Version").
    Q_INVOKABLE void skipLatest();

    /// Tests: ask `endpoint` instead of GitHub, and pretend to be `version`.
    void setEndpointForTests(const QUrl& endpoint) { m_endpoint = endpoint; }
    void setCurrentVersionForTests(const QString& version);

signals:
    void changed();
    void autoCheckChanged();

private:
    void start();
    void finish(QNetworkReply* reply);
    void setState(const QString& state, const QString& errorText = {});

    QNetworkAccessManager m_network;
    QPointer<QNetworkReply> m_reply;
    QUrl m_endpoint;
    QString m_currentVersion;
    QString m_state = QStringLiteral("idle");
    QString m_errorText;
    Release m_latest;
};

} // namespace opus::ui
