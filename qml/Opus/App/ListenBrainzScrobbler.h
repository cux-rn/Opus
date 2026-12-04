// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtNetwork/QNetworkProxy>

#include <cstdint>
#include <vector>

class QNetworkAccessManager;

namespace opus::ui {

class AppSettings;
class PlaybackController;

/// Opt-in ListenBrainz API v1 scrobbler (also compatible with self-hosted Maloja, Koito, and
/// Multi-Scrobbler endpoints). Disabled by default (`AppSettings::listenBrainzEnabled == false`):
/// makes zero network requests unless explicitly enabled with a non-empty user token.
/// Persists failed/offline listens to a local JSON queue and flushes them automatically.
/// [thread: ui]
class ListenBrainzScrobbler final : public QObject {
    Q_OBJECT

public:
    struct QueuedListen {
        std::int64_t listenedAt = 0; ///< Unix timestamp (seconds).
        QString title;
        QString artist;
        QString album;
        int durationMs = 0;
    };

    /// App-wired constructor: tracks PlaybackController and AppSettings automatically.
    ListenBrainzScrobbler(PlaybackController* playback, AppSettings* settings, QObject* parent = nullptr);

    /// Testable constructor with explicit server URL, token, queue path, and minimum track duration.
    ListenBrainzScrobbler(QString serverUrl, QString token, QString queueFilePath,
                          double minTrackSeconds = 1.0, QObject* parent = nullptr);

    ~ListenBrainzScrobbler() override;

    void setEnabled(bool enabled);
    [[nodiscard]] bool enabled() const { return m_enabled; }
    void setToken(const QString& token);
    void setServerUrl(const QString& serverUrl);
    void setProxy(const QNetworkProxy& proxy);

    /// Starts tracking a new playing track and submits `playing_now` when enabled.
    void notifyTrackPlaying(const QString& title, const QString& artist, const QString& album,
                            double durationSeconds);

    /// Advances playback tracking and submits a `single` listen once the threshold is crossed.
    void notifyProgress(double positionSeconds, bool playing);

    /// Flushes any queued offline listens via `listen_type: "import"`.
    void flushQueue();

    [[nodiscard]] int pendingCount() const { return static_cast<int>(m_queue.size()); }

signals:
    void pendingCountChanged();
    void submissionFinished(bool ok, const QString& kind);

private:
    void syncFromSettings();
    void handleAppTrackChanged();
    void handleAppStateChanged();
    void submitPayload(const QByteArray& jsonBody, const QString& kind,
                       std::vector<QueuedListen> fallbackListens, bool isBatchFlush);
    void loadQueueFromDisk();
    void saveQueueToDisk() const;
    [[nodiscard]] QString submitEndpoint() const;

    QPointer<PlaybackController> m_playback;
    QPointer<AppSettings> m_settings;
    QNetworkAccessManager* m_nam = nullptr;

    bool m_enabled = false;
    QString m_serverUrl = QStringLiteral("https://api.listenbrainz.org");
    QString m_token;
    QString m_queueFilePath;
    double m_minTrackSeconds = 30.0;

    // Active track scrobble state.
    QString m_activeKey;
    QString m_activeTitle;
    QString m_activeArtist;
    QString m_activeAlbum;
    double m_activeDuration = 0.0;
    std::int64_t m_activeStartedAt = 0;
    bool m_playingNowSent = false;
    bool m_scrobbled = false;

    std::vector<QueuedListen> m_queue;
    bool m_flushing = false;
};

} // namespace opus::ui
