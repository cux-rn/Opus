// SPDX-License-Identifier: GPL-3.0-or-later
#include "CoverImageProvider.h"

#include <gtest/gtest.h>

#include <QtCore/QBuffer>
#include <QtCore/QDir>
#include <QtCore/QEventLoop>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtGui/QColor>
#include <QtGui/QGuiApplication>
#include <QtGui/QImage>
#include <QtNetwork/QTcpServer>
#include <QtNetwork/QTcpSocket>

#include <memory>
#include <vector>

namespace opus::ui {
namespace {

QGuiApplication& app() {
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
    }
    static int argc = 1;
    static char name[] = "opus_ui_tests";
    static char* argv[] = {name, nullptr};
    static QGuiApplication instance(argc, argv);
    return instance;
}

QString coverIdForFile(const QString& path, int radius = 0) {
    QString id = QStringLiteral("f:") + QString::fromLatin1(path.toUtf8().toBase64(
                                            QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
    if (radius > 0) {
        id += QStringLiteral("/r") + QString::number(radius);
    }
    return id;
}

QImage waitResponse(QQuickImageResponse* response, int timeoutMs = 5000) {
    QEventLoop loop;
    bool done = false;
    QObject::connect(response, &QQuickImageResponse::finished, &loop, [&] {
        done = true;
        loop.quit();
    });
    QTimer::singleShot(timeoutMs, &loop, &QEventLoop::quit);
    if (!done) {
        loop.exec();
    }
    QImage out;
    if (auto* factory = response->textureFactory()) {
        out = factory->image();
        delete factory;
    }
    delete response;
    return out;
}

class CoverImageProviderFixture : public ::testing::Test {
protected:
    void SetUp() override {
        app();
        ASSERT_TRUE(m_dir.isValid());
        m_cacheDir = m_dir.filePath(QStringLiteral("thumbs"));
        CoverImageProvider::setDiskCacheDirForTests(m_cacheDir);
    }

    void TearDown() override { CoverImageProvider::setDiskCacheDirForTests({}); }

    QTemporaryDir m_dir;
    QString m_cacheDir;
};

TEST_F(CoverImageProviderFixture, DecodesMismatchedExtensionAndCachesOnDiskAndMemory) {
    // osu! beatmaps often store PNG data under a .jpg filename: content sniffing must still decode it.
    QImage src(320, 180, QImage::Format_RGB32);
    src.fill(QColor(225, 29, 72));
    const QString disguisedPath = m_dir.filePath(QStringLiteral("bg.jpg"));
    ASSERT_TRUE(src.save(disguisedPath, "PNG"));

    CoverImageProvider provider;
    const QString id = coverIdForFile(disguisedPath, 8);
    const QImage first = waitResponse(provider.requestImageResponse(id, QSize(72, 72)));
    ASSERT_FALSE(first.isNull());
    EXPECT_EQ(first.size(), QSize(72, 72));

    // Second request hits the in-memory LRU cache immediately.
    const QImage second = waitResponse(provider.requestImageResponse(id, QSize(72, 72)));
    ASSERT_FALSE(second.isNull());
    EXPECT_EQ(second.size(), QSize(72, 72));

    // Disk cache should have written a thumbnail under m_cacheDir.
    bool foundThumb = false;
    for (const QString& sub : QDir(m_cacheDir).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (!QDir(m_cacheDir + u'/' + sub).entryList({QStringLiteral("*.jpg")}, QDir::Files).isEmpty()) {
            foundThumb = true;
            break;
        }
    }
    EXPECT_TRUE(foundThumb);
}

TEST_F(CoverImageProviderFixture, CancelledFloodDoesNotStallLatestVisibleRequests) {
    QImage src(400, 400, QImage::Format_RGB32);
    src.fill(QColor(40, 120, 220));
    const QString imgPath = m_dir.filePath(QStringLiteral("cover.png"));
    ASSERT_TRUE(src.save(imgPath, "PNG"));

    CoverImageProvider provider;
    // Queue 80 stale requests and immediately cancel them (simulating fast scrollbar scrub).
    std::vector<QQuickImageResponse*> cancelled;
    cancelled.reserve(80);
    int finishedCount = 0;
    for (int i = 0; i < 80; ++i) {
        const QString fake = m_dir.filePath(QStringLiteral("stale_%1.png").arg(i));
        auto* r = provider.requestImageResponse(coverIdForFile(fake, 6), QSize(54, 54));
        QObject::connect(r, &QQuickImageResponse::finished, r, [&finishedCount, r] {
            ++finishedCount;
            r->deleteLater();
        });
        r->cancel();
        cancelled.push_back(r);
    }

    // Latest visible request must complete cleanly with the real image.
    const QImage latest =
        waitResponse(provider.requestImageResponse(coverIdForFile(imgPath, 6), QSize(54, 54)));
    ASSERT_FALSE(latest.isNull());
    EXPECT_EQ(latest.size(), QSize(54, 54));

    // Drain all cancelled finished() signals cleanly (zero leaked/hung responses).
    QEventLoop drain;
    QTimer check;
    check.setInterval(10);
    QObject::connect(&check, &QTimer::timeout, &drain, [&] {
        if (finishedCount >= 80) {
            drain.quit();
        }
    });
    QTimer::singleShot(3000, &drain, &QEventLoop::quit);
    check.start();
    if (finishedCount < 80) {
        drain.exec();
    }
    EXPECT_EQ(finishedCount, 80);
}

TEST_F(CoverImageProviderFixture, RemoteCoverDownloadsAndPersistsToDiskCache) {
    QImage src(160, 160, QImage::Format_RGB32);
    src.fill(QColor(225, 29, 72));
    QByteArray pngBytes;
    {
        QBuffer buf(&pngBytes);
        ASSERT_TRUE(buf.open(QIODevice::WriteOnly));
        ASSERT_TRUE(src.save(&buf, "PNG"));
    }

    QTcpServer server;
    ASSERT_TRUE(server.listen(QHostAddress::LocalHost, 0));
    int requestCount = 0;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
        while (QTcpSocket* sock = server.nextPendingConnection()) {
            QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock, &pngBytes, &requestCount] {
                const QByteArray req = sock->readAll();
                if (!req.contains("\r\n\r\n")) {
                    return;
                }
                ++requestCount;
                QByteArray resp = "HTTP/1.1 200 OK\r\nContent-Type: image/png\r\nContent-Length: " +
                                  QByteArray::number(pngBytes.size()) + "\r\nConnection: close\r\n\r\n" +
                                  pngBytes;
                sock->write(resp);
                sock->flush();
                sock->disconnectFromHost();
            });
            QObject::connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
        }
    });

    const QString rawUrl =
        QStringLiteral("http://127.0.0.1:%1/abc/cover.png?param=400y400").arg(server.serverPort());
    const QByteArray b64Url = QUrl::toPercentEncoding(rawUrl).toBase64(QByteArray::Base64UrlEncoding |
                                                                       QByteArray::OmitTrailingEquals);
    const QString id = QStringLiteral("u:") + QString::fromLatin1(b64Url) + QStringLiteral("/r12");

    {
        CoverImageProvider provider;
        const QImage first = waitResponse(provider.requestImageResponse(id, QSize(96, 96)));
        ASSERT_FALSE(first.isNull());
        EXPECT_EQ(first.size(), QSize(96, 96));
        EXPECT_EQ(qAlpha(first.pixel(0, 0)), 0);
        EXPECT_EQ(qRed(first.pixel(48, 48)), 225);
        EXPECT_EQ(requestCount, 1);
    }

    // Stop server completely; a brand-new provider (empty RAM cache) must load from disk cache.
    server.close();
    const QString remoteDir = m_dir.filePath(QStringLiteral("remote_covers"));
    EXPECT_FALSE(QDir(remoteDir).entryList({QStringLiteral("*.img")}, QDir::Files).isEmpty());

    {
        CoverImageProvider offlineProvider;
        const QImage cached = waitResponse(offlineProvider.requestImageResponse(id, QSize(96, 96)));
        ASSERT_FALSE(cached.isNull());
        EXPECT_EQ(cached.size(), QSize(96, 96));
        EXPECT_EQ(qAlpha(cached.pixel(0, 0)), 0);
        EXPECT_EQ(qRed(cached.pixel(48, 48)), 225);

        // Full-circle sentinel "/rc" must clip exact ellipse regardless of DPI/requested size.
        const QString circleId = QStringLiteral("u:") + QString::fromLatin1(b64Url) + QStringLiteral("/rc");
        const QImage circleImg = waitResponse(offlineProvider.requestImageResponse(circleId, QSize(96, 96)));
        ASSERT_FALSE(circleImg.isNull());
        EXPECT_EQ(circleImg.size(), QSize(96, 96));
        EXPECT_EQ(qAlpha(circleImg.pixel(8, 8)), 0);
        EXPECT_EQ(qAlpha(circleImg.pixel(48, 48)), 255);
    }
}

TEST_F(CoverImageProviderFixture, FailedCoverReportsNonEmptyErrorAndTransientFailureRetries) {
    QImage src(128, 128, QImage::Format_RGB32);
    src.fill(QColor(16, 185, 129));
    QByteArray pngBytes;
    {
        QBuffer buf(&pngBytes);
        ASSERT_TRUE(buf.open(QIODevice::WriteOnly));
        ASSERT_TRUE(src.save(&buf, "PNG"));
    }

    // 1. Always-failing request must report non-empty errorString so Qt 6 sets Image.Error
    //    (instead of a 0x0 Image.Ready blank texture that hides the Artwork placeholder).
    {
        CoverImageProvider provider;
        const QString badUrl = QStringLiteral("http://127.0.0.1:1/never-reachable.jpg");
        const QByteArray b64 = QUrl::toPercentEncoding(badUrl).toBase64(QByteArray::Base64UrlEncoding |
                                                                        QByteArray::OmitTrailingEquals);
        QQuickImageResponse* resp =
            provider.requestImageResponse(QStringLiteral("u:") + QString::fromLatin1(b64), QSize(64, 64));
        QEventLoop loop;
        QObject::connect(resp, &QQuickImageResponse::finished, &loop, &QEventLoop::quit);
        QTimer::singleShot(15000, &loop, &QEventLoop::quit);
        loop.exec();
        std::unique_ptr<QQuickTextureFactory> tf(resp->textureFactory());
        EXPECT_EQ(tf, nullptr);
        EXPECT_FALSE(resp->errorString().isEmpty());
        delete resp;
    }

    // 2. Transient 503 on first attempt must automatically retry and succeed on second attempt.
    QTcpServer flakyServer;
    ASSERT_TRUE(flakyServer.listen(QHostAddress::LocalHost, 0));
    int attempts = 0;
    QObject::connect(&flakyServer, &QTcpServer::newConnection, &flakyServer, [&] {
        while (QTcpSocket* sock = flakyServer.nextPendingConnection()) {
            QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock, &pngBytes, &attempts] {
                const QByteArray req = sock->readAll();
                if (!req.contains("\r\n\r\n")) {
                    return;
                }
                ++attempts;
                if (attempts == 1) {
                    sock->write(
                        "HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                } else {
                    const QByteArray resp = "HTTP/1.1 200 OK\r\nContent-Type: image/png\r\nContent-Length: " +
                                            QByteArray::number(pngBytes.size()) +
                                            "\r\nConnection: close\r\n\r\n" + pngBytes;
                    sock->write(resp);
                }
                sock->flush();
                sock->disconnectFromHost();
            });
            QObject::connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
        }
    });

    {
        CoverImageProvider provider;
        const QString flakyUrl =
            QStringLiteral("http://127.0.0.1:%1/flaky/cover.png").arg(flakyServer.serverPort());
        const QByteArray b64 = QUrl::toPercentEncoding(flakyUrl).toBase64(QByteArray::Base64UrlEncoding |
                                                                          QByteArray::OmitTrailingEquals);
        const QImage img = waitResponse(
            provider.requestImageResponse(QStringLiteral("u:") + QString::fromLatin1(b64), QSize(64, 64)));
        ASSERT_FALSE(img.isNull());
        EXPECT_EQ(attempts, 2);
        EXPECT_EQ(qGreen(img.pixel(32, 32)), 185);
    }
}

} // namespace
} // namespace opus::ui
