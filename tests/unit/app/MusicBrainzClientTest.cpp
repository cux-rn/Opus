// SPDX-License-Identifier: GPL-3.0-or-later
#include "MusicBrainzClient.h"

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

class MockMusicBrainzServer : public QObject {
public:
    explicit MockMusicBrainzServer(QObject* parent = nullptr)
        : QObject(parent) {
        connect(&m_server, &QTcpServer::newConnection, this, &MockMusicBrainzServer::onConnect);
    }

    bool start() { return m_server.listen(QHostAddress::LocalHost, 0); }
    [[nodiscard]] QString baseUrl() const {
        return QStringLiteral("http://127.0.0.1:%1").arg(m_server.serverPort());
    }

    int statusCode = 200;
    QByteArray responseJson;
    QByteArray lastRequestLine;
    QByteArray lastUserAgent;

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
                if (!lines.isEmpty()) {
                    lastRequestLine = lines.first().trimmed();
                }
                for (int i = 1; i < lines.size(); ++i) {
                    const QByteArray line = lines[i].trimmed();
                    if (line.toLower().startsWith("user-agent:")) {
                        lastUserAgent = line.mid(11).trimmed();
                    }
                }
                const QByteArray status =
                    statusCode == 200 ? "HTTP/1.1 200 OK\r\n" : "HTTP/1.1 503 Service Unavailable\r\n";
                sock->write(status + "Content-Type: application/json\r\nContent-Length: " +
                            QByteArray::number(responseJson.size()) + "\r\nConnection: close\r\n\r\n" +
                            responseJson);
                sock->flush();
                sock->disconnectFromHost();
            });
            connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
        }
    }

    QTcpServer m_server;
};

void waitForLookup(MusicBrainzClient& client, int timeoutMs = 3000) {
    QEventLoop loop;
    QObject::connect(&client, &MusicBrainzClient::lookupFinished, &loop, &QEventLoop::quit);
    QTimer::singleShot(timeoutMs, &loop, &QEventLoop::quit);
    loop.exec();
}

TEST(MusicBrainzClientTest, QueriesMusicBrainzApiAndParsesMultiArtistCandidates) {
    ensureApp();
    MockMusicBrainzServer server;
    server.responseJson = R"json({
        "recordings": [
            {
                "id": "rec-111",
                "score": 98,
                "title": "Freedom Dive",
                "artist-credit": [
                    { "name": "xi", "joinphrase": " feat. " },
                    { "artist": { "name": "Test Choir" }, "joinphrase": "" }
                ],
                "releases": [
                    { "id": "rel-222", "title": "Parousia", "date": "2011-08-13" }
                ]
            }
        ]
    })json";
    ASSERT_TRUE(server.start());

    MusicBrainzClient client;
    client.setBaseUrlForTests(server.baseUrl());
    client.lookupRecording(QStringLiteral("Freedom Dive"), QStringLiteral("xi"));
    waitForLookup(client);

    EXPECT_FALSE(client.searching());
    EXPECT_TRUE(client.error().isEmpty());
    EXPECT_TRUE(server.lastRequestLine.contains("/ws/2/recording/"));
    EXPECT_TRUE(server.lastRequestLine.contains("fmt=json"));
    EXPECT_TRUE(server.lastUserAgent.startsWith("Opus/"));

    ASSERT_EQ(client.results().size(), 1);
    const QVariantMap first = client.results().first().toMap();
    EXPECT_EQ(first.value(QStringLiteral("title")).toString(), QStringLiteral("Freedom Dive"));
    EXPECT_EQ(first.value(QStringLiteral("artist")).toString(), QStringLiteral("xi feat. Test Choir"));
    EXPECT_EQ(first.value(QStringLiteral("album")).toString(), QStringLiteral("Parousia"));
    EXPECT_EQ(first.value(QStringLiteral("date")).toString(), QStringLiteral("2011-08-13"));
    EXPECT_EQ(first.value(QStringLiteral("score")).toInt(), 98);
    EXPECT_EQ(first.value(QStringLiteral("coverArtUrl")).toString(),
              QStringLiteral("https://coverartarchive.org/release/rel-222/front-500"));
}

TEST(MusicBrainzClientTest, HandlesHttpErrorsGracefullyAndClearsState) {
    ensureApp();
    MockMusicBrainzServer server;
    server.statusCode = 503;
    server.responseJson = R"json({"error":"rate limited"})json";
    ASSERT_TRUE(server.start());

    MusicBrainzClient client;
    client.setBaseUrlForTests(server.baseUrl());
    client.lookupRecording(QStringLiteral("Test Song"), QStringLiteral("Artist"));
    waitForLookup(client);

    EXPECT_FALSE(client.searching());
    EXPECT_TRUE(client.results().isEmpty());
    EXPECT_TRUE(client.error().contains(QStringLiteral("503")));

    client.clear();
    EXPECT_TRUE(client.error().isEmpty());
    EXPECT_TRUE(client.results().isEmpty());
}

} // namespace
} // namespace opus::ui
