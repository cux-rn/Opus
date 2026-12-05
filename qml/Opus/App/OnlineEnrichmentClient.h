// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QSet>
#include <QtCore/QString>
#include <QtCore/QVariantList>
#include <QtCore/QVariantMap>
#include <QtQml/qqmlregistration.h>

#include <cstdint>
#include <vector>

class QNetworkAccessManager;
class QNetworkReply;

namespace opus::ui {

class LibraryModel;
class LyricsModel;
class PlaybackController;
class PluginManager;
class UserLibrary;

/// Unified, strictly legal multi-source online enrichment engine for Opus:
/// - Lyrics: LRCLIB open API + user-installed `searchLyrics` JS plugins.
/// - Cover art & track metadata: iTunes Search API + MusicBrainz WS/2 + Cover Art Archive +
///   user-installed `searchMetadata` JS plugins.
/// - Artist biography, tags & portrait: Wikipedia REST API + MusicBrainz Artist API +
///   user-installed `searchArtist` JS plugins.
///
/// Every source is individually toggleable in AppSettings, all downloads cache strictly inside
/// Opus's own cache directory and `user.db` (never modifying user audio files), and background
/// auto-fetch defaults OFF.
/// [thread: ui]
class OnlineEnrichmentClient : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_MOC_INCLUDE("LibraryModel.h")
    Q_MOC_INCLUDE("LyricsModel.h")
    Q_MOC_INCLUDE("PlaybackController.h")
    Q_MOC_INCLUDE("PluginManager.h")
    Q_MOC_INCLUDE("UserLibrary.h")

    Q_PROPERTY(bool lyricsSearching READ lyricsSearching NOTIFY lyricsStateChanged)
    Q_PROPERTY(QVariantList lyricsResults READ lyricsResults NOTIFY lyricsStateChanged)
    Q_PROPERTY(QString lyricsError READ lyricsError NOTIFY lyricsStateChanged)
    Q_PROPERTY(QString lyricsNotice READ lyricsNotice NOTIFY lyricsStateChanged)

    Q_PROPERTY(bool metadataSearching READ metadataSearching NOTIFY metadataStateChanged)
    Q_PROPERTY(QVariantList metadataResults READ metadataResults NOTIFY metadataStateChanged)
    Q_PROPERTY(QString metadataError READ metadataError NOTIFY metadataStateChanged)

    Q_PROPERTY(bool coverDownloading READ coverDownloading NOTIFY coverStateChanged)
    Q_PROPERTY(QString coverStatus READ coverStatus NOTIFY coverStateChanged)

    Q_PROPERTY(bool artistFetching READ artistFetching NOTIFY artistStateChanged)
    Q_PROPERTY(QVariantMap artistResult READ artistResult NOTIFY artistStateChanged)
    Q_PROPERTY(QString artistError READ artistError NOTIFY artistStateChanged)

public:
    explicit OnlineEnrichmentClient(QObject* parent = nullptr);
    ~OnlineEnrichmentClient() override;

    [[nodiscard]] bool lyricsSearching() const { return m_lyricsSearching; }
    [[nodiscard]] QVariantList lyricsResults() const { return m_lyricsResults; }
    [[nodiscard]] QString lyricsError() const { return m_lyricsError; }
    [[nodiscard]] QString lyricsNotice() const { return m_lyricsNotice; }

    [[nodiscard]] bool metadataSearching() const { return m_metadataSearching; }
    [[nodiscard]] QVariantList metadataResults() const { return m_metadataResults; }
    [[nodiscard]] QString metadataError() const { return m_metadataError; }

    [[nodiscard]] bool coverDownloading() const { return m_coverDownloading; }
    [[nodiscard]] QString coverStatus() const { return m_coverStatus; }

    [[nodiscard]] bool artistFetching() const { return m_artistFetching; }
    [[nodiscard]] QVariantMap artistResult() const { return m_artistResult; }
    [[nodiscard]] QString artistError() const { return m_artistError; }

    /// Cleans rhythm-game / video tags such as `(TV Size)`, `[1.2x]`, `(Official Video)`, `(feat. ...)`.
    Q_INVOKABLE [[nodiscard]] static QString cleanSearchTitle(const QString& title);
    /// Cleans collaboration suffixes (`feat.`, `ft.`, `vs.`, `x`) down to primary artist for fallback search.
    Q_INVOKABLE [[nodiscard]] static QString cleanPrimaryArtist(const QString& artist);

    /// Searches local library sibling tracks (100% offline) plus enabled online lyrics sources
    /// (LRCLIB + optional enabled JS plugins) asynchronously.
    Q_INVOKABLE void searchLyrics(const QString& title, const QString& artist = {}, const QString& album = {},
                                  double durationSec = 0.0, opus::ui::PluginManager* pluginManager = nullptr,
                                  opus::ui::LibraryModel* libraryModel = nullptr,
                                  const QString& currentTrackPath = {});
    Q_INVOKABLE void clearLyrics();

    /// Searches enabled metadata & cover art sources (iTunes + MusicBrainz/CAA + optional JS plugins).
    Q_INVOKABLE void searchMetadata(const QString& title, const QString& artist = {},
                                    opus::ui::PluginManager* pluginManager = nullptr);
    Q_INVOKABLE void clearMetadata();

    /// Downloads `coverUrl` into Opus's local cache and binds it to `trackPath` (never modifies audio file).
    Q_INVOKABLE void downloadAndApplyCover(const QString& trackPath, const QString& coverUrl,
                                           opus::ui::LibraryModel* libraryModel,
                                           opus::ui::PlaybackController* playbackController,
                                           opus::ui::UserLibrary* userLibrary);

    /// Fetches artist biography, origin, active years, genre tags, and portrait from enabled sources
    /// (Wikipedia + MusicBrainz Artist + optional JS plugins) and persists into `user.db`.
    Q_INVOKABLE void fetchArtistInfo(const QString& artistName, const QString& uiLanguage,
                                     opus::ui::UserLibrary* userLibrary,
                                     opus::ui::PluginManager* pluginManager = nullptr);
    Q_INVOKABLE void clearArtist();

    /// Strictly opt-in background auto-fetch on track change (does nothing unless enabled in AppSettings).
    Q_INVOKABLE void maybeAutoFetchForTrack(
        const QString& trackPath, const QString& title, const QString& artist, const QString& album,
        double durationSec, bool hasLocalLyrics, bool hasLocalCover, opus::ui::LyricsModel* lyricsModel,
        opus::ui::LibraryModel* libraryModel, opus::ui::PlaybackController* playbackController,
        opus::ui::UserLibrary* userLibrary, opus::ui::PluginManager* pluginManager = nullptr);

    /// Test hooks: redirect upstream endpoints & image cache dir to loopback/temp folders.
    void setBaseUrlsForTests(const QString& lrclibBase, const QString& itunesBase,
                             const QString& musicBrainzBase, const QString& coverArtBase,
                             const QString& wikipediaBase);
    void setCacheDirForTests(const QString& dir);

signals:
    void lyricsStateChanged();
    void lyricsSearchFinished(bool ok);
    void metadataStateChanged();
    void metadataSearchFinished(bool ok);
    void coverStateChanged();
    void coverApplied(const QString& trackPath, const QString& localPath);
    void artistStateChanged();
    void artistFetchFinished(bool ok);

private:
    void abortReplies(std::vector<QPointer<QNetworkReply>>& replies);
    void applyProxy();
    [[nodiscard]] QString coverCacheDir() const;
    [[nodiscard]] QString artistPortraitCacheDir() const;
    void finishArtistFetch(std::uint64_t gen, const QString& artistName, const QVariantMap& merged,
                           const QString& portraitUrl, QPointer<UserLibrary> userLibrary);

    QNetworkAccessManager* m_nam = nullptr;

    QString m_lrclibBase = QStringLiteral("https://lrclib.net");
    QString m_itunesBase = QStringLiteral("https://itunes.apple.com");
    QString m_musicBrainzBase = QStringLiteral("https://musicbrainz.org");
    QString m_coverArtBase = QStringLiteral("https://coverartarchive.org");
    QString m_wikipediaBase; ///< Empty = use https://<lang>.wikipedia.org dynamically; non-empty in tests.
    QString m_testCacheDir;

    std::uint64_t m_lyricsGen = 0;
    std::vector<QPointer<QNetworkReply>> m_lyricsReplies;
    bool m_lyricsSearching = false;
    QVariantList m_lyricsResults;
    QString m_lyricsError;
    QString m_lyricsNotice;

    std::uint64_t m_metadataGen = 0;
    std::vector<QPointer<QNetworkReply>> m_metadataReplies;
    bool m_metadataSearching = false;
    QVariantList m_metadataResults;
    QString m_metadataError;

    std::uint64_t m_coverGen = 0;
    QPointer<QNetworkReply> m_coverReply;
    bool m_coverDownloading = false;
    QString m_coverStatus;

    std::uint64_t m_artistGen = 0;
    std::vector<QPointer<QNetworkReply>> m_artistReplies;
    bool m_artistFetching = false;
    QVariantMap m_artistResult;
    QString m_artistError;

    QSet<QString> m_autoFetchedLyricsKeys;
    QSet<QString> m_autoFetchedCoverKeys;
};

} // namespace opus::ui
