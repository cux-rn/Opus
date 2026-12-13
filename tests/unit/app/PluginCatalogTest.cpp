// SPDX-License-Identifier: GPL-3.0-or-later
#include "PluginCatalog.h"

#include "AppSettings.h"
#include "PluginManager.h"

#include <gtest/gtest.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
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

bool waitFor(const std::function<bool()>& done, int timeoutMs = 8000) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    return done();
}

/// Serves fixed bodies by path, standing in for a plugin source.
class FakeSource {
public:
    FakeSource() {
        QObject::connect(&m_server, &QTcpServer::newConnection, [this] {
            while (QTcpSocket* socket = m_server.nextPendingConnection()) {
                auto buffer = std::make_shared<QByteArray>();
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket, buffer] {
                    *buffer += socket->readAll();
                    if (!buffer->contains("\r\n\r\n")) {
                        return;
                    }
                    const QByteArray path = buffer->split(' ').value(1);
                    const bool found = m_files.contains(path);
                    const QByteArray body = m_files.value(path);
                    socket->write((found ? "HTTP/1.1 200 OK" : "HTTP/1.1 404 Not Found") +
                                  QByteArray("\r\nContent-Length: ") + QByteArray::number(body.size()) +
                                  "\r\nConnection: close\r\n\r\n" + body);
                    socket->disconnectFromHost();
                });
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
        m_server.listen(QHostAddress::LocalHost, 0);
    }
    void serve(const QByteArray& path, const QByteArray& body) { m_files.insert(path, body); }
    [[nodiscard]] QString url(const QByteArray& path) const {
        return QStringLiteral("http://127.0.0.1:%1%2")
            .arg(m_server.serverPort())
            .arg(QString::fromLatin1(path));
    }

private:
    QTcpServer m_server;
    QHash<QByteArray, QByteArray> m_files;
};

QByteArray manifest(const QString& version, const QStringList& permissions) {
    return QJsonDocument(
               QJsonObject{{QStringLiteral("id"), QStringLiteral("demo")},
                           {QStringLiteral("name"), QStringLiteral("Demo")},
                           {QStringLiteral("version"), version},
                           {QStringLiteral("entry"), QStringLiteral("main.js")},
                           {QStringLiteral("permissions"), QJsonArray::fromStringList(permissions)}})
        .toJson();
}

QJsonObject fileEntry(const FakeSource& source, const QByteArray& path, const QByteArray& body) {
    return QJsonObject{
        {QStringLiteral("path"), QString::fromLatin1(path.mid(path.lastIndexOf('/') + 1))},
        {QStringLiteral("url"), source.url(path)},
        {QStringLiteral("sha256"),
         QString::fromLatin1(QCryptographicHash::hash(body, QCryptographicHash::Sha256).toHex())}};
}

/// Publishes plugin "demo" at `version` on `source` and returns the index URL.
QString publishDemo(FakeSource& source, const QString& version, const QStringList& permissions,
                    const QByteArray& script, bool corruptScript = false) {
    const QByteArray dir = "/" + version.toLatin1() + "/";
    const QByteArray m = manifest(version, permissions);
    source.serve(dir + "manifest.json", m);
    source.serve(dir + "main.js", corruptScript ? script + "// tampered" : script);
    const QJsonObject plugin{
        {QStringLiteral("id"), QStringLiteral("demo")},
        {QStringLiteral("name"), QStringLiteral("Demo")},
        {QStringLiteral("version"), version},
        {QStringLiteral("permissions"), QJsonArray::fromStringList(permissions)},
        {QStringLiteral("files"), QJsonArray{fileEntry(source, dir + "manifest.json", m),
                                             fileEntry(source, dir + "main.js", script)}}};
    const QByteArray indexPath = "/index-" + version.toLatin1() + ".json";
    source.serve(indexPath, QJsonDocument(QJsonObject{{QStringLiteral("name"), QStringLiteral("Test source")},
                                                      {QStringLiteral("plugins"), QJsonArray{plugin}}})
                                .toJson());
    return source.url(indexPath);
}

class PluginCatalogFixture : public ::testing::Test {
protected:
    void SetUp() override {
        ensureApp();
        ASSERT_TRUE(m_dir.isValid());
        AppSettings::setFilePathForTests(m_dir.filePath(QStringLiteral("settings.ini")));
        PluginManager::setPluginsDirForTests(m_dir.filePath(QStringLiteral("plugins")));
        QDir().mkpath(m_dir.filePath(QStringLiteral("plugins")));
    }
    void TearDown() override {
        PluginManager::setPluginsDirForTests({});
        AppSettings::setFilePathForTests({});
    }
    [[nodiscard]] QByteArray readPluginFile(const QString& name) const {
        QFile f(m_dir.filePath(QStringLiteral("plugins/demo/") + name));
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    }

    QTemporaryDir m_dir;
};

QByteArray indexWith(const QJsonObject& plugin) {
    return QJsonDocument(QJsonObject{{QStringLiteral("plugins"), QJsonArray{plugin}}}).toJson();
}

QJsonObject goodPlugin() {
    const QString sha(64, u'a');
    return QJsonObject{
        {QStringLiteral("id"), QStringLiteral("lyrics-x")},
        {QStringLiteral("version"), QStringLiteral("1.2.0")},
        {QStringLiteral("permissions"), QJsonArray{QStringLiteral("network")}},
        {QStringLiteral("files"),
         QJsonArray{QJsonObject{{QStringLiteral("path"), QStringLiteral("manifest.json")},
                                {QStringLiteral("url"), QStringLiteral("https://example.org/manifest.json")},
                                {QStringLiteral("sha256"), sha}},
                    QJsonObject{{QStringLiteral("path"), QStringLiteral("lib/util.js")},
                                {QStringLiteral("url"), QStringLiteral("https://example.org/lib/util.js")},
                                {QStringLiteral("sha256"), sha}}}}};
}

QJsonObject withFile(QJsonObject plugin, const QString& path, const QString& url) {
    QJsonArray files = plugin.value(QStringLiteral("files")).toArray();
    files.append(QJsonObject{{QStringLiteral("path"), path},
                             {QStringLiteral("url"), url},
                             {QStringLiteral("sha256"), QString(64, u'b')}});
    plugin.insert(QStringLiteral("files"), files);
    return plugin;
}

TEST(PluginCatalogTest, AcceptsAWellFormedIndex) {
    QString error;
    const auto index = PluginCatalog::parseIndex(indexWith(goodPlugin()), &error);
    ASSERT_TRUE(index.has_value()) << error.toStdString();
    ASSERT_EQ(index->plugins.size(), 1u);
    EXPECT_EQ(index->plugins[0].id, QStringLiteral("lyrics-x"));
    EXPECT_EQ(index->plugins[0].files.size(), 2u);
}

TEST(PluginCatalogTest, RefusesUnsafeEntries) {
    const QString https = QStringLiteral("https://example.org/x");
    QJsonObject badId = goodPlugin();
    badId.insert(QStringLiteral("id"), QStringLiteral("../evil"));
    QJsonObject native = goodPlugin();
    native.insert(QStringLiteral("permissions"), QJsonArray{QStringLiteral("audio.container")});
    QJsonObject noManifest = goodPlugin();
    QJsonArray onlyScript = noManifest.value(QStringLiteral("files")).toArray();
    onlyScript.removeFirst();
    noManifest.insert(QStringLiteral("files"), onlyScript);
    QJsonObject badSha = goodPlugin();
    QJsonArray files = badSha.value(QStringLiteral("files")).toArray();
    QJsonObject first = files.first().toObject();
    first.insert(QStringLiteral("sha256"), QStringLiteral("1234"));
    files.replace(0, first);
    badSha.insert(QStringLiteral("files"), files);

    for (const QJsonObject& plugin :
         {badId, native, noManifest, badSha, withFile(goodPlugin(), QStringLiteral("../outside.js"), https),
          withFile(goodPlugin(), QStringLiteral("C:/Windows/x.js"), https),
          withFile(goodPlugin(), QStringLiteral("codec.dll"), https),
          withFile(goodPlugin(), QStringLiteral("run.exe"), https),
          withFile(goodPlugin(), QStringLiteral("storage.json"), https),
          withFile(goodPlugin(), QStringLiteral("extra.js"),
                   QStringLiteral("http://example.org/extra.js"))}) {
        QString error;
        EXPECT_FALSE(PluginCatalog::parseIndex(indexWith(plugin), &error).has_value())
            << QJsonDocument(plugin).toJson(QJsonDocument::Compact).toStdString();
        EXPECT_FALSE(error.isEmpty());
    }
    EXPECT_FALSE(PluginCatalog::parseIndex("not json", nullptr).has_value());
}

TEST(PluginCatalogTest, AllowsHttpsAndLoopbackHttpOnly) {
    EXPECT_TRUE(PluginCatalog::isAllowedUrl(QUrl(QStringLiteral("https://example.org/index.json"))));
    EXPECT_TRUE(PluginCatalog::isAllowedUrl(QUrl(QStringLiteral("http://127.0.0.1:8080/index.json"))));
    EXPECT_FALSE(PluginCatalog::isAllowedUrl(QUrl(QStringLiteral("http://example.org/index.json"))));
    EXPECT_FALSE(PluginCatalog::isAllowedUrl(QUrl(QStringLiteral("file:///C:/index.json"))));
    EXPECT_FALSE(PluginCatalog::isAllowedUrl(QUrl(QStringLiteral("ftp://example.org/index.json"))));
}

TEST_F(PluginCatalogFixture, InstallsUpdatesAndKeepsThePluginsOwnStorage) {
    FakeSource source;
    PluginCatalog catalog;
    catalog.setOfficialSourceForTests(QUrl(
        publishDemo(source, QStringLiteral("1.0.0"), {QStringLiteral("network")}, "function onLoad() {}")));
    catalog.refresh();
    ASSERT_TRUE(waitFor([&] { return !catalog.busy() && !catalog.available().isEmpty(); }));
    EXPECT_EQ(catalog.available().first().toMap().value(QStringLiteral("state")).toString(),
              QStringLiteral("install"));

    QString installedId;
    bool needsApproval = true;
    QObject::connect(&catalog, &PluginCatalog::installed, [&](const QString& id, bool approval) {
        installedId = id;
        needsApproval = approval;
    });
    catalog.install(catalog.sources().first(), QStringLiteral("demo"));
    ASSERT_TRUE(waitFor([&] { return !catalog.busy() && !installedId.isEmpty(); }))
        << catalog.status().toStdString();
    EXPECT_EQ(readPluginFile(QStringLiteral("main.js")), QByteArray("function onLoad() {}"));
    EXPECT_FALSE(needsApproval); // a first install starts disabled anyway
    EXPECT_EQ(catalog.available().first().toMap().value(QStringLiteral("state")).toString(),
              QStringLiteral("installed"));

    // The user's settings for the plugin (an API key) must survive the update.
    const QByteArray userStorage = R"({"api_key": "mine"})"; // (raw strings stay out of EXPECT macros: MSVC)
    QFile storage(m_dir.filePath(QStringLiteral("plugins/demo/storage.json")));
    ASSERT_TRUE(storage.open(QIODevice::WriteOnly));
    storage.write(userStorage);
    storage.close();

    // 1.1.0 asks for one more permission: installed, but it needs the user's approval again.
    const QString v110 =
        publishDemo(source, QStringLiteral("1.1.0"), {QStringLiteral("network"), QStringLiteral("storage")},
                    "function onLoad() { 2 }");
    catalog.setOfficialSourceForTests(QUrl(v110));
    catalog.refresh();
    ASSERT_TRUE(waitFor([&] {
        return !catalog.busy() && !catalog.available().isEmpty() &&
               catalog.available().first().toMap().value(QStringLiteral("state")) == QLatin1String("update");
    }));
    installedId.clear();
    catalog.install(v110, QStringLiteral("demo"));
    ASSERT_TRUE(waitFor([&] { return !catalog.busy() && !installedId.isEmpty(); }))
        << catalog.status().toStdString();
    EXPECT_EQ(readPluginFile(QStringLiteral("main.js")), QByteArray("function onLoad() { 2 }"));
    EXPECT_EQ(readPluginFile(QStringLiteral("storage.json")), userStorage);
    EXPECT_TRUE(needsApproval);
    EXPECT_FALSE(QDir(m_dir.filePath(QStringLiteral("plugins")))
                     .entryList(QDir::Dirs | QDir::NoDotAndDotDot)
                     .join(u',')
                     .contains(u'.'));
}

TEST_F(PluginCatalogFixture, RefusesFilesThatDoNotMatchTheirHash) {
    FakeSource source;
    PluginCatalog catalog;
    catalog.setOfficialSourceForTests(
        QUrl(publishDemo(source, QStringLiteral("1.0.0"), {QStringLiteral("network")}, "function onLoad() {}",
                         /*corruptScript=*/true)));
    catalog.refresh();
    ASSERT_TRUE(waitFor([&] { return !catalog.busy() && !catalog.available().isEmpty(); }));
    bool installed = false;
    QObject::connect(&catalog, &PluginCatalog::installed, [&] { installed = true; });
    catalog.install(catalog.sources().first(), QStringLiteral("demo"));
    ASSERT_TRUE(waitFor([&] { return !catalog.busy(); }));
    EXPECT_FALSE(installed);
    EXPECT_TRUE(catalog.status().contains(QStringLiteral("SHA-256"))) << catalog.status().toStdString();
    EXPECT_FALSE(QFile::exists(m_dir.filePath(QStringLiteral("plugins/demo/main.js"))));
}

TEST_F(PluginCatalogFixture, UserSourcesCanBeAddedAndRemovedButNotTheOfficialOne) {
    PluginCatalog catalog;
    catalog.setOfficialSourceForTests(QUrl(QStringLiteral("http://127.0.0.1:9/official.json")));
    // (Loopback URLs: adding a source fetches it, and tests stay off the internet.)
    const QString mine = QStringLiteral("http://127.0.0.1:9/plugins/index.json");
    EXPECT_FALSE(catalog.addSource(QStringLiteral("http://example.org/index.json"))); // not https
    EXPECT_TRUE(catalog.addSource(mine));
    EXPECT_FALSE(catalog.addSource(mine)); // already there
    EXPECT_EQ(catalog.sources().size(), 2);
    catalog.removeSource(catalog.sources().first()); // the official source stays
    EXPECT_EQ(catalog.sources().size(), 2);
    catalog.removeSource(mine);
    EXPECT_EQ(catalog.sources().size(), 1);
    waitFor([&] { return !catalog.busy(); }, 20000); // let the failed fetch finish before teardown
}

} // namespace
} // namespace opus::ui
