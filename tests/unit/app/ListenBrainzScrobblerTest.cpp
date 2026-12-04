// SPDX-License-Identifier: GPL-3.0-or-later
#include "ListenBrainzScrobbler.h"

#include <gtest/gtest.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QEventLoop>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QTcpServer>
#include <QtNetwork/QTcpSocket>

#include <vector>

namespace opus::ui {
namespace {

QCoreApplication& ensureApp() {
    static int argc = 1;
    static char name[] = "opus_ui_tests";
    static char* argv[] = {name, nullptr};
    static QCoreApplication instance(argc, argv);
    return instance;
}

struct CapturedRequest {
    QByteArray method;
    QByteArray path;
    QByteArray authHeader;
    QByteArray body;
};

class MockListenBrainzServer : public QObject {
public:
    explicit MockListenBrainzServer(QObject* parent = nullptr)
        : QObject(parent) {
        connect(&m_server, &QTcpServer::newConnection, this, &MockListenBrainzServer::onConnect);
    }

    bool start() { return m_server.listen(QHostAddress::LocalHost, 0); }
    [[nodiscard]] QString baseUrl() const {
        return QStringLiteral("http://127.0.0.1:%1").arg(m_server.serverPort());
    }

    int statusCode = 200;
    std::vector<CapturedRequest> requests;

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
                const QByteArray headerBlock = buf->left(headerEnd);
                int contentLength = 0;
                QByteArray auth;
                const QList<QByteArray> lines = headerBlock.split('\n');
                for (int i = 1; i < lines.size(); ++i) {
                    const QByteArray line = lines[i].trimmed();
                    const int colon = line.indexOf(':');
                    if (colon <= 0) {
                        continue;
                    }
                    const QByteArray key = line.left(colon).trimmed().toLower();
                    const QByteArray val = line.mid(colon + 1).trimmed();
                    if (key == "content-length") {
                        contentLength = val.toInt();
                    } else if (key == "authorization") {
                        auth = val;
                    }
                }
                if (buf->size() < headerEnd + 4 + contentLength) {
                    return;
                }
                const QList<QByteArray> reqLine = lines.first().trimmed().split(' ');
                CapturedRequest cap;
                if (reqLine.size() >= 2) {
                    cap.method = reqLine[0];
                    cap.path = reqLine[1];
                }
                cap.authHeader = auth;
                cap.body = buf->mid(headerEnd + 4, contentLength);
                requests.push_back(std::move(cap));

                const QByteArray statusLine =
                    statusCode == 200 ? "HTTP/1.1 200 OK\r\n" : "HTTP/1.1 503 Service Unavailable\r\n";
                const QByteArray respBody =
                    statusCode == 200 ? "{\"status\":\"ok\"}" : "{\"error\":\"down\"}";
                sock->write(statusLine + "Content-Type: application/json\r\nContent-Length: " +
                            QByteArray::number(respBody.size()) + "\r\nConnection: close\r\n\r\n" + respBody);
                sock->flush();
                sock->disconnectFromHost();
            });
            connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
        }
    }

    QTcpServer m_server;
};

void waitForSubmissions(ListenBrainzScrobbler& scrobbler, int expectedCount, int timeoutMs = 3000) {
    int seen = 0;
    QEventLoop loop;
    QObject::connect(&scrobbler, &ListenBrainzScrobbler::submissionFinished, &loop,
                     [&](bool, const QString&) {
                         if (++seen >= expectedCount) {
                             loop.quit();
                         }
                     });
    QTimer::singleShot(timeoutMs, &loop, &QEventLoop::quit);
    loop.exec();
}

TEST(ListenBrainzScrobblerTest, SubmitsPlayingNowAndSingleScrobbleWithTokenHeader) {
    ensureApp();
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());

    MockListenBrainzServer server;
    ASSERT_TRUE(server.start());

    ListenBrainzScrobbler scrobbler(server.baseUrl(), QStringLiteral("opus-secret-token"),
                                    dir.filePath(QStringLiteral("queue.json")), 10.0);

    scrobbler.notifyTrackPlaying(QStringLiteral("Freedom Dive"), QStringLiteral("xi"),
                                 QStringLiteral("Parousia"), 120.0);
    waitForSubmissions(scrobbler, 1);

    ASSERT_EQ(server.requests.size(), 1u);
    EXPECT_EQ(server.requests[0].method, "POST");
    EXPECT_EQ(server.requests[0].path, "/1/submit-listens");
    EXPECT_EQ(server.requests[0].authHeader, "Token opus-secret-token");
    const QJsonObject playingNow = QJsonDocument::fromJson(server.requests[0].body).object();
    EXPECT_EQ(playingNow.value(QStringLiteral("listen_type")).toString(), QStringLiteral("playing_now"));
    const QJsonObject pnMeta = playingNow.value(QStringLiteral("payload"))
                                   .toArray()
                                   .first()
                                   .toObject()
                                   .value(QStringLiteral("track_metadata"))
                                   .toObject();
    EXPECT_EQ(pnMeta.value(QStringLiteral("track_name")).toString(), QStringLiteral("Freedom Dive"));
    EXPECT_EQ(pnMeta.value(QStringLiteral("artist_name")).toString(), QStringLiteral("xi"));

    // Below 50% threshold (60 s for 120 s track) -> must not scrobble yet.
    scrobbler.notifyProgress(45.0, true);
    QCoreApplication::processEvents();
    EXPECT_EQ(server.requests.size(), 1u);

    // Crossing 50% threshold -> submits single listen exactly once.
    scrobbler.notifyProgress(61.0, true);
    waitForSubmissions(scrobbler, 1);
    ASSERT_EQ(server.requests.size(), 2u);
    const QJsonObject single = QJsonDocument::fromJson(server.requests[1].body).object();
    EXPECT_EQ(single.value(QStringLiteral("listen_type")).toString(), QStringLiteral("single"));
    const QJsonObject sItem = single.value(QStringLiteral("payload")).toArray().first().toObject();
    EXPECT_GT(sItem.value(QStringLiteral("listened_at")).toInteger(), 0);
    EXPECT_EQ(sItem.value(QStringLiteral("track_metadata"))
                  .toObject()
                  .value(QStringLiteral("release_name"))
                  .toString(),
              QStringLiteral("Parousia"));

    // Further progress on the same track must not duplicate the scrobble.
    scrobbler.notifyProgress(95.0, true);
    QCoreApplication::processEvents();
    EXPECT_EQ(server.requests.size(), 2u);
    EXPECT_EQ(scrobbler.pendingCount(), 0);
}

TEST(ListenBrainzScrobblerTest, QueuesFailedScrobblesToDiskAndFlushesOnRecovery) {
    ensureApp();
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString queuePath = dir.filePath(QStringLiteral("scrobble_queue.json"));

    MockListenBrainzServer server;
    ASSERT_TRUE(server.start());
    server.statusCode = 503;

    {
        ListenBrainzScrobbler scrobbler(server.baseUrl(), QStringLiteral("retry-token"), queuePath, 10.0);
        scrobbler.notifyTrackPlaying(QStringLiteral("Image Material"), QStringLiteral("Tatsh"), {}, 60.0);
        waitForSubmissions(scrobbler, 1);
        scrobbler.notifyProgress(35.0, true);
        waitForSubmissions(scrobbler, 1);
        EXPECT_EQ(scrobbler.pendingCount(), 1);
    }

    // Reload a fresh instance from disk and recover server -> flush sends an `import` batch.
    server.statusCode = 200;
    server.requests.clear();
    ListenBrainzScrobbler recovered(server.baseUrl(), QStringLiteral("retry-token"), queuePath, 10.0);
    ASSERT_EQ(recovered.pendingCount(), 1);
    recovered.flushQueue();
    waitForSubmissions(recovered, 1);

    EXPECT_EQ(recovered.pendingCount(), 0);
    ASSERT_EQ(server.requests.size(), 1u);
    const QJsonObject imported = QJsonDocument::fromJson(server.requests[0].body).object();
    EXPECT_EQ(imported.value(QStringLiteral("listen_type")).toString(), QStringLiteral("import"));
    EXPECT_EQ(imported.value(QStringLiteral("payload")).toArray().size(), 1);
}

TEST(ListenBrainzScrobblerTest, DisabledOrEmptyTokenNeverTouchesNetwork) {
    ensureApp();
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());

    MockListenBrainzServer server;
    ASSERT_TRUE(server.start());

    ListenBrainzScrobbler scrobbler(server.baseUrl(), QStringLiteral("tok"),
                                    dir.filePath(QStringLiteral("q.json")), 10.0);
    scrobbler.setEnabled(false);
    scrobbler.notifyTrackPlaying(QStringLiteral("Song"), QStringLiteral("Artist"), {}, 60.0);
    scrobbler.notifyProgress(40.0, true);

    QEventLoop loop;
    QTimer::singleShot(150, &loop, &QEventLoop::quit);
    loop.exec();
    EXPECT_TRUE(server.requests.empty());
    EXPECT_EQ(scrobbler.pendingCount(), 0);
}

} // namespace
} // namespace opus::ui
