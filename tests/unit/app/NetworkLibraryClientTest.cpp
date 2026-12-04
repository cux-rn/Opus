// SPDX-License-Identifier: GPL-3.0-or-later
#include "NetworkLibraryClient.h"

#include <gtest/gtest.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QEventLoop>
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

TEST(NetworkLibraryClientTest, ParsesSubsonicJellyfinAndWebDavPayloads) {
    // 1. Subsonic / Navidrome
    const QString token =
        NetworkLibraryClient::subsonicToken(QStringLiteral("sesame"), QStringLiteral("c19b2d"));
    EXPECT_EQ(token, QStringLiteral("26719a1196d2a940705a59634eb18eab"));

    const QByteArray subJson = R"({
      "subsonic-response": {
        "status": "ok",
        "version": "1.16.1",
        "searchResult3": {
          "song": [
            { "id": "tr-42", "title": "Freedom Dive", "artist": "xi", "album": "Parousia", "duration": 265 }
          ]
        }
      }
    })";
    QString err;
    const QVariantList subItems = NetworkLibraryClient::parseSubsonicResponse(
        subJson, QStringLiteral("https://navidrome.local"), QStringLiteral("alice"), QStringLiteral("c19b2d"),
        token, &err);
    EXPECT_TRUE(err.isEmpty());
    ASSERT_EQ(subItems.size(), 1);
    const QVariantMap s0 = subItems.at(0).toMap();
    EXPECT_EQ(s0.value(QStringLiteral("title")).toString(), QStringLiteral("Freedom Dive"));
    EXPECT_EQ(s0.value(QStringLiteral("artist")).toString(), QStringLiteral("xi"));
    EXPECT_DOUBLE_EQ(s0.value(QStringLiteral("duration")).toDouble(), 265.0);
    EXPECT_TRUE(
        s0.value(QStringLiteral("streamUrl")).toString().contains(QStringLiteral("/rest/stream?id=tr-42")));

    // 2. Jellyfin / Emby
    const QByteArray jfJson = R"({
      "Items": [
        { "Id": "jf99", "Name": "Blue Zenith", "Artists": ["xi"], "Album": "World Fragments", "RunTimeTicks": 2500000000 }
      ]
    })";
    const QVariantList jfItems = NetworkLibraryClient::parseJellyfinResponse(
        jfJson, QStringLiteral("http://nas.local:8096/"), QStringLiteral("secret-key"), &err);
    EXPECT_TRUE(err.isEmpty());
    ASSERT_EQ(jfItems.size(), 1);
    const QVariantMap j0 = jfItems.at(0).toMap();
    EXPECT_EQ(j0.value(QStringLiteral("title")).toString(), QStringLiteral("Blue Zenith"));
    EXPECT_DOUBLE_EQ(j0.value(QStringLiteral("duration")).toDouble(), 250.0);
    EXPECT_EQ(j0.value(QStringLiteral("streamUrl")).toString(),
              QStringLiteral("http://nas.local:8096/Audio/jf99/stream?static=true&api_key=secret-key"));

    // 3. WebDAV / AList PROPFIND
    const QByteArray davXml = R"(<?xml version="1.0" encoding="utf-8"?>
<D:multistatus xmlns:D="DAV:">
  <D:response>
    <D:href>/music/</D:href>
    <D:propstat><D:prop><D:resourcetype><D:collection/></D:resourcetype></D:prop></D:propstat>
  </D:response>
  <D:response>
    <D:href>/music/FLAC%20Albums/</D:href>
    <D:propstat><D:prop><D:displayname>FLAC Albums</D:displayname><D:resourcetype><D:collection/></D:resourcetype></D:prop></D:propstat>
  </D:response>
  <D:response>
    <D:href>/music/01%20Song.flac</D:href>
    <D:propstat><D:prop><D:resourcetype/></D:prop></D:propstat>
  </D:response>
  <D:response>
    <D:href>/music/readme.txt</D:href>
    <D:propstat><D:prop><D:resourcetype/></D:prop></D:propstat>
  </D:response>
</D:multistatus>)";
    const QVariantList davItems =
        NetworkLibraryClient::parseWebDavPropfind(davXml, QStringLiteral("http://alist.local:5244/music/"),
                                                  QStringLiteral("user"), QStringLiteral("pass"), &err);
    EXPECT_TRUE(err.isEmpty());
    ASSERT_EQ(davItems.size(), 2); // skips self (/music/) and non-audio (readme.txt)
    EXPECT_TRUE(davItems.at(0).toMap().value(QStringLiteral("isDir")).toBool());
    EXPECT_EQ(davItems.at(0).toMap().value(QStringLiteral("title")).toString(),
              QStringLiteral("FLAC Albums"));
    EXPECT_FALSE(davItems.at(1).toMap().value(QStringLiteral("isDir")).toBool());
    EXPECT_EQ(davItems.at(1).toMap().value(QStringLiteral("title")).toString(), QStringLiteral("01 Song"));
    EXPECT_EQ(davItems.at(1).toMap().value(QStringLiteral("streamUrl")).toString(),
              QStringLiteral("http://user:pass@alist.local:5244/music/01%20Song.flac"));
}

TEST(NetworkLibraryClientTest, BrowsesLoopbackSubsonicAndWebDavServers) {
    ensureApp();
    QTcpServer server;
    ASSERT_TRUE(server.listen(QHostAddress::LocalHost, 0));

    QObject::connect(&server, &QTcpServer::newConnection, &server, [&server] {
        while (QTcpSocket* sock = server.nextPendingConnection()) {
            QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock] {
                const QByteArray req = sock->readAll();
                QByteArray body;
                QByteArray ctype = "application/json";
                QByteArray status = "200 OK";
                if (req.startsWith("PROPFIND ")) {
                    status = "207 Multi-Status";
                    ctype = "application/xml; charset=utf-8";
                    body = R"(<?xml version="1.0" encoding="utf-8"?>
<d:multistatus xmlns:d="DAV:">
  <d:response><d:href>/dav/</d:href><d:propstat><d:prop><d:resourcetype><d:collection/></d:resourcetype></d:prop></d:propstat></d:response>
  <d:response><d:href>/dav/Live.flac</d:href><d:propstat><d:prop><d:resourcetype/></d:prop></d:propstat></d:response>
</d:multistatus>)";
                } else {
                    body =
                        R"({"subsonic-response":{"status":"ok","randomSongs":{"song":[{"id":"s1","title":"Loopback Track","artist":"Tester","album":"Test","duration":180}]}}})";
                }
                const QByteArray resp = "HTTP/1.1 " + status + "\r\nContent-Type: " + ctype +
                                        "\r\nContent-Length: " + QByteArray::number(body.size()) +
                                        "\r\nConnection: close\r\n\r\n" + body;
                sock->write(resp);
                sock->flush();
                sock->disconnectFromHost();
            });
            QObject::connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
        }
    });

    const QString base = QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());
    NetworkLibraryClient client;

    auto waitDone = [&] {
        QEventLoop loop;
        QObject::connect(&client, &NetworkLibraryClient::busyChanged, &loop, [&] {
            if (!client.busy()) {
                loop.quit();
            }
        });
        QTimer::singleShot(4000, &loop, &QEventLoop::quit);
        if (client.busy()) {
            loop.exec();
        }
    };

    // Subsonic loopback
    client.browseServer(QStringLiteral("My Navidrome"), QStringLiteral("subsonic"), base,
                        QStringLiteral("admin"), QStringLiteral("pw"));
    waitDone();
    EXPECT_TRUE(client.error().isEmpty());
    ASSERT_EQ(client.items().size(), 1);
    EXPECT_EQ(client.items().at(0).toMap().value(QStringLiteral("title")).toString(),
              QStringLiteral("Loopback Track"));

    // WebDAV loopback
    client.browseServer(QStringLiteral("My AList"), QStringLiteral("webdav"), base + QStringLiteral("/dav"),
                        QStringLiteral("u"), QStringLiteral("p"));
    waitDone();
    EXPECT_TRUE(client.error().isEmpty());
    ASSERT_EQ(client.items().size(), 1);
    EXPECT_EQ(client.items().at(0).toMap().value(QStringLiteral("title")).toString(), QStringLiteral("Live"));
}

} // namespace
} // namespace opus::ui
