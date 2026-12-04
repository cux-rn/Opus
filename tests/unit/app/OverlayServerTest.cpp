// SPDX-License-Identifier: GPL-3.0-or-later
#include "OverlayServer.h"

#include <gtest/gtest.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QEventLoop>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>
#include <QtNetwork/QHostAddress>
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

QByteArray httpGet(std::uint16_t port, const QByteArray& path) {
    QTcpSocket sock;
    sock.connectToHost(QHostAddress::LocalHost, port);
    if (!sock.waitForConnected(2000)) {
        return {};
    }
    sock.write("GET " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n");
    sock.flush();

    QByteArray response;
    QEventLoop loop;
    QObject::connect(&sock, &QTcpSocket::readyRead, &loop, [&] { response.append(sock.readAll()); });
    QObject::connect(&sock, &QTcpSocket::disconnected, &loop, &QEventLoop::quit);
    QTimer::singleShot(2000, &loop, &QEventLoop::quit);
    loop.exec();
    response.append(sock.readAll());
    return response;
}

TEST(OverlayServerTest, ServesObsHtmlJsonStateAndCoverOverLocalhost) {
    ensureApp();

    OverlayServer::StateSnapshot snap;
    snap.hasTrack = true;
    snap.playing = true;
    snap.title = QStringLiteral("幽雅に咲かせ、墨染の桜");
    snap.artist = QStringLiteral("ZUN");
    snap.format = QStringLiteral("FLAC · 24 bit / 96 kHz");
    snap.positionSeconds = 42.5;
    snap.durationSeconds = 180.0;
    snap.speed = 1.0;
    snap.accentHex = QStringLiteral("#fa2d48");
    snap.lyric = QStringLiteral("散りゆく花びら");
    snap.lyricTranslation = QStringLiteral("Falling petals");
    snap.hasCover = true;
    snap.coverSeq = 7;

    const QByteArray fakePng("\x89PNG\r\n\x1a\nTEST", 12);
    OverlayServer server([&] { return snap; },
                         [&] { return std::pair<QByteArray, QByteArray>{fakePng, "image/png"}; });
    ASSERT_TRUE(server.start(0));
    ASSERT_TRUE(server.isRunning());
    ASSERT_GT(server.port(), 0u);

    // 1. HTML overlay page
    const QByteArray htmlResp = httpGet(server.port(), "/");
    EXPECT_TRUE(htmlResp.startsWith("HTTP/1.1 200 OK"));
    EXPECT_NE(htmlResp.indexOf("Opus OBS Overlay"), -1);
    EXPECT_NE(htmlResp.indexOf("/api/state"), -1);

    // 2. Live JSON state
    const QByteArray apiResp = httpGet(server.port(), "/api/state");
    ASSERT_TRUE(apiResp.startsWith("HTTP/1.1 200 OK"));
    const qsizetype bodyPos = apiResp.indexOf("\r\n\r\n");
    ASSERT_GT(bodyPos, 0);
    const QJsonObject obj = QJsonDocument::fromJson(apiResp.mid(bodyPos + 4)).object();
    EXPECT_TRUE(obj.value(QStringLiteral("hasTrack")).toBool());
    EXPECT_TRUE(obj.value(QStringLiteral("playing")).toBool());
    EXPECT_EQ(obj.value(QStringLiteral("title")).toString(), snap.title);
    EXPECT_EQ(obj.value(QStringLiteral("lyric")).toString(), snap.lyric);
    EXPECT_EQ(obj.value(QStringLiteral("coverSeq")).toInt(), 7);

    // 3. Cover endpoint
    const QByteArray coverResp = httpGet(server.port(), "/cover?seq=7");
    ASSERT_TRUE(coverResp.startsWith("HTTP/1.1 200 OK"));
    EXPECT_NE(coverResp.indexOf("image/png"), -1);
    EXPECT_TRUE(coverResp.endsWith(fakePng));

    // 4. Unknown path -> 404
    const QByteArray notFoundResp = httpGet(server.port(), "/nope");
    EXPECT_TRUE(notFoundResp.startsWith("HTTP/1.1 404 Not Found"));
}

QByteArray httpPost(std::uint16_t port, const QByteArray& path, const QByteArray& pinHeader = {}) {
    QTcpSocket sock;
    sock.connectToHost(QHostAddress::LocalHost, port);
    if (!sock.waitForConnected(2000)) {
        return {};
    }
    QByteArray req = "POST " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 0\r\n";
    if (!pinHeader.isEmpty()) {
        req += "X-Opus-Pin: " + pinHeader + "\r\n";
    }
    req += "Connection: close\r\n\r\n";
    sock.write(req);
    sock.flush();

    QByteArray response;
    QEventLoop loop;
    QObject::connect(&sock, &QTcpSocket::readyRead, &loop, [&] { response.append(sock.readAll()); });
    QObject::connect(&sock, &QTcpSocket::disconnected, &loop, &QEventLoop::quit);
    QTimer::singleShot(2000, &loop, &QEventLoop::quit);
    loop.exec();
    response.append(sock.readAll());
    return response;
}

TEST(OverlayServerTest, WebRemoteControlEnforcesPinAndDispatchesCommands) {
    ensureApp();

    QString lastAction;
    double lastValue = -1.0;
    OverlayServer server([] { return OverlayServer::StateSnapshot{}; },
                         [] { return std::pair<QByteArray, QByteArray>{}; },
                         [&](const QString& action, double value) {
                             lastAction = action;
                             lastValue = value;
                             return action == QLatin1String("toggle") || action == QLatin1String("speed");
                         });
    ASSERT_TRUE(server.start(0, false, QStringLiteral("654321")));

    // Mobile remote HTML page loads cleanly
    const QByteArray remoteHtml = httpGet(server.port(), "/remote");
    EXPECT_TRUE(remoteHtml.startsWith("HTTP/1.1 200 OK"));
    EXPECT_NE(remoteHtml.indexOf("Opus Web Remote"), -1);

    // Missing or wrong PIN rejected with 403
    EXPECT_TRUE(httpPost(server.port(), "/api/control/toggle").startsWith("HTTP/1.1 403 Forbidden"));
    EXPECT_TRUE(
        httpPost(server.port(), "/api/control/toggle", "000000").startsWith("HTTP/1.1 403 Forbidden"));
    EXPECT_TRUE(lastAction.isEmpty());

    // Valid PIN header dispatches control action + numeric value
    EXPECT_TRUE(httpPost(server.port(), "/api/control/speed?v=1.25", "654321").startsWith("HTTP/1.1 200 OK"));
    EXPECT_EQ(lastAction, QStringLiteral("speed"));
    EXPECT_DOUBLE_EQ(lastValue, 1.25);
}

TEST(OverlayServerTest, SharedLibrarySearchPlayRangeStreamAndListenRoomWork) {
    ensureApp();
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString flacPath = dir.filePath(QStringLiteral("shared.flac"));
    {
        QFile f(flacPath);
        ASSERT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("fLaC_SHARED_AUDIO_PAYLOAD");
    }

    int playedEntry = -1;
    OverlayServer server([] { return OverlayServer::StateSnapshot{}; },
                         [] { return std::pair<QByteArray, QByteArray>{}; });
    server.setSharedLibraryProviders(
        [](const QString& q, int) {
            std::vector<OverlayServer::SharedTrack> res;
            if (q.isEmpty() || q.contains(QLatin1String("freedom"), Qt::CaseInsensitive)) {
                res.push_back({7, QStringLiteral("Freedom Dive"), QStringLiteral("xi"),
                               QStringLiteral("Parousia"), 265.0});
            }
            return res;
        },
        [flacPath](int idx) { return idx == 7 ? flacPath : QString(); }, [flacPath]() { return flacPath; },
        [&playedEntry](int idx) {
            playedEntry = idx;
            return idx == 7;
        });
    ASSERT_TRUE(server.start(0, false, QStringLiteral("246810")));

    // 1. Listen Together room HTML
    const QByteArray roomHtml = httpGet(server.port(), "/room");
    EXPECT_TRUE(roomHtml.startsWith("HTTP/1.1 200 OK"));
    EXPECT_NE(roomHtml.indexOf("Opus Listen Together"), -1);

    // 2. Shared library enforces PIN and returns JSON tracks
    EXPECT_TRUE(httpGet(server.port(), "/api/library?q=freedom").startsWith("HTTP/1.1 403 Forbidden"));
    const QByteArray libResp = httpGet(server.port(), "/api/library?q=freedom&pin=246810");
    EXPECT_TRUE(libResp.startsWith("HTTP/1.1 200 OK"));
    const qsizetype sep = libResp.indexOf("\r\n\r\n");
    ASSERT_GT(sep, 0);
    const QJsonObject libJson = QJsonDocument::fromJson(libResp.mid(sep + 4)).object();
    const QJsonArray tracks = libJson.value(QStringLiteral("tracks")).toArray();
    ASSERT_EQ(tracks.size(), 1);
    EXPECT_EQ(tracks.at(0).toObject().value(QStringLiteral("title")).toString(),
              QStringLiteral("Freedom Dive"));

    // 3. Remote play-from-library dispatches entry index
    EXPECT_TRUE(httpPost(server.port(), "/api/play?entry=7", "246810").startsWith("HTTP/1.1 200 OK"));
    EXPECT_EQ(playedEntry, 7);

    // 4. Shared audio stream + /api/stream/current serve byte ranges (206 Partial Content)
    QTcpSocket sock;
    sock.connectToHost(QHostAddress::LocalHost, server.port());
    ASSERT_TRUE(sock.waitForConnected(2000));
    sock.write("GET /api/stream/current?pin=246810 HTTP/1.1\r\nHost: 127.0.0.1\r\n"
               "Range: bytes=5-10\r\nConnection: close\r\n\r\n");
    sock.flush();
    QByteArray streamResp;
    QEventLoop loop;
    QObject::connect(&sock, &QTcpSocket::readyRead, &loop, [&] { streamResp.append(sock.readAll()); });
    QObject::connect(&sock, &QTcpSocket::disconnected, &loop, &QEventLoop::quit);
    QTimer::singleShot(2000, &loop, &QEventLoop::quit);
    loop.exec();
    streamResp.append(sock.readAll());
    EXPECT_TRUE(streamResp.startsWith("HTTP/1.1 206 Partial Content"));
    EXPECT_TRUE(streamResp.endsWith("SHARED"));
}

} // namespace
} // namespace opus::ui
