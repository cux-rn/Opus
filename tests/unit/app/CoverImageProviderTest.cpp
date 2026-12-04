// SPDX-License-Identifier: GPL-3.0-or-later
#include "CoverImageProvider.h"

#include <gtest/gtest.h>

#include <QtCore/QDir>
#include <QtCore/QEventLoop>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>
#include <QtGui/QColor>
#include <QtGui/QGuiApplication>
#include <QtGui/QImage>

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

} // namespace
} // namespace opus::ui
