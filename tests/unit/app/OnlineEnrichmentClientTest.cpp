// SPDX-License-Identifier: GPL-3.0-or-later
#include "OnlineEnrichmentClient.h"

#include "AppSettings.h"
#include "LibraryModel.h"
#include "PluginManager.h"
#include "UserLibrary.h"

#include <gtest/gtest.h>

#include <QtCore/QBuffer>
#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QEventLoop>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>
#include <QtGui/QImage>
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QTcpServer>
#include <QtNetwork/QTcpSocket>

#include <functional>
#include <memory>

namespace opus::ui {
namespace {

QCoreApplication& ensureApp() {
    static int argc = 1;
    static char name[] = "opus_ui_tests";
    static char* argv[] = {name, nullptr};
    static QCoreApplication instance(argc, argv);
    return instance;
}

QByteArray makeTestPngBytes(QColor color = QColor(244, 91, 154)) {
    QImage img(64, 64, QImage::Format_RGB888);
    img.fill(color);
    QByteArray out;
    QBuffer buf(&out);
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "PNG");
    return out;
}

class MockEnrichmentServer : public QObject {
public:
    struct Response {
        int status = 200;
        QByteArray contentType = "application/json";
        QByteArray body;
    };

    explicit MockEnrichmentServer(QObject* parent = nullptr)
        : QObject(parent) {
        connect(&m_server, &QTcpServer::newConnection, this, &MockEnrichmentServer::onConnect);
    }

    bool start() { return m_server.listen(QHostAddress::LocalHost, 0); }
    [[nodiscard]] QString baseUrl() const {
        return QStringLiteral("http://127.0.0.1:%1").arg(m_server.serverPort());
    }

    std::function<Response(const QByteArray& path)> handler;
    QList<QByteArray> seenPaths;

private:
    void onConnect() {
        while (QTcpSocket* sock = m_server.nextPendingConnection()) {
            auto buf = std::make_shared<QByteArray>();
            connect(sock, &QTcpSocket::readyRead, this, [this, sock, buf] {
                buf->append(sock->readAll());
                const int headerEnd = buf->indexOf("\r\n\r\n");
                if (headerEnd < 0) {
                    return;
                }
                const QList<QByteArray> lines = buf->left(headerEnd).split('\n');
                QByteArray path;
                if (!lines.isEmpty()) {
                    const QList<QByteArray> parts = lines.first().trimmed().split(' ');
                    if (parts.size() >= 2) {
                        path = parts[1];
                    }
                }
                seenPaths.append(path);
                Response r = handler ? handler(path) : Response{404, "text/plain", "not found"};
                const QByteArray statusLine =
                    r.status == 200 ? "HTTP/1.1 200 OK\r\n" : "HTTP/1.1 404 Not Found\r\n";
                sock->write(statusLine + "Content-Type: " + r.contentType + "\r\nContent-Length: " +
                            QByteArray::number(r.body.size()) + "\r\nConnection: close\r\n\r\n" + r.body);
                sock->flush();
                sock->disconnectFromHost();
            });
            connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
        }
    }

    QTcpServer m_server;
};

template <typename Signal>
void waitForSignal(OnlineEnrichmentClient& client, Signal sig, int timeoutMs = 4000) {
    QEventLoop loop;
    QObject::connect(&client, sig, &loop, &QEventLoop::quit);
    QTimer::singleShot(timeoutMs, &loop, &QEventLoop::quit);
    loop.exec();
}

TEST(OnlineEnrichmentClientTest, CleansRhythmGameTitleAndCollabArtistForSearch) {
    EXPECT_EQ(OnlineEnrichmentClient::cleanSearchTitle(QStringLiteral("Unravel (TV Size) [1.2x]")),
              QStringLiteral("Unravel"));
    EXPECT_EQ(OnlineEnrichmentClient::cleanSearchTitle(QStringLiteral("Idol (Official Music Video)")),
              QStringLiteral("Idol"));
    EXPECT_EQ(OnlineEnrichmentClient::cleanPrimaryArtist(QStringLiteral("Camellia feat. Nanahira")),
              QStringLiteral("Camellia"));
}

TEST(OnlineEnrichmentClientTest, SearchesLrclibAndRanksSyncedDurationMatchesFirst) {
    ensureApp();
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    AppSettings::setFilePathForTests(tmp.filePath(QStringLiteral("settings.ini")));

    MockEnrichmentServer server;
    server.handler = [](const QByteArray& path) -> MockEnrichmentServer::Response {
        if (path.startsWith("/api/search")) {
            return {200, "application/json", R"json([
                {
                    "trackName": "Test Song",
                    "artistName": "Test Artist",
                    "albumName": "Plain Edition",
                    "duration": 210.0,
                    "instrumental": false,
                    "plainLyrics": "Line one\nLine two",
                    "syncedLyrics": ""
                },
                {
                    "trackName": "Test Song",
                    "artistName": "Test Artist",
                    "albumName": "Studio Album",
                    "duration": 210.5,
                    "instrumental": false,
                    "plainLyrics": "Line one\nLine two",
                    "syncedLyrics": "[00:01.00]Line one\n[00:05.00]Line two"
                }
            ])json"};
        }
        return {404, "text/plain", "not found"};
    };
    ASSERT_TRUE(server.start());

    OnlineEnrichmentClient client;
    client.setBaseUrlsForTests(server.baseUrl(), server.baseUrl(), server.baseUrl(), server.baseUrl(),
                               server.baseUrl());
    // Pass a mismatched local album name to prove /api/search does NOT send album_name as a hard filter.
    client.searchLyrics(QStringLiteral("Test Song (TV Size)"), QStringLiteral("Test Artist"),
                        QStringLiteral("Some Unrelated Local Album"), 210.0);
    waitForSignal(client, &OnlineEnrichmentClient::lyricsSearchFinished);

    EXPECT_FALSE(client.lyricsSearching());
    EXPECT_TRUE(client.lyricsError().isEmpty());
    ASSERT_FALSE(server.seenPaths.isEmpty());
    EXPECT_FALSE(server.seenPaths.first().contains("album_name="));
    ASSERT_EQ(client.lyricsResults().size(), 2);
    const QVariantMap best = client.lyricsResults().first().toMap();
    EXPECT_TRUE(best.value(QStringLiteral("synced")).toBool());
    EXPECT_EQ(best.value(QStringLiteral("source")).toString(), QStringLiteral("LRCLIB"));
    EXPECT_NEAR(best.value(QStringLiteral("durationDeltaSec")).toDouble(), 0.5, 0.01);
    EXPECT_EQ(best.value(QStringLiteral("preview")).toString(), QStringLiteral("Line one / Line two"));
}

TEST(OnlineEnrichmentClientTest, FlagsTitleOnlyFallbackCandidatesWithArtistMismatchNotice) {
    ensureApp();
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    AppSettings::setFilePathForTests(tmp.filePath(QStringLiteral("settings.ini")));

    MockEnrichmentServer server;
    server.handler = [](const QByteArray& path) -> MockEnrichmentServer::Response {
        if (path.contains("artist_name=") || path.contains("q=")) {
            return {200, "application/json", "[]"};
        }
        // Title-only fallback returns original/other-artist match (e.g. Lemon Tree — Fools Garden
        // when searching for a DJ/cover version like "Lemon Tree — DJ Mars").
        return {200, "application/json", R"json([{
            "trackName": "Lemon Tree",
            "artistName": "Fools Garden",
            "albumName": "Dish of the Day",
            "duration": 191.0,
            "instrumental": false,
            "syncedLyrics": "[00:14.00] I'm sitting here in the boring room\n[00:18.00] It's just another rainy Sunday afternoon"
        }])json"};
    };
    ASSERT_TRUE(server.start());

    OnlineEnrichmentClient client;
    client.setBaseUrlsForTests(server.baseUrl(), server.baseUrl(), server.baseUrl(), server.baseUrl(),
                               server.baseUrl());
    client.searchLyrics(QStringLiteral("Lemon Tree"), QStringLiteral("DJ Mars"), {}, 190.0);
    waitForSignal(client, &OnlineEnrichmentClient::lyricsSearchFinished);

    EXPECT_FALSE(client.lyricsSearching());
    EXPECT_TRUE(client.lyricsError().isEmpty());
    EXPECT_FALSE(client.lyricsNotice().isEmpty());
    ASSERT_EQ(client.lyricsResults().size(), 1);
    const QVariantMap first = client.lyricsResults().first().toMap();
    EXPECT_EQ(first.value(QStringLiteral("artist")).toString(), QStringLiteral("Fools Garden"));
    EXPECT_TRUE(first.value(QStringLiteral("artistMismatch")).toBool());
}

TEST(OnlineEnrichmentClientTest, MergesItunesAndMusicBrainzMetadataAndCachesDownloadedCover) {
    ensureApp();
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    AppSettings::setFilePathForTests(tmp.filePath(QStringLiteral("settings.ini")));
    UserLibrary::setFilePathForTests(tmp.filePath(QStringLiteral("user.db")));

    const QByteArray pngBytes = makeTestPngBytes();
    MockEnrichmentServer server;
    server.handler = [&server, pngBytes](const QByteArray& path) -> MockEnrichmentServer::Response {
        if (path.startsWith("/search?")) {
            const QByteArray body = QStringLiteral(R"json({
                "results": [{
                    "trackName": "Blue Zenith",
                    "artistName": "xi",
                    "collectionName": "World Fragments",
                    "releaseDate": "2015-08-16T07:00:00Z",
                    "primaryGenreName": "Electronic",
                    "artworkUrl100": "%1/img/100x100bb.jpg"
                }]
            })json")
                                        .arg(server.baseUrl())
                                        .toUtf8();
            return {200, "application/json", body};
        }
        if (path.startsWith("/ws/2/recording/")) {
            return {200, "application/json", R"json({
                "recordings": [{
                    "id": "rec-1",
                    "score": 95,
                    "title": "Blue Zenith",
                    "artist-credit": [{"name": "xi", "joinphrase": ""}],
                    "releases": [{"id": "rel-1", "title": "World Fragments", "date": "2015"}]
                }]
            })json"};
        }
        if (path.startsWith("/img/600x600bb.jpg")) {
            return {200, "image/png", pngBytes};
        }
        return {404, "text/plain", "not found"};
    };
    ASSERT_TRUE(server.start());

    OnlineEnrichmentClient client;
    client.setBaseUrlsForTests(server.baseUrl(), server.baseUrl(), server.baseUrl(), server.baseUrl(),
                               server.baseUrl());
    client.setCacheDirForTests(tmp.filePath(QStringLiteral("cache")));

    client.searchMetadata(QStringLiteral("Blue Zenith"), QStringLiteral("xi"));
    waitForSignal(client, &OnlineEnrichmentClient::metadataSearchFinished);

    EXPECT_FALSE(client.metadataSearching());
    ASSERT_EQ(client.metadataResults().size(), 2);

    QString itunesCoverUrl;
    for (const QVariant& item : client.metadataResults()) {
        const QVariantMap m = item.toMap();
        if (m.value(QStringLiteral("sourceId")).toString() == QLatin1String("itunes")) {
            itunesCoverUrl = m.value(QStringLiteral("coverArtUrl")).toString();
        }
    }
    EXPECT_TRUE(itunesCoverUrl.endsWith(QStringLiteral("/img/600x600bb.jpg")));

    UserLibrary userLib;
    const QString trackPath = tmp.filePath(QStringLiteral("blue_zenith.flac"));
    client.downloadAndApplyCover(trackPath, itunesCoverUrl, nullptr, nullptr, &userLib);
    waitForSignal(client, &OnlineEnrichmentClient::coverApplied);

    const QString savedCover = userLib.customArtworkPath(trackPath);
    EXPECT_FALSE(savedCover.isEmpty());
    EXPECT_TRUE(QFileInfo::exists(savedCover));

    // Verify SQLite v14 persistence across reload.
    UserLibrary::setFilePathForTests(tmp.filePath(QStringLiteral("user.db")));
    EXPECT_EQ(UserLibrary::trackCustomArtworkPath(trackPath), savedCover);
}

TEST(OnlineEnrichmentClientTest, FetchesMergesAndPersistsWikipediaAndMusicBrainzArtistInfo) {
    ensureApp();
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    AppSettings::setFilePathForTests(tmp.filePath(QStringLiteral("settings.ini")));
    UserLibrary::setFilePathForTests(tmp.filePath(QStringLiteral("user.db")));

    const QByteArray portraitBytes = makeTestPngBytes(QColor(80, 140, 255));
    MockEnrichmentServer server;
    server.handler = [&server, portraitBytes](const QByteArray& path) -> MockEnrichmentServer::Response {
        if (path.startsWith("/api/rest_v1/page/summary/")) {
            const QByteArray body = QStringLiteral(R"json({
                "type": "standard",
                "title": "Camellia",
                "extract": "Japanese electronic music composer known for high-BPM rhythm game tracks.",
                "thumbnail": {"source": "%1/portrait.png"},
                "content_urls": {"desktop": {"page": "https://en.wikipedia.org/wiki/Camellia"}}
            })json")
                                        .arg(server.baseUrl())
                                        .toUtf8();
            return {200, "application/json", body};
        }
        if (path.startsWith("/ws/2/artist/")) {
            return {200, "application/json", R"json({
                "artists": [{
                    "name": "Camellia",
                    "area": {"name": "Japan"},
                    "life-span": {"begin": "2008-01-01", "ended": false},
                    "tags": [{"name": "electronic"}, {"name": "speedcore"}]
                }]
            })json"};
        }
        if (path == "/portrait.png") {
            return {200, "image/png", portraitBytes};
        }
        return {404, "text/plain", "not found"};
    };
    ASSERT_TRUE(server.start());

    OnlineEnrichmentClient client;
    client.setBaseUrlsForTests(server.baseUrl(), server.baseUrl(), server.baseUrl(), server.baseUrl(),
                               server.baseUrl());
    client.setCacheDirForTests(tmp.filePath(QStringLiteral("cache")));

    UserLibrary userLib;
    client.fetchArtistInfo(QStringLiteral("Camellia"), QStringLiteral("en"), &userLib);
    waitForSignal(client, &OnlineEnrichmentClient::artistFetchFinished);

    EXPECT_FALSE(client.artistFetching());
    EXPECT_TRUE(client.artistError().isEmpty());

    const QVariantMap info = userLib.artistInfo(QStringLiteral("Camellia"));
    EXPECT_TRUE(info.value(QStringLiteral("hasInfo")).toBool());
    EXPECT_EQ(info.value(QStringLiteral("country")).toString(), QStringLiteral("Japan"));
    EXPECT_EQ(info.value(QStringLiteral("activeYears")).toString(), QStringLiteral("2008–"));
    EXPECT_TRUE(info.value(QStringLiteral("tags")).toString().contains(QStringLiteral("speedcore")));
    EXPECT_TRUE(info.value(QStringLiteral("bio")).toString().contains(QStringLiteral("high-BPM")));
    EXPECT_TRUE(QFileInfo::exists(info.value(QStringLiteral("imagePath")).toString()));

    // Verify SQLite v14 persistence across reload.
    UserLibrary::setFilePathForTests(tmp.filePath(QStringLiteral("user.db")));
    const QVariantMap reloaded = UserLibrary::artistInfoRecord(QStringLiteral("camellia"));
    EXPECT_TRUE(reloaded.value(QStringLiteral("hasInfo")).toBool());
    EXPECT_EQ(reloaded.value(QStringLiteral("country")).toString(), QStringLiteral("Japan"));
}

TEST(OnlineEnrichmentClientTest, FindsAndPrioritizesLocalLibrarySiblingLyricsOffline) {
    ensureApp();
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    AppSettings::setFilePathForTests(tmp.filePath(QStringLiteral("settings.ini")));
    UserLibrary::setFilePathForTests(tmp.filePath(QStringLiteral("user.db")));

    // Disable all online sources to prove local library sharing works 100% offline.
    AppSettings settings;
    settings.setOnlineSourceLrclib(false);
    settings.setOnlineSourcePlugins(false);

    const QString flacPath = tmp.filePath(QStringLiteral("Saikoro - far in the blue sky.flac"));
    const QString lrcPath = tmp.filePath(QStringLiteral("Saikoro - far in the blue sky.lrc"));
    {
        QFile f(flacPath);
        ASSERT_TRUE(f.open(QIODevice::WriteOnly));
        f.write("dummy");
    }
    {
        QFile lrc(lrcPath);
        ASSERT_TRUE(lrc.open(QIODevice::WriteOnly));
        lrc.write("[00:10.00]Far in the blue sky\n[00:15.50]Shining through the clouds\n");
    }

    const QString coverPath = tmp.filePath(QStringLiteral("Himawari - Euthanasia.flac"));
    const QString coverLrc = tmp.filePath(QStringLiteral("Himawari - Euthanasia.lrc"));
    {
        QFile f(coverPath);
        ASSERT_TRUE(f.open(QIODevice::WriteOnly));
        f.write("dummy");
    }
    {
        QFile lrc(coverLrc);
        ASSERT_TRUE(lrc.open(QIODevice::WriteOnly));
        lrc.write("[00:05.00]Euthanasia cover lyrics\n");
    }

    LibraryModel lib;
    LibraryModel::Entry e1;
    e1.title = QStringLiteral("far in the blue sky...");
    e1.artist = QStringLiteral("Saikoro");
    e1.path = flacPath;
    e1.duration = 185.6;

    LibraryModel::Entry e2;
    e2.title = QStringLiteral("Euthanasia");
    e2.artist = QStringLiteral("Himawari");
    e2.path = coverPath;
    e2.duration = 210.0;

    lib.setEntriesForTests({e1, e2});

    const QString lazerCopy = tmp.filePath(QStringLiteral("lazer_hash_copy.mp3"));
    OnlineEnrichmentClient client;
    client.searchLyrics(QStringLiteral("far in the blue  sky… (cut)"), QStringLiteral("saikoro"), {}, 185.0,
                        nullptr, &lib, lazerCopy);

    EXPECT_FALSE(client.lyricsSearching());
    EXPECT_TRUE(client.lyricsError().isEmpty());
    ASSERT_EQ(client.lyricsResults().size(), 1);
    const QVariantMap hit = client.lyricsResults().first().toMap();
    EXPECT_EQ(hit.value(QStringLiteral("sourceId")).toString(), QStringLiteral("local"));
    EXPECT_TRUE(hit.value(QStringLiteral("synced")).toBool());
    EXPECT_FALSE(hit.value(QStringLiteral("artistMismatch")).toBool());
    EXPECT_TRUE(
        hit.value(QStringLiteral("lyrics")).toString().contains(QStringLiteral("Far in the blue sky")));

    // Different-artist local cover should still surface with artistMismatch flagged.
    const QVariantList coverHits =
        lib.findLocalLyricsMatches(QStringLiteral("Euthanasia"), QStringLiteral("samfree"),
                                   tmp.filePath(QStringLiteral("other.mp3")), 210.0);
    ASSERT_EQ(coverHits.size(), 1);
    EXPECT_TRUE(coverHits.first().toMap().value(QStringLiteral("artistMismatch")).toBool());
}

TEST(OnlineEnrichmentClientTest, RunsEnabledLyricsPluginsAsynchronouslyOffUiThread) {
    ensureApp();
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    AppSettings::setFilePathForTests(tmp.filePath(QStringLiteral("settings.ini")));
    UserLibrary::setFilePathForTests(tmp.filePath(QStringLiteral("user.db")));

    const QString pluginsDir = tmp.filePath(QStringLiteral("plugins"));
    const QString pDir = QDir(pluginsDir).filePath(QStringLiteral("mock-async-lrc"));
    ASSERT_TRUE(QDir().mkpath(pDir));
    {
        QFile mf(QDir(pDir).filePath(QStringLiteral("manifest.json")));
        ASSERT_TRUE(mf.open(QIODevice::WriteOnly));
        mf.write(R"json({
            "id": "mock-async-lrc",
            "name": "Mock Async Lyrics",
            "version": "1.0.0",
            "entry": "main.js",
            "permissions": []
        })json");
    }
    {
        QFile js(QDir(pDir).filePath(QStringLiteral("main.js")));
        ASSERT_TRUE(js.open(QIODevice::WriteOnly));
        js.write(R"js(
            function searchLyrics(q) {
                return [{
                    title: q.title,
                    artist: q.artist,
                    durationSec: 186.0,
                    synced: true,
                    lyrics: "[00:02.00]Async worker lyric line"
                }];
            }
        )js");
    }

    PluginManager::setPluginsDirForTests(pluginsDir);
    PluginManager pm;
    pm.setPluginEnabled(QStringLiteral("mock-async-lrc"), true);
    ASSERT_EQ(pm.enabledCount(), 1);

    AppSettings settings;
    settings.setOnlineSourceLrclib(false);
    settings.setOnlineSourcePlugins(true);

    OnlineEnrichmentClient client;
    client.searchLyrics(QStringLiteral("far in the blue sky"), QStringLiteral("Saikoro"), {}, 185.5, &pm);
    // Must return immediately while the worker thread evaluates the plugin.
    EXPECT_TRUE(client.lyricsSearching());

    waitForSignal(client, &OnlineEnrichmentClient::lyricsSearchFinished);
    EXPECT_FALSE(client.lyricsSearching());
    ASSERT_EQ(client.lyricsResults().size(), 1);
    const QVariantMap hit = client.lyricsResults().first().toMap();
    EXPECT_EQ(hit.value(QStringLiteral("source")).toString(), QStringLiteral("Mock Async Lyrics"));
    EXPECT_NEAR(hit.value(QStringLiteral("durationDeltaSec")).toDouble(), 0.5, 0.05);
    EXPECT_FALSE(hit.value(QStringLiteral("artistMismatch")).toBool());

    PluginManager::setPluginsDirForTests({});
}

} // namespace
} // namespace opus::ui
