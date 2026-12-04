// SPDX-License-Identifier: GPL-3.0-or-later
#include "PodcastClient.h"

#include <gtest/gtest.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QElapsedTimer>
#include <QtCore/QEventLoop>
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QTcpServer>
#include <QtNetwork/QTcpSocket>

namespace opus::ui {
namespace {

void ensureQtApp() {
    if (QCoreApplication::instance() == nullptr) {
        static int argc = 1;
        static char appName[] = "opus_podcast_test";
        static char* argv[] = {appName, nullptr};
        new QCoreApplication(argc, argv);
    }
}

bool waitUntil(const std::function<bool()>& pred, int timeoutMs = 4000) {
    QElapsedTimer timer;
    timer.start();
    while (!pred() && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    return pred();
}

const QByteArray kSampleRss = R"xml(<?xml version="1.0" encoding="UTF-8"?>
<rss version="2.0" xmlns:itunes="http://www.itunes.com/dtds/podcast-1.0.dtd">
  <channel>
    <title>Opus Audio Engineering</title>
    <itunes:author>Opus Sound Lab</itunes:author>
    <image>
      <title>Channel Logo Title Should Not Override</title>
    </image>
    <item>
      <title>Ep 02: 64-bit DSP Pipelines</title>
      <pubDate>Tue, 20 Jan 2026 08:00:00 +0000</pubDate>
      <itunes:duration>01:05:30</itunes:duration>
      <description>&lt;p&gt;Deep dive into &lt;b&gt;linear-phase&lt;/b&gt; resampling.&lt;/p&gt;</description>
      <enclosure url="https://cdn.example.com/ep02.mp3" type="audio/mpeg" length="123456"/>
    </item>
    <item>
      <title>Ep 01: Bit-Perfect WASAPI</title>
      <pubDate>Mon, 12 Jan 2026 08:00:00 +0000</pubDate>
      <itunes:duration>1845</itunes:duration>
      <itunes:summary>Getting started with exclusive mode.</itunes:summary>
      <enclosure url="https://cdn.example.com/ep01.m4a" type="audio/mp4" length="654321"/>
    </item>
    <item>
      <title>Non-audio announcement</title>
      <enclosure url="https://cdn.example.com/notes.pdf" type="application/pdf" length="1024"/>
    </item>
  </channel>
</rss>
)xml";

TEST(PodcastClientTest, ParsesRss20ItunesFeedAndDurations) {
    EXPECT_EQ(PodcastClient::parseDurationSeconds(QStringLiteral("01:05:30")), 3930);
    EXPECT_EQ(PodcastClient::parseDurationSeconds(QStringLiteral("42:15")), 2535);
    EXPECT_EQ(PodcastClient::parseDurationSeconds(QStringLiteral("1845")), 1845);
    EXPECT_EQ(PodcastClient::formatDuration(3930), QStringLiteral("1:05:30"));
    EXPECT_EQ(PodcastClient::formatDuration(1845), QStringLiteral("30:45"));

    const auto parsed = PodcastClient::parseRssXml(kSampleRss);
    EXPECT_TRUE(parsed.error.isEmpty());
    EXPECT_EQ(parsed.title, QStringLiteral("Opus Audio Engineering"));
    EXPECT_EQ(parsed.author, QStringLiteral("Opus Sound Lab"));
    ASSERT_EQ(parsed.episodes.size(), 2);

    EXPECT_EQ(parsed.episodes[0].title, QStringLiteral("Ep 02: 64-bit DSP Pipelines"));
    EXPECT_EQ(parsed.episodes[0].audioUrl, QStringLiteral("https://cdn.example.com/ep02.mp3"));
    EXPECT_EQ(parsed.episodes[0].pubDate, QStringLiteral("20 Jan 2026"));
    EXPECT_EQ(parsed.episodes[0].durationSeconds, 3930);
    EXPECT_EQ(parsed.episodes[0].durationText, QStringLiteral("1:05:30"));
    EXPECT_EQ(parsed.episodes[0].summary, QStringLiteral("Deep dive into linear-phase resampling."));

    EXPECT_EQ(parsed.episodes[1].title, QStringLiteral("Ep 01: Bit-Perfect WASAPI"));
    EXPECT_EQ(parsed.episodes[1].audioUrl, QStringLiteral("https://cdn.example.com/ep01.m4a"));
    EXPECT_EQ(parsed.episodes[1].durationText, QStringLiteral("30:45"));
}

TEST(PodcastClientTest, FetchesPodcastFeedFromLoopbackHttpServer) {
    ensureQtApp();

    QTcpServer server;
    ASSERT_TRUE(server.listen(QHostAddress::LocalHost, 0));
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&server]() {
        while (QTcpSocket* sock = server.nextPendingConnection()) {
            QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock]() {
                (void)sock->readAll();
                const QByteArray resp = "HTTP/1.1 200 OK\r\n"
                                        "Content-Type: application/rss+xml; charset=utf-8\r\n"
                                        "Content-Length: " +
                                        QByteArray::number(kSampleRss.size()) +
                                        "\r\nConnection: close\r\n\r\n" + kSampleRss;
                sock->write(resp);
                sock->flush();
                sock->disconnectFromHost();
            });
            QObject::connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
        }
    });

    PodcastClient client;
    const QString url = QStringLiteral("http://127.0.0.1:%1/podcast.xml").arg(server.serverPort());
    client.fetchFeed(url);
    ASSERT_TRUE(waitUntil([&] { return !client.loading(); }));

    EXPECT_TRUE(client.error().isEmpty());
    EXPECT_EQ(client.feedTitle(), QStringLiteral("Opus Audio Engineering"));
    EXPECT_EQ(client.feedAuthor(), QStringLiteral("Opus Sound Lab"));
    ASSERT_EQ(client.episodes().size(), 2);
    EXPECT_EQ(client.episodes().first().toMap().value(QStringLiteral("audioUrl")).toString(),
              QStringLiteral("https://cdn.example.com/ep02.mp3"));

    client.clear();
    EXPECT_TRUE(client.episodes().isEmpty());
    EXPECT_TRUE(client.feedTitle().isEmpty());
}

TEST(PodcastClientTest, RejectsInvalidUrlAndHandlesHttpErrors) {
    ensureQtApp();

    PodcastClient client;
    client.fetchFeed(QStringLiteral("ftp://example.com/feed.xml"));
    EXPECT_FALSE(client.loading());
    EXPECT_FALSE(client.error().isEmpty());

    QTcpServer server;
    ASSERT_TRUE(server.listen(QHostAddress::LocalHost, 0));
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&server]() {
        while (QTcpSocket* sock = server.nextPendingConnection()) {
            QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock]() {
                (void)sock->readAll();
                const QByteArray resp =
                    "HTTP/1.1 404 Not Found\r\nContent-Length: 9\r\nConnection: close\r\n\r\nNot Found";
                sock->write(resp);
                sock->flush();
                sock->disconnectFromHost();
            });
            QObject::connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
        }
    });

    client.fetchFeed(QStringLiteral("http://127.0.0.1:%1/missing.xml").arg(server.serverPort()));
    ASSERT_TRUE(waitUntil([&] { return !client.loading(); }));
    EXPECT_TRUE(client.episodes().isEmpty());
    EXPECT_TRUE(client.error().contains(QStringLiteral("404")));
}

} // namespace
} // namespace opus::ui
