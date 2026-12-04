// SPDX-License-Identifier: GPL-3.0-or-later
#include "DlnaCastController.h"

#include <gtest/gtest.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QEventLoop>
#include <QtCore/QFile>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>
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

TEST(DlnaCastControllerTest, ParsesSsdpAndDeviceDescriptionXml) {
    const QByteArray ssdp = "HTTP/1.1 200 OK\r\n"
                            "CACHE-CONTROL: max-age=1800\r\n"
                            "LOCATION: http://192.168.1.50:49152/description.xml\r\n"
                            "ST: urn:schemas-upnp-org:device:MediaRenderer:1\r\n"
                            "USN: uuid:wiim-pro-01::urn:schemas-upnp-org:device:MediaRenderer:1\r\n\r\n";
    QString usn;
    const QString loc = DlnaCastController::parseSsdpLocation(ssdp, &usn);
    EXPECT_EQ(loc, QStringLiteral("http://192.168.1.50:49152/description.xml"));
    EXPECT_TRUE(usn.startsWith(QLatin1String("uuid:wiim-pro-01")));

    const QByteArray xml = R"(<?xml version="1.0"?>
<root xmlns="urn:schemas-upnp-org:device-1-0">
  <device>
    <friendlyName>Living Room WiiM Pro</friendlyName>
    <modelName>WiiM Pro Plus</modelName>
    <serviceList>
      <service>
        <serviceType>urn:schemas-upnp-org:service:AVTransport:1</serviceType>
        <controlURL>/upnp/control/rendertransport1</controlURL>
      </service>
    </serviceList>
  </device>
</root>)";
    const DlnaCastController::Device dev = DlnaCastController::parseDeviceDescriptionXml(xml, loc, usn);
    EXPECT_EQ(dev.name, QStringLiteral("Living Room WiiM Pro"));
    EXPECT_EQ(dev.model, QStringLiteral("WiiM Pro Plus"));
    EXPECT_EQ(dev.host, QStringLiteral("192.168.1.50"));
    EXPECT_EQ(dev.controlUrl, QStringLiteral("http://192.168.1.50:49152/upnp/control/rendertransport1"));
}

TEST(DlnaCastControllerTest, CastsLocalFileWithSoapAndByteRangeStreamer) {
    ensureApp();
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString flacPath = dir.filePath(QStringLiteral("sample.flac"));
    const QByteArray fileBytes("fLaC0123456789ABCDEF");
    {
        QFile f(flacPath);
        ASSERT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(fileBytes);
    }

    QTcpServer mockRenderer;
    ASSERT_TRUE(mockRenderer.listen(QHostAddress::LocalHost, 0));
    QStringList receivedActions;
    QString lastBody;
    QObject::connect(&mockRenderer, &QTcpServer::newConnection, &mockRenderer, [&] {
        while (QTcpSocket* sock = mockRenderer.nextPendingConnection()) {
            QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock, &receivedActions, &lastBody] {
                const QByteArray raw = sock->readAll();
                if (raw.contains("SetAVTransportURI")) {
                    receivedActions.append(QStringLiteral("SetAVTransportURI"));
                    lastBody = QString::fromUtf8(raw);
                } else if (raw.contains("#Play\"")) {
                    receivedActions.append(QStringLiteral("Play"));
                } else if (raw.contains("#Pause\"")) {
                    receivedActions.append(QStringLiteral("Pause"));
                } else if (raw.contains("#Stop\"")) {
                    receivedActions.append(QStringLiteral("Stop"));
                }
                const QByteArray resp = "HTTP/1.1 200 OK\r\nContent-Type: text/xml\r\nContent-Length: "
                                        "2\r\nConnection: close\r\n\r\nOK";
                sock->write(resp);
                sock->flush();
                sock->disconnectFromHost();
            });
            QObject::connect(sock, &QTcpSocket::disconnected, sock, &QTcpSocket::deleteLater);
        }
    });

    DlnaCastController cast;
    const QString ctrlUrl =
        QStringLiteral("http://127.0.0.1:%1/upnp/control/avtransport").arg(mockRenderer.serverPort());
    cast.addDeviceForTests(QStringLiteral("dev-1"), QStringLiteral("Mock Hi-Fi DAC"), QStringLiteral("Test"),
                           ctrlUrl, QStringLiteral("127.0.0.1"));

    {
        QEventLoop loop;
        QObject::connect(&cast, &DlnaCastController::castStateChanged, &loop, [&] {
            if (cast.casting()) {
                loop.quit();
            }
        });
        QTimer::singleShot(4000, &loop, &QEventLoop::quit);
        cast.castTrack(QStringLiteral("dev-1"), flacPath, QStringLiteral("Test & Tone"),
                       QStringLiteral("Opus"));
        if (!cast.casting()) {
            loop.exec();
        }
    }

    EXPECT_TRUE(cast.casting());
    EXPECT_TRUE(cast.error().isEmpty());
    ASSERT_GE(receivedActions.size(), 2);
    EXPECT_EQ(receivedActions.at(0), QStringLiteral("SetAVTransportURI"));
    EXPECT_EQ(receivedActions.at(1), QStringLiteral("Play"));
    EXPECT_TRUE(lastBody.contains(QStringLiteral("Test &amp;amp; Tone")));

    // Verify the built-in LAN HTTP audio streamer serves Byte Ranges (206 Partial Content).
    ASSERT_FALSE(cast.activeStreamUrl().isEmpty());
    QNetworkAccessManager nam;
    QNetworkRequest rangeReq{QUrl(cast.activeStreamUrl())};
    rangeReq.setRawHeader("Range", "bytes=4-13");
    QNetworkReply* reply = nam.get(rangeReq);
    QEventLoop dlLoop;
    QObject::connect(reply, &QNetworkReply::finished, &dlLoop, &QEventLoop::quit);
    QTimer::singleShot(3000, &dlLoop, &QEventLoop::quit);
    if (!reply->isFinished()) {
        dlLoop.exec();
    }
    EXPECT_EQ(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), 206);
    EXPECT_EQ(reply->readAll(), QByteArray("0123456789"));
    reply->deleteLater();

    // Pause + Stop
    cast.pauseCast();
    QEventLoop pauseLoop;
    QObject::connect(&cast, &DlnaCastController::castStateChanged, &pauseLoop, &QEventLoop::quit);
    QTimer::singleShot(3000, &pauseLoop, &QEventLoop::quit);
    if (!cast.paused()) {
        pauseLoop.exec();
    }
    EXPECT_TRUE(cast.paused());
    cast.stopCast();
    EXPECT_FALSE(cast.casting());
}

} // namespace
} // namespace opus::ui
