// SPDX-License-Identifier: GPL-3.0-or-later
#include "PluginManager.h"

#include <gtest/gtest.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QEventLoop>
#include <QtCore/QFile>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QTcpServer>
#include <QtNetwork/QTcpSocket>

namespace opus::ui {
namespace {

QCoreApplication& ensureApp() {
    static int argc = 1;
    static char name[] = "opus_ui_tests";
    static char* argv[] = {name, nullptr};
    static QCoreApplication instance(argc, argv);
    return instance;
}

TEST(PluginManagerTest, EnforcesPermissionsIsolatesStorageAndQueriesProviders) {
    ensureApp();
    QTemporaryDir temp;
    ASSERT_TRUE(temp.isValid());
    PluginManager::setPluginsDirForTests(temp.path());

    // Loopback HTTP server for testing opt-in plugin network permission
    QTcpServer httpSrv;
    ASSERT_TRUE(httpSrv.listen(QHostAddress::LocalHost, 0));
    QObject::connect(&httpSrv, &QTcpServer::newConnection, &httpSrv, [&httpSrv] {
        while (QTcpSocket* sock = httpSrv.nextPendingConnection()) {
            QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock] {
                (void)sock->readAll();
                const QByteArray body = "[00:01.00]Hello from Plugin HTTP";
                sock->write("HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: " +
                            QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                sock->flush();
                sock->disconnectFromHost();
            });
            QObject::connect(sock, &QTcpSocket::disconnected, sock, &QTcpSocket::deleteLater);
        }
    });

    // 1. Restricted plugin WITHOUT network permission
    const QString restrictedDir = QDir(temp.path()).filePath(QStringLiteral("restricted"));
    ASSERT_TRUE(QDir().mkpath(restrictedDir));
    {
        QFile mf(QDir(restrictedDir).filePath(QStringLiteral("manifest.json")));
        ASSERT_TRUE(mf.open(QIODevice::WriteOnly));
        mf.write(R"({"id":"restricted","name":"Restricted","permissions":["storage"]})");
    }
    {
        QFile sf(QDir(restrictedDir).filePath(QStringLiteral("main.js")));
        ASSERT_TRUE(sf.open(QIODevice::WriteOnly));
        sf.write(QString::fromUtf8(R"JS(
function onLoad() {
  var r = opus.httpGet("http://127.0.0.1:%1/lrc");
  opus.storageSet("netDenied", r.ok ? "no" : r.error);
}
)JS")
                     .arg(httpSrv.serverPort())
                     .toUtf8());
    }

    // 2. Lyrics & Metadata provider plugin WITH network + playback.read + storage permissions
    const QString providerDir = QDir(temp.path()).filePath(QStringLiteral("lrc-provider"));
    ASSERT_TRUE(QDir().mkpath(providerDir));
    {
        QFile mf(QDir(providerDir).filePath(QStringLiteral("manifest.json")));
        ASSERT_TRUE(mf.open(QIODevice::WriteOnly));
        mf.write(
            R"({"id":"lrc-provider","name":"Demo Lyrics","permissions":["playback.read","network","storage"]})");
    }
    {
        QFile sf(QDir(providerDir).filePath(QStringLiteral("main.js")));
        ASSERT_TRUE(sf.open(QIODevice::WriteOnly));
        sf.write(QString::fromUtf8(R"JS(
function onTrackChanged(track) {
  opus.storageSet("seenTitle", track.title);
}
function searchLyrics(q) {
  var r = opus.httpGet("http://127.0.0.1:%1/lrc");
  return r.ok ? [{ title: q.title, artist: q.artist, synced: true, lyrics: r.body }] : [];
}
function searchMetadata(q) {
  return [{ title: q.title + " (Remaster)", artist: q.artist, album: "Plugin Album", bpm: 185 }];
}
)JS")
                     .arg(httpSrv.serverPort())
                     .toUtf8());
    }

    PluginManager mgr;
    ASSERT_EQ(mgr.plugins().size(), 2);
    EXPECT_EQ(mgr.enabledCount(), 0); // Disabled by default (opt-in!)

    mgr.setPluginEnabled(QStringLiteral("restricted"), true);
    mgr.setPluginEnabled(QStringLiteral("lrc-provider"), true);
    EXPECT_EQ(mgr.enabledCount(), 2);

    // Restricted plugin's network request must have been denied and recorded in isolated storage.json
    {
        QFile st(QDir(restrictedDir).filePath(QStringLiteral("storage.json")));
        ASSERT_TRUE(st.open(QIODevice::ReadOnly));
        EXPECT_TRUE(st.readAll().contains("Permission denied: network"));
    }

    // Track event dispatched to lrc-provider (has playback.read)
    mgr.notifyTrackChanged({{QStringLiteral("title"), QStringLiteral("Freedom Dive")}});
    {
        QFile st(QDir(providerDir).filePath(QStringLiteral("storage.json")));
        ASSERT_TRUE(st.open(QIODevice::ReadOnly));
        EXPECT_TRUE(st.readAll().contains("Freedom Dive"));
    }

    // Online lyrics & metadata provider queries return structured plugin candidates
    const QVariantList lrcs = mgr.queryPluginLyrics(QStringLiteral("Freedom Dive"), QStringLiteral("xi"));
    ASSERT_EQ(lrcs.size(), 1);
    EXPECT_EQ(lrcs.at(0).toMap().value(QStringLiteral("lyrics")).toString(),
              QStringLiteral("[00:01.00]Hello from Plugin HTTP"));

    const QVariantList metas = mgr.queryPluginMetadata(QStringLiteral("Freedom Dive"), QStringLiteral("xi"));
    ASSERT_EQ(metas.size(), 1);
    EXPECT_EQ(metas.at(0).toMap().value(QStringLiteral("album")).toString(), QStringLiteral("Plugin Album"));

    // Sample plugin installer creates a disabled starter plugin
    EXPECT_TRUE(mgr.installSamplePlugin());
    EXPECT_EQ(mgr.plugins().size(), 3);

    PluginManager::setPluginsDirForTests({});
}

TEST(PluginManagerTest, SearchesOnlineTracksAsynchronouslyFromEnabledPlugin) {
    ensureApp();
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    PluginManager::setPluginsDirForTests(tmp.path());

    const QString streamDir = tmp.filePath(QStringLiteral("mock-stream"));
    ASSERT_TRUE(QDir().mkpath(streamDir));
    {
        QFile mf(QDir(streamDir).filePath(QStringLiteral("manifest.json")));
        ASSERT_TRUE(mf.open(QIODevice::WriteOnly));
        mf.write(R"json({
            "id": "mock-stream",
            "name": "Mock Stream",
            "version": "1.0.0",
            "entry": "main.js",
            "permissions": []
        })json");
    }
    {
        QFile js(QDir(streamDir).filePath(QStringLiteral("main.js")));
        ASSERT_TRUE(js.open(QIODevice::WriteOnly));
        js.write(R"js(
            function searchTracks(q) {
                return [{
                    id: "1",
                    title: q.keyword + " Live",
                    artist: "Demo Artist",
                    duration: 195,
                    streamUrl: "https://example.org/demo.mp3"
                }];
            }
        )js");
    }

    PluginManager mgr;
    EXPECT_FALSE(mgr.hasOnlineTrackPlugins());
    mgr.setPluginEnabled(QStringLiteral("mock-stream"), true);
    EXPECT_TRUE(mgr.hasOnlineTrackPlugins());

    mgr.searchOnlineTracks(QStringLiteral("Bloom"));
    EXPECT_TRUE(mgr.onlineTracksSearching());

    QEventLoop loop;
    QObject::connect(&mgr, &PluginManager::onlineTracksChanged, &loop, [&]() {
        if (!mgr.onlineTracksSearching()) {
            loop.quit();
        }
    });
    QTimer::singleShot(4000, &loop, &QEventLoop::quit);
    if (mgr.onlineTracksSearching()) {
        loop.exec();
    }

    EXPECT_FALSE(mgr.onlineTracksSearching());
    ASSERT_EQ(mgr.onlineTrackResults().size(), 1);
    const QVariantMap hit = mgr.onlineTrackResults().first().toMap();
    EXPECT_EQ(hit.value(QStringLiteral("title")).toString(), QStringLiteral("Bloom Live"));
    EXPECT_EQ(hit.value(QStringLiteral("source")).toString(), QStringLiteral("Mock Stream"));

    PluginManager::setPluginsDirForTests({});
}

TEST(PluginManagerTest, ParsesSettingsSchemaPersistsStorageAndRunsConfigAction) {
    ensureApp();
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    PluginManager::setPluginsDirForTests(tmp.path());

    const QString cfgDir = tmp.filePath(QStringLiteral("cfg-plugin"));
    ASSERT_TRUE(QDir().mkpath(cfgDir));
    {
        QFile mf(QDir(cfgDir).filePath(QStringLiteral("manifest.json")));
        ASSERT_TRUE(mf.open(QIODevice::WriteOnly));
        mf.write(R"json({
            "id": "cfg-plugin",
            "name": "Configurable Plugin",
            "version": "1.0.0",
            "entry": "main.js",
            "permissions": ["storage"],
            "settings": [
                { "key": "api_token", "label": "Token", "type": "secret", "placeholder": "Paste token" },
                { "key": "quality", "label": "Quality", "type": "select", "default": "high",
                  "options": [{ "value": "std", "label": "Standard" }, { "value": "high", "label": "High" }] }
            ],
            "actions": [
                { "id": "verify", "label": "Verify" }
            ]
        })json");
    }
    {
        QFile js(QDir(cfgDir).filePath(QStringLiteral("main.js")));
        ASSERT_TRUE(js.open(QIODevice::WriteOnly));
        js.write(R"js(
            function onConfigAction(id) {
                if (id !== "verify") return { ok: false, message: "unknown" };
                var tok = opus.storageGet("api_token");
                var q = opus.storageGet("quality");
                return { ok: tok === "abc123", message: "tok=" + tok + ",q=" + q };
            }
        )js");
    }

    PluginManager mgr;
    ASSERT_EQ(mgr.plugins().size(), 1);
    const QVariantMap info = mgr.plugins().first().toMap();
    EXPECT_TRUE(info.value(QStringLiteral("configurable")).toBool());
    EXPECT_EQ(info.value(QStringLiteral("settings")).toList().size(), 2);
    EXPECT_EQ(info.value(QStringLiteral("actions")).toList().size(), 1);

    ASSERT_TRUE(mgr.savePluginStorageValues(QStringLiteral("cfg-plugin"),
                                            {{QStringLiteral("api_token"), QStringLiteral("abc123")},
                                             {QStringLiteral("quality"), QStringLiteral("high")}}));
    const QVariantMap stored = mgr.pluginStorageValues(QStringLiteral("cfg-plugin"));
    EXPECT_EQ(stored.value(QStringLiteral("api_token")).toString(), QStringLiteral("abc123"));
    EXPECT_EQ(stored.value(QStringLiteral("quality")).toString(), QStringLiteral("high"));

    mgr.setPluginEnabled(QStringLiteral("cfg-plugin"), true);
    mgr.runPluginAction(QStringLiteral("cfg-plugin"), QStringLiteral("verify"));

    QEventLoop loop;
    QObject::connect(&mgr, &PluginManager::pluginActionChanged, &loop, [&]() {
        if (!mgr.pluginActionRunning()) {
            loop.quit();
        }
    });
    QTimer::singleShot(4000, &loop, &QEventLoop::quit);
    if (mgr.pluginActionRunning()) {
        loop.exec();
    }

    EXPECT_FALSE(mgr.pluginActionRunning());
    EXPECT_TRUE(mgr.pluginActionOk());
    EXPECT_EQ(mgr.pluginActionMessage(), QStringLiteral("tok=abc123,q=high"));

    PluginManager::setPluginsDirForTests({});
}

TEST(PluginManagerTest, LoadsAccountPlaylistsTracksAndMd5Helper) {
    ensureApp();
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    PluginManager::setPluginsDirForTests(tmp.path());

    const QString plDir = tmp.filePath(QStringLiteral("cloud-pl"));
    ASSERT_TRUE(QDir().mkpath(plDir));
    {
        QFile mf(QDir(plDir).filePath(QStringLiteral("manifest.json")));
        ASSERT_TRUE(mf.open(QIODevice::WriteOnly));
        mf.write(R"json({
            "id": "cloud-pl",
            "name": "Cloud Music",
            "version": "1.0.0",
            "entry": "main.js",
            "permissions": ["storage"]
        })json");
    }
    {
        QFile js(QDir(plDir).filePath(QStringLiteral("main.js")));
        ASSERT_TRUE(js.open(QIODevice::WriteOnly));
        js.write(R"js(
            function listAccountPlaylists() {
                return {
                    ok: true,
                    accountName: "tester",
                    playlists: [
                        { id: "p1", name: "Favorites", trackCount: 2, creator: "tester" }
                    ]
                };
            }
            function loadAccountPlaylistTracks(pl) {
                var sig = opus.md5Hex("abc");
                return {
                    ok: true,
                    name: pl.name,
                    tracks: [
                        { id: "t1", title: "Song One", artist: "Artist A", badge: sig }
                    ]
                };
            }
        )js");
    }

    PluginManager mgr;
    mgr.setPluginEnabled(QStringLiteral("cloud-pl"), true);
    EXPECT_TRUE(mgr.hasAccountPlaylistPlugins());

    mgr.loadAccountPlaylists();
    {
        QEventLoop loop;
        QObject::connect(&mgr, &PluginManager::accountPlaylistsChanged, &loop, [&]() {
            if (!mgr.accountPlaylistsLoading()) {
                loop.quit();
            }
        });
        QTimer::singleShot(4000, &loop, &QEventLoop::quit);
        if (mgr.accountPlaylistsLoading()) {
            loop.exec();
        }
    }
    ASSERT_EQ(mgr.accountPlaylists().size(), 1);
    const QVariantMap pl = mgr.accountPlaylists().first().toMap();
    EXPECT_EQ(pl.value(QStringLiteral("name")).toString(), QStringLiteral("Favorites"));
    EXPECT_EQ(pl.value(QStringLiteral("pluginId")).toString(), QStringLiteral("cloud-pl"));

    mgr.openAccountPlaylist(pl);
    {
        QEventLoop loop;
        QObject::connect(&mgr, &PluginManager::accountPlaylistTracksChanged, &loop, [&]() {
            if (!mgr.accountPlaylistTracksLoading()) {
                loop.quit();
            }
        });
        QTimer::singleShot(4000, &loop, &QEventLoop::quit);
        if (mgr.accountPlaylistTracksLoading()) {
            loop.exec();
        }
    }
    ASSERT_EQ(mgr.accountPlaylistTracks().size(), 1);
    const QVariantMap trk = mgr.accountPlaylistTracks().first().toMap();
    EXPECT_EQ(trk.value(QStringLiteral("title")).toString(), QStringLiteral("Song One"));
    EXPECT_EQ(trk.value(QStringLiteral("badge")).toString(),
              QStringLiteral("900150983cd24fb0d6963f7d28e17f72"));

    mgr.closeAccountPlaylist();
    EXPECT_TRUE(mgr.accountPlaylistTracks().isEmpty());
    EXPECT_TRUE(mgr.activeCloudPlaylistName().isEmpty());

    PluginManager::setPluginsDirForTests({});
}

TEST(PluginManagerTest, SupportsCloudTrackLikeAndPlaylistEditLifecycle) {
    ensureApp();
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    PluginManager::setPluginsDirForTests(tmp.path());

    const QString plDir = tmp.filePath(QStringLiteral("cloud-rw"));
    ASSERT_TRUE(QDir().mkpath(plDir));
    {
        QFile mf(QDir(plDir).filePath(QStringLiteral("manifest.json")));
        ASSERT_TRUE(mf.open(QIODevice::WriteOnly));
        mf.write(R"json({
            "id": "cloud-rw",
            "name": "Cloud RW",
            "version": "1.0.0",
            "entry": "main.js",
            "permissions": ["storage"]
        })json");
    }
    {
        QFile js(QDir(plDir).filePath(QStringLiteral("main.js")));
        ASSERT_TRUE(js.open(QIODevice::WriteOnly));
        js.write(R"js(
            function listAccountPlaylists() {
                return {
                    ok: true,
                    accountName: "u1",
                    likedTrackIds: ["100"],
                    playlists: [
                        { id: "sub1", name: "Subscribed", trackCount: 5, canEdit: false, isFavorite: false },
                        { id: "own1", name: "Custom List", trackCount: 3, canEdit: true, isFavorite: false },
                        { id: "fav1", name: "Liked Songs", trackCount: 1, canEdit: true, isFavorite: true }
                    ]
                };
            }
            function loadAccountPlaylistTracks(pl) {
                return {
                    ok: true,
                    name: pl.name,
                    tracks: [{ id: "100", title: "Existing Song", artist: "A" }]
                };
            }
            function toggleAccountLike(req) {
                if (req.trackId === "fail-id") {
                    return { ok: false, error: "auth expired" };
                }
                return { ok: true, liked: !!req.like, message: req.like ? "liked" : "unliked" };
            }
            function modifyAccountPlaylistTrack(req) {
                if (req.op === "add" && req.trackId === "100") {
                    return { ok: true, alreadyExists: true, message: "duplicate" };
                }
                return { ok: true, message: req.op + ":" + req.playlistId + ":" + req.trackId };
            }
        )js");
    }

    PluginManager mgr;
    mgr.setPluginEnabled(QStringLiteral("cloud-rw"), true);
    EXPECT_TRUE(mgr.pluginSupportsCloudLike(QStringLiteral("cloud-rw")));
    EXPECT_TRUE(mgr.pluginSupportsCloudPlaylistEdit(QStringLiteral("cloud-rw")));

    auto waitDone = [&](auto isBusy, auto signal) {
        QEventLoop loop;
        QObject::connect(&mgr, signal, &loop, [&]() {
            if (!isBusy()) {
                loop.quit();
            }
        });
        QTimer::singleShot(4000, &loop, &QEventLoop::quit);
        if (isBusy()) {
            loop.exec();
        }
    };

    mgr.loadAccountPlaylists();
    waitDone([&] { return mgr.accountPlaylistsLoading(); }, &PluginManager::accountPlaylistsChanged);

    EXPECT_TRUE(mgr.isCloudTrackLiked(QStringLiteral("cloud-rw"), QStringLiteral("100")));
    EXPECT_FALSE(mgr.isCloudTrackLiked(QStringLiteral("cloud-rw"), QStringLiteral("200")));

    // Editable playlists filter excludes subscribed playlists and puts favorite playlist first.
    const QVariantList editable = mgr.editableAccountPlaylists(QStringLiteral("cloud-rw"));
    ASSERT_EQ(editable.size(), 2);
    EXPECT_EQ(editable.at(0).toMap().value(QStringLiteral("id")).toString(), QStringLiteral("fav1"));
    EXPECT_EQ(editable.at(1).toMap().value(QStringLiteral("id")).toString(), QStringLiteral("own1"));

    // Toggle like on a new track succeeds and updates liked state.
    const QVariantMap trk200{{QStringLiteral("pluginId"), QStringLiteral("cloud-rw")},
                             {QStringLiteral("id"), QStringLiteral("200")},
                             {QStringLiteral("title"), QStringLiteral("New Track")}};
    mgr.toggleCloudTrackLike(trk200);
    EXPECT_TRUE(mgr.isCloudTrackLiked(QStringLiteral("cloud-rw"), QStringLiteral("200"))); // optimistic
    waitDone([&] { return mgr.cloudActionRunning(); }, &PluginManager::cloudActionChanged);
    EXPECT_TRUE(mgr.cloudActionOk());
    EXPECT_TRUE(mgr.isCloudTrackLiked(QStringLiteral("cloud-rw"), QStringLiteral("200")));

    // Failed like rolls back optimistic state cleanly.
    const QVariantMap trkFail{{QStringLiteral("pluginId"), QStringLiteral("cloud-rw")},
                              {QStringLiteral("id"), QStringLiteral("fail-id")},
                              {QStringLiteral("title"), QStringLiteral("Fail Track")}};
    mgr.toggleCloudTrackLike(trkFail);
    waitDone([&] { return mgr.cloudActionRunning(); }, &PluginManager::cloudActionChanged);
    EXPECT_FALSE(mgr.cloudActionOk());
    EXPECT_FALSE(mgr.isCloudTrackLiked(QStringLiteral("cloud-rw"), QStringLiteral("fail-id")));

    // Open editable playlist, add track, then remove track.
    mgr.openAccountPlaylist(editable.at(1).toMap());
    waitDone([&] { return mgr.accountPlaylistTracksLoading(); },
             &PluginManager::accountPlaylistTracksChanged);
    EXPECT_TRUE(mgr.activeCloudPlaylistEditable());
    ASSERT_EQ(mgr.accountPlaylistTracks().size(), 1);

    mgr.addTrackToCloudPlaylist(trk200, editable.at(1).toMap());
    waitDone([&] { return mgr.cloudActionRunning(); }, &PluginManager::cloudActionChanged);
    EXPECT_TRUE(mgr.cloudActionOk());
    EXPECT_EQ(mgr.accountPlaylistTracks().size(), 2);

    mgr.removeTrackFromCloudPlaylist(trk200, QStringLiteral("own1"));
    waitDone([&] { return mgr.cloudActionRunning(); }, &PluginManager::cloudActionChanged);
    EXPECT_TRUE(mgr.cloudActionOk());
    EXPECT_EQ(mgr.accountPlaylistTracks().size(), 1);

    PluginManager::setPluginsDirForTests({});
}

TEST(PluginManagerTest, MultiPlatformSearchFilterPartialAuthErrorsAndCacheStats) {
    ensureApp();
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    PluginManager::setPluginsDirForTests(tmp.path());

    // Platform A: healthy playlists + search
    {
        const QString dirA = QDir(tmp.path()).filePath(QStringLiteral("plat-a"));
        ASSERT_TRUE(QDir().mkpath(dirA));
        QFile mf(QDir(dirA).filePath(QStringLiteral("manifest.json")));
        ASSERT_TRUE(mf.open(QIODevice::WriteOnly));
        mf.write(
            R"({"id":"plat-a","name":"Platform A","version":"1.0.0","entry":"main.js","permissions":[]})");
        QFile js(QDir(dirA).filePath(QStringLiteral("main.js")));
        ASSERT_TRUE(js.open(QIODevice::WriteOnly));
        js.write(R"js(
            function searchTracks(q) {
                return [{ id: "a1", title: "Alpha " + q.keyword, artist: "Artist A", duration: 180 }];
            }
            function listAccountPlaylists() {
                return { ok: true, playlists: [{ id: "pa1", name: "List A", trackCount: 2 }] };
            }
        )js");
    }
    // Platform B: expired auth + search
    {
        const QString dirB = QDir(tmp.path()).filePath(QStringLiteral("plat-b"));
        ASSERT_TRUE(QDir().mkpath(dirB));
        QFile mf(QDir(dirB).filePath(QStringLiteral("manifest.json")));
        ASSERT_TRUE(mf.open(QIODevice::WriteOnly));
        mf.write(
            R"({"id":"plat-b","name":"Platform B","version":"1.0.0","entry":"main.js","permissions":[]})");
        QFile js(QDir(dirB).filePath(QStringLiteral("main.js")));
        ASSERT_TRUE(js.open(QIODevice::WriteOnly));
        js.write(R"js(
            function searchTracks(q) {
                return [{ id: "b1", title: "Beta " + q.keyword, artist: "Artist B", duration: 200 }];
            }
            function listAccountPlaylists() {
                return { ok: false, playlists: [], error: "Platform B cookie expired" };
            }
        )js");
    }

    PluginManager mgr;
    mgr.setPluginEnabled(QStringLiteral("plat-a"), true);
    mgr.setPluginEnabled(QStringLiteral("plat-b"), true);
    EXPECT_EQ(mgr.onlineTrackSources().size(), 2);

    auto waitDone = [&](auto isBusy, auto signal) {
        QEventLoop loop;
        QObject::connect(&mgr, signal, &loop, [&]() {
            if (!isBusy()) {
                loop.quit();
            }
        });
        QTimer::singleShot(4000, &loop, &QEventLoop::quit);
        if (isBusy()) {
            loop.exec();
        }
    };

    // Filtered search returns only Platform B tracks.
    mgr.searchOnlineTracks(QStringLiteral("Sky"), QStringLiteral("plat-b"));
    waitDone([&] { return mgr.onlineTracksSearching(); }, &PluginManager::onlineTracksChanged);
    ASSERT_EQ(mgr.onlineTrackResults().size(), 1);
    EXPECT_EQ(mgr.onlineTrackResults().at(0).toMap().value(QStringLiteral("pluginId")).toString(),
              QStringLiteral("plat-b"));

    // Partial auth failure: Platform A playlists load AND Platform B error is NOT silently swallowed.
    mgr.loadAccountPlaylists();
    waitDone([&] { return mgr.accountPlaylistsLoading(); }, &PluginManager::accountPlaylistsChanged);
    EXPECT_EQ(mgr.accountPlaylists().size(), 1);
    ASSERT_EQ(mgr.accountPlaylistErrors().size(), 1);
    EXPECT_EQ(mgr.accountPlaylistErrors().at(0).toMap().value(QStringLiteral("pluginId")).toString(),
              QStringLiteral("plat-b"));

    // Cache stats reflect persisted cloud playlists.json and clearAllOnlineCaches() wipes it cleanly.
    {
        QEventLoop loop;
        QObject::connect(&mgr, &PluginManager::cacheStatsChanged, &loop, &QEventLoop::quit);
        QTimer::singleShot(3000, &loop, &QEventLoop::quit);
        mgr.refreshCacheStats();
        loop.exec();
    }
    EXPECT_GT(mgr.cacheStats().value(QStringLiteral("cloudBytes")).toLongLong(), 0);

    {
        QEventLoop loop;
        QObject::connect(&mgr, &PluginManager::cacheStatsChanged, &loop, &QEventLoop::quit);
        QTimer::singleShot(3000, &loop, &QEventLoop::quit);
        mgr.clearAllOnlineCaches();
        loop.exec();
    }
    EXPECT_EQ(mgr.cacheStats().value(QStringLiteral("cloudBytes")).toLongLong(), 0);

    PluginManager::setPluginsDirForTests({});
}

TEST(PluginManagerTest, CommercialSearchMultiEntityHistorySuggestionsAndArtistAlbumPages) {
    ensureApp();
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    PluginManager::setPluginsDirForTests(tmp.path());

    const QString plDir = tmp.filePath(QStringLiteral("comm-search"));
    ASSERT_TRUE(QDir().mkpath(plDir));
    {
        QFile mf(QDir(plDir).filePath(QStringLiteral("manifest.json")));
        ASSERT_TRUE(mf.open(QIODevice::WriteOnly));
        mf.write(R"json({
            "id": "comm-search",
            "name": "Commercial Mock",
            "version": "1.0.0",
            "entry": "main.js",
            "permissions": []
        })json");
    }
    {
        QFile js(QDir(plDir).filePath(QStringLiteral("main.js")));
        ASSERT_TRUE(js.open(QIODevice::WriteOnly));
        js.write(R"js(
            function searchTracks(q) {
                var off = Number((q && q.offset) || 0);
                var out = [];
                for (var i = 0; i < 6; ++i) {
                    var n = off + i + 1;
                    out.push({ id: "t" + n, title: q.keyword + " Song " + n, artist: "Jay", artistId: "ar1", album: "Fantasy", albumId: "al1", duration: 210 });
                }
                return out;
            }
            function searchArtists(q) {
                return [{ id: "ar1", name: q.keyword, alias: "Jay Chou", songCount: 500, albumCount: 40 }];
            }
            function searchAlbums(q) {
                return [{ id: "al1", name: q.keyword + " Album", artist: "Jay", artistId: "ar1", publishYear: "2001", trackCount: 10 }];
            }
            function searchPlaylists(q) {
                return [{ id: "pl1", name: q.keyword + " Mix", creator: "Curator", trackCount: 30, playCount: 120000 }];
            }
            function getArtistDetail(a) {
                return {
                    artist: { id: a.id || "ar1", name: a.name || "Jay", bio: "Singer-songwriter", songCount: 500, albumCount: 40 },
                    tracks: [{ id: "t1", title: "Nocturne", artist: "Jay", album: "November", duration: 226 }],
                    albums: [{ id: "al1", name: "Fantasy", artist: "Jay", publishYear: "2001", trackCount: 10 }]
                };
            }
            function getAlbumTracks(al) {
                return {
                    album: { id: al.id || "al1", name: "Fantasy", artist: "Jay", artistId: "ar1", publishYear: "2001", trackCount: 2 },
                    tracks: [
                        { id: "t1", title: "Love Before BC", artist: "Jay", duration: 234 },
                        { id: "t2", title: "Simple Love", artist: "Jay", duration: 270 }
                    ]
                };
            }
            function getSearchSuggestions(q) {
                return [
                    { text: q.keyword + " Artist", type: "artist", id: "ar1" },
                    { text: q.keyword + " Song", type: "track" }
                ];
            }
            function getHotSearchKeywords() {
                return ["Jay", "Ballads", "Hi-Res"];
            }
        )js");
    }

    PluginManager mgr;
    mgr.setPluginEnabled(QStringLiteral("comm-search"), true);
    mgr.clearOnlineSearchHistory();

    auto waitUntil = [&](auto isBusy, auto signal) {
        QEventLoop loop;
        QObject::connect(&mgr, signal, &loop, [&]() {
            if (!isBusy()) {
                loop.quit();
            }
        });
        QTimer::singleShot(4000, &loop, &QEventLoop::quit);
        if (isBusy()) {
            loop.exec();
        }
    };

    // 1. Track search + pagination + search history recording.
    mgr.searchOnline(QStringLiteral("Jay"), QStringLiteral("track"), {}, false);
    waitUntil([&] { return mgr.onlineTracksSearching(); }, &PluginManager::onlineTracksChanged);
    EXPECT_EQ(mgr.onlineTrackResults().size(), 6);
    EXPECT_TRUE(mgr.onlineSearchCanLoadMore());
    ASSERT_FALSE(mgr.onlineSearchHistory().isEmpty());
    EXPECT_EQ(mgr.onlineSearchHistory().first(), QStringLiteral("Jay"));

    mgr.searchOnline(QStringLiteral("Jay"), QStringLiteral("track"), {}, true);
    waitUntil([&] { return mgr.onlineTracksSearching(); }, &PluginManager::onlineTracksChanged);
    EXPECT_EQ(mgr.onlineTrackResults().size(), 12);

    // 2. Artist / Album / Playlist search tabs.
    mgr.searchOnline(QStringLiteral("Jay"), QStringLiteral("artist"), {}, false);
    waitUntil([&] { return mgr.onlineTracksSearching(); }, &PluginManager::onlineTracksChanged);
    ASSERT_EQ(mgr.onlineArtistResults().size(), 1);
    EXPECT_EQ(mgr.onlineArtistResults().first().toMap().value(QStringLiteral("id")).toString(),
              QStringLiteral("ar1"));

    mgr.searchOnline(QStringLiteral("Fantasy"), QStringLiteral("album"), {}, false);
    waitUntil([&] { return mgr.onlineTracksSearching(); }, &PluginManager::onlineTracksChanged);
    ASSERT_EQ(mgr.onlineAlbumResults().size(), 1);

    mgr.searchOnline(QStringLiteral("Chill"), QStringLiteral("playlist"), {}, false);
    waitUntil([&] { return mgr.onlineTracksSearching(); }, &PluginManager::onlineTracksChanged);
    ASSERT_EQ(mgr.onlinePlaylistResults().size(), 1);

    // 3. Live suggestions & trending keywords.
    {
        QEventLoop loop;
        QObject::connect(&mgr, &PluginManager::onlineSuggestionsChanged, &loop, [&]() {
            if (!mgr.onlineSearchSuggestions().isEmpty()) {
                loop.quit();
            }
        });
        QTimer::singleShot(3000, &loop, &QEventLoop::quit);
        mgr.requestOnlineSearchSuggestions(QStringLiteral("Ja"));
        if (mgr.onlineSearchSuggestions().isEmpty()) {
            loop.exec();
        }
    }
    EXPECT_EQ(mgr.onlineSearchSuggestions().size(), 2);

    {
        QEventLoop loop;
        QObject::connect(&mgr, &PluginManager::onlineHotKeywordsChanged, &loop, [&]() {
            if (!mgr.onlineHotKeywords().isEmpty()) {
                loop.quit();
            }
        });
        QTimer::singleShot(3000, &loop, &QEventLoop::quit);
        mgr.loadOnlineHotKeywords();
        if (mgr.onlineHotKeywords().isEmpty()) {
            loop.exec();
        }
    }
    EXPECT_EQ(mgr.onlineHotKeywords().size(), 3);

    // 4. Open Artist Page by name (resolves artistId via searchArtists + loads top songs & albums).
    mgr.openOnlineArtistByName(QStringLiteral("Jay"), QStringLiteral("comm-search"));
    waitUntil([&] { return mgr.onlineArtistLoading(); }, &PluginManager::onlineArtistChanged);
    EXPECT_TRUE(mgr.onlineArtistOpen());
    EXPECT_EQ(mgr.activeOnlineArtistTracks().size(), 1);
    EXPECT_EQ(mgr.activeOnlineArtistAlbums().size(), 1);

    // 5. Open Album Page from artist's albums list.
    mgr.openOnlineAlbum(mgr.activeOnlineArtistAlbums().first().toMap());
    waitUntil([&] { return mgr.onlineAlbumLoading(); }, &PluginManager::onlineAlbumChanged);
    EXPECT_TRUE(mgr.onlineAlbumOpen());
    EXPECT_EQ(mgr.activeOnlineAlbumTracks().size(), 2);

    mgr.closeOnlineAlbum();
    EXPECT_FALSE(mgr.onlineAlbumOpen());
    EXPECT_TRUE(mgr.onlineArtistOpen());
    mgr.closeOnlineArtist();
    EXPECT_FALSE(mgr.onlineArtistOpen());

    // 6. History removal & clear.
    mgr.removeOnlineSearchHistory(QStringLiteral("Chill"));
    EXPECT_FALSE(mgr.onlineSearchHistory().contains(QStringLiteral("Chill")));
    mgr.clearOnlineSearchHistory();
    EXPECT_TRUE(mgr.onlineSearchHistory().isEmpty());

    PluginManager::setPluginsDirForTests({});
}

} // namespace
} // namespace opus::ui
