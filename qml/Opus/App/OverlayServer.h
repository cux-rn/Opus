// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QHash>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtCore/QVariantMap>

#include <cstdint>
#include <functional>
#include <vector>

class QTcpServer;
class QTcpSocket;

namespace opus::ui {

class AppSettings;
class LibraryModel;
class LyricsModel;
class PlaybackController;

/// Localhost-only HTTP server (127.0.0.1) providing a transparent OBS Studio Browser Source
/// overlay (`GET /`), JSON playback/lyric state (`GET /api/state`), and live cover art (`GET /cover`).
/// Disabled by default (opt-in via AppSettings::obsOverlayEnabled) for zero startup cost & privacy.
/// [thread: ui]
class OverlayServer final : public QObject {
    Q_OBJECT

public:
    struct StateSnapshot {
        bool hasTrack = false;
        bool playing = false;
        QString title;
        QString artist;
        QString format;
        double positionSeconds = 0.0;
        double durationSeconds = 0.0;
        double speed = 1.0;
        double volume = 0.8;
        QString accentHex;
        QString lyric;
        QString lyricTranslation;
        bool hasCover = false;
        std::uint64_t coverSeq = 0;
        std::uint64_t trackSeq = 0;
    };

    struct SharedTrack {
        int entryIndex = -1;
        QString title;
        QString artist;
        QString album;
        double durationSeconds = 0.0;
    };

    using StateProvider = std::function<StateSnapshot()>;
    using CoverProvider = std::function<std::pair<QByteArray, QByteArray>()>; // { bytes, mime }
    using ControlHandler = std::function<bool(const QString& action, double value)>;
    using LibrarySearchProvider = std::function<std::vector<SharedTrack>(const QString& query, int limit)>;
    using TrackFileProvider = std::function<QString(int entryIndex)>;
    using CurrentTrackFileProvider = std::function<QString()>;
    using PlayEntryHandler = std::function<bool(int entryIndex)>;

    /// App-wired constructor: tracks AppSettings::obsOverlayEnabled and reads live playback & lyrics.
    OverlayServer(PlaybackController* playback, QObject* lyricsObject, AppSettings* settings,
                  QObject* parent = nullptr);

    /// Testable constructor with injected providers; call start(port) explicitly (0 = ephemeral port).
    OverlayServer(StateProvider stateProvider, CoverProvider coverProvider,
                  ControlHandler controlHandler = {}, QObject* parent = nullptr);

    /// Binds LibraryModel so /api/library, /api/play, /api/stream, and /room serve shared tracks.
    void setLibraryModel(LibraryModel* library);
    /// Injects custom shared-library providers (for unit tests).
    void setSharedLibraryProviders(LibrarySearchProvider searchProvider, TrackFileProvider trackFileProvider,
                                   CurrentTrackFileProvider currentFileProvider,
                                   PlayEntryHandler playEntryHandler);

    ~OverlayServer() override;

    bool start(std::uint16_t port, bool allowLan = false, const QString& pin = {});
    void stop();

    [[nodiscard]] bool isRunning() const;
    [[nodiscard]] std::uint16_t port() const;
    [[nodiscard]] QString url() const;

private:
    void syncWithSettings();
    void refreshCoverCache();
    void handleNewConnection();
    void handleHttpRequest(QTcpSocket* socket, const QByteArray& rawRequest);

    enum class PinCheck {
        Granted,
        Denied,
        LockedOut
    };
    /// Checks the PIN of a request to a private endpoint (library, streams, playback control).
    /// Other devices always need a PIN; wrong PINs lock the sender out for a while, so the six
    /// digits cannot be guessed by trying them all (from the LAN, or from a web page via localhost).
    [[nodiscard]] PinCheck checkPin(QTcpSocket* socket, const QByteArray& rawRequest,
                                    const QByteArray& queryPart);
    static void writeAudioFileResponse(QTcpSocket* socket, const QByteArray& rawRequest,
                                       const QByteArray& method, const QString& filePath);
    /// `crossOrigin` adds `Access-Control-Allow-Origin: *`: only for the public overlay data
    /// (`/api/state`, `/cover`), never for the library, streams or controls.
    static void writeResponse(QTcpSocket* socket, int statusCode, const char* statusText,
                              const QByteArray& contentType, const QByteArray& body,
                              bool crossOrigin = false);

    QTcpServer* m_server = nullptr;
    QPointer<PlaybackController> m_playback;
    QPointer<LibraryModel> m_library;
    QPointer<LyricsModel> m_lyrics;
    QPointer<AppSettings> m_settings;
    StateProvider m_stateProvider;
    CoverProvider m_coverProvider;
    ControlHandler m_controlHandler;
    LibrarySearchProvider m_librarySearchProvider;
    TrackFileProvider m_trackFileProvider;
    CurrentTrackFileProvider m_currentFileProvider;
    PlayEntryHandler m_playEntryHandler;

    bool m_allowLan = false;
    QString m_pin;
    struct PinFailures {
        int count = 0;
        qint64 lockedUntilMs = 0;
    };
    QHash<QString, PinFailures> m_pinFailures; ///< by peer address
    QString m_cachedCoverTrack;
    QByteArray m_cachedCoverBytes;
    QByteArray m_cachedCoverMime;
    std::uint64_t m_coverSeq = 0;
    std::uint64_t m_trackSeq = 0;
};

} // namespace opus::ui
