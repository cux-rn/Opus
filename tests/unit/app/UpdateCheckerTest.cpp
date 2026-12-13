// SPDX-License-Identifier: GPL-3.0-or-later
#include "UpdateChecker.h"

#include "AppSettings.h"

#include <gtest/gtest.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QElapsedTimer>
#include <QtCore/QTemporaryDir>
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QTcpServer>
#include <QtNetwork/QTcpSocket>

#include <functional>

namespace opus::ui {
namespace {

void ensureApp() {
    if (QCoreApplication::instance() == nullptr) {
        static int argc = 1;
        static char name[] = "opus_ui_tests";
        static char* argv[] = {name, nullptr};
        static QCoreApplication instance(argc, argv);
    }
}

bool waitFor(const std::function<bool()>& done, int timeoutMs = 5000) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    return done();
}

/// A one-route HTTP server standing in for api.github.com.
class FakeGitHub {
public:
    FakeGitHub(int status, QByteArray body)
        : m_status(status)
        , m_body(std::move(body)) {
        QObject::connect(&m_server, &QTcpServer::newConnection, [this] {
            while (QTcpSocket* socket = m_server.nextPendingConnection()) {
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
                    m_request += socket->readAll();
                    if (!m_request.contains("\r\n\r\n")) {
                        return;
                    }
                    const QByteArray reason = m_status == 200 ? "OK" : "Not Found";
                    socket->write("HTTP/1.1 " + QByteArray::number(m_status) + ' ' + reason +
                                  "\r\nContent-Type: application/json\r\nContent-Length: " +
                                  QByteArray::number(m_body.size()) + "\r\nConnection: close\r\n\r\n" +
                                  m_body);
                    socket->disconnectFromHost();
                });
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
        m_server.listen(QHostAddress::LocalHost, 0);
    }
    [[nodiscard]] QUrl url() const {
        return QUrl(QStringLiteral("http://127.0.0.1:%1/repos/cux-rn/Opus/releases/latest")
                        .arg(m_server.serverPort()));
    }
    [[nodiscard]] const QByteArray& request() const { return m_request; }

private:
    QTcpServer m_server;
    int m_status;
    QByteArray m_body;
    QByteArray m_request;
};

class UpdateCheckerFixture : public ::testing::Test {
protected:
    void SetUp() override {
        ensureApp();
        ASSERT_TRUE(m_dir.isValid());
        AppSettings::setFilePathForTests(m_dir.filePath(QStringLiteral("settings.ini")));
    }
    void TearDown() override { AppSettings::setFilePathForTests({}); }

    QTemporaryDir m_dir;
};

const QByteArray kRelease =
    R"({"tag_name": "v0.2.0", "html_url": "https://github.com/cux-rn/Opus/releases/tag/v0.2.0",
  "body": "Faster startup.", "draft": false, "prerelease": false})";

TEST(UpdateCheckerTest, ComparesVersions) {
    EXPECT_TRUE(UpdateChecker::isNewer(QStringLiteral("v0.2.0"), QStringLiteral("0.1.0")));
    EXPECT_TRUE(UpdateChecker::isNewer(QStringLiteral("0.10.0"), QStringLiteral("0.9.1")));
    EXPECT_TRUE(UpdateChecker::isNewer(QStringLiteral("1.0.0"), QStringLiteral("0.9.9")));
    EXPECT_FALSE(UpdateChecker::isNewer(QStringLiteral("v0.1.0"), QStringLiteral("0.1.0")));
    EXPECT_FALSE(UpdateChecker::isNewer(QStringLiteral("0.1.0"), QStringLiteral("0.2.0")));
    EXPECT_FALSE(UpdateChecker::isNewer(QStringLiteral("nightly"), QStringLiteral("0.1.0")));
}

TEST(UpdateCheckerTest, ParsesPublishedReleasesOnly) {
    const auto release = UpdateChecker::parseRelease(kRelease);
    ASSERT_TRUE(release.has_value());
    EXPECT_EQ(release->version, QStringLiteral("0.2.0"));
    EXPECT_EQ(release->url, QUrl(QStringLiteral("https://github.com/cux-rn/Opus/releases/tag/v0.2.0")));
    EXPECT_EQ(release->notes, QStringLiteral("Faster startup."));

    // (Raw strings stay outside the EXPECT macros: MSVC cannot take them as macro arguments.)
    const QByteArray draft = QByteArray(kRelease).replace("\"draft\": false", "\"draft\": true");
    const QByteArray prerelease =
        QByteArray(kRelease).replace("\"prerelease\": false", "\"prerelease\": true");
    const QByteArray plainHttp = QByteArray(kRelease).replace("https://github.com", "http://github.com");
    EXPECT_FALSE(UpdateChecker::parseRelease(draft));
    EXPECT_FALSE(UpdateChecker::parseRelease(prerelease));
    EXPECT_FALSE(UpdateChecker::parseRelease(plainHttp));
    EXPECT_FALSE(UpdateChecker::parseRelease("not json"));
}

TEST_F(UpdateCheckerFixture, OffersANewerReleaseUntilSkipped) {
    FakeGitHub github(200, kRelease);
    {
        UpdateChecker checker;
        checker.setEndpointForTests(github.url());
        checker.setCurrentVersionForTests(QStringLiteral("0.1.0"));
        checker.checkNow();
        ASSERT_TRUE(waitFor([&] { return checker.state() != QLatin1String("checking"); }));
        EXPECT_EQ(checker.state(), QStringLiteral("available")) << checker.errorText().toStdString();
        EXPECT_EQ(checker.latestVersion(), QStringLiteral("0.2.0"));
        EXPECT_TRUE(checker.showNotice());
        // The request identifies Opus and nothing else.
        EXPECT_TRUE(github.request().contains("User-Agent: Opus/0.1.0"));

        checker.skipLatest();
        EXPECT_FALSE(checker.showNotice());
    }
    // The found release survives a restart without asking again; the skip does too.
    UpdateChecker restarted;
    restarted.setCurrentVersionForTests(QStringLiteral("0.1.0"));
    EXPECT_EQ(restarted.latestVersion(), QStringLiteral("0.2.0"));
    EXPECT_FALSE(restarted.showNotice());
}

TEST_F(UpdateCheckerFixture, UpToDateWhenSameVersionOrNoReleaseYet) {
    FakeGitHub same(200, kRelease);
    UpdateChecker checker;
    checker.setEndpointForTests(same.url());
    checker.setCurrentVersionForTests(QStringLiteral("0.2.0"));
    checker.checkNow();
    ASSERT_TRUE(waitFor([&] { return checker.state() != QLatin1String("checking"); }));
    EXPECT_EQ(checker.state(), QStringLiteral("upToDate"));
    EXPECT_FALSE(checker.showNotice());

    FakeGitHub none(404, R"({"message": "Not Found"})");
    checker.setEndpointForTests(none.url());
    checker.checkNow();
    ASSERT_TRUE(waitFor([&] { return checker.state() != QLatin1String("checking"); }));
    EXPECT_EQ(checker.state(), QStringLiteral("upToDate"));
}

TEST_F(UpdateCheckerFixture, AutomaticCheckRespectsTheSettingAndTheDailyLimit) {
    FakeGitHub github(200, kRelease);
    UpdateChecker checker;
    checker.setEndpointForTests(github.url());
    checker.setCurrentVersionForTests(QStringLiteral("0.1.0"));

    checker.setAutoCheck(false);
    checker.checkIfDue();
    EXPECT_EQ(checker.state(), QStringLiteral("idle")); // off: no request

    checker.setAutoCheck(true); // turning it on checks right away (nothing checked today yet)
    ASSERT_TRUE(waitFor([&] { return checker.state() == QLatin1String("available"); }));

    const QByteArray firstRequest = github.request();
    checker.checkIfDue(); // checked a moment ago: not due
    EXPECT_NE(checker.state(), QStringLiteral("checking"));
    EXPECT_EQ(github.request(), firstRequest);
}

TEST_F(UpdateCheckerFixture, ReportsNetworkErrors) {
    UpdateChecker checker;
    // Nothing listens on port 9 (discard) on the loopback interface in a test environment.
    checker.setEndpointForTests(QUrl(QStringLiteral("http://127.0.0.1:9/latest")));
    checker.checkNow();
    ASSERT_TRUE(waitFor([&] { return checker.state() != QLatin1String("checking"); }, 20000));
    EXPECT_EQ(checker.state(), QStringLiteral("error"));
    EXPECT_FALSE(checker.errorText().isEmpty());
}

} // namespace
} // namespace opus::ui
