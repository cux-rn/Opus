// SPDX-License-Identifier: GPL-3.0-or-later
#include "PluginCatalog.h"

#include "AppSettings.h"
#include "PluginManager.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QSet>
#include <QtCore/QSettings>
#include <QtCore/QVersionNumber>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <memory>

namespace opus::ui {

namespace {

constexpr qint64 kMaxIndexBytes = 1 << 20; // 1 MB
constexpr qint64 kMaxFileBytes = 4 << 20;  // 4 MB per plugin file
constexpr int kTimeoutMs = 20000;
constexpr auto kSourcesKey = "plugins/sources";

/// What a plugin installed from a source may contain: scripts, data, text and images. Never a
/// native library or an executable.
bool isAllowedPath(const QString& path) {
    static const QSet<QString> kSuffixes{
        QStringLiteral("json"), QStringLiteral("js"),  QStringLiteral("mjs"),
        QStringLiteral("md"),   QStringLiteral("txt"), QStringLiteral("png"),
        QStringLiteral("svg"),  QStringLiteral("jpg"), QStringLiteral("webp")};
    if (path.isEmpty() || path.size() > 200 || path.contains(u'\\') || path.contains(u':') ||
        path.startsWith(u'/')) {
        return false;
    }
    for (const QString& part : path.split(u'/')) {
        if (part.isEmpty() || part == QLatin1String(".") || part == QLatin1String("..")) {
            return false;
        }
    }
    return kSuffixes.contains(QFileInfo(path).suffix().toLower()) && path != QLatin1String("storage.json");
}

QSettings openSettings() {
    return {AppSettings::filePath(), QSettings::IniFormat};
}

QJsonObject readManifest(const QString& id) {
    QFile file(QDir(PluginManager::directoryPath()).filePath(id + QStringLiteral("/manifest.json")));
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QJsonDocument::fromJson(file.readAll()).object();
}

QStringList stringList(const QJsonValue& value) {
    QStringList out;
    for (const QJsonValue& v : value.toArray()) {
        out.append(v.toString());
    }
    return out;
}

QNetworkRequest makeRequest(const QUrl& url) {
    QNetworkRequest request(url);
    request.setRawHeader("User-Agent", "Opus/" + QCoreApplication::applicationVersion().toUtf8());
    request.setTransferTimeout(kTimeoutMs);
    return request;
}

} // namespace

PluginCatalog::PluginCatalog(QObject* parent)
    : QObject(parent) {}

bool PluginCatalog::isAllowedUrl(const QUrl& url) {
    if (!url.isValid() || url.host().isEmpty()) {
        return false;
    }
    if (url.scheme() == QLatin1String("https")) {
        return true;
    }
    const QString host = url.host().toLower();
    return url.scheme() == QLatin1String("http") &&
           (host == QLatin1String("127.0.0.1") || host == QLatin1String("localhost") ||
            host == QLatin1String("::1"));
}

std::optional<PluginCatalog::Index> PluginCatalog::parseIndex(const QByteArray& json, QString* error) {
    const auto fail = [error](const QString& why) -> std::optional<Index> {
        if (error != nullptr) {
            *error = why;
        }
        return std::nullopt;
    };
    static const QRegularExpression kId(QStringLiteral("^[a-z0-9][a-z0-9-]{0,63}$"));
    static const QRegularExpression kSha(QStringLiteral("^[0-9a-f]{64}$"));

    const QJsonDocument doc = QJsonDocument::fromJson(json);
    if (!doc.isObject() || !doc.object().value(QLatin1String("plugins")).isArray()) {
        return fail(QStringLiteral("not a plugin index (expected an object with a \"plugins\" list)"));
    }
    const QJsonObject root = doc.object();
    Index index;
    index.name = root.value(QLatin1String("name")).toString().trimmed();
    QSet<QString> ids;
    for (const QJsonValue& value : root.value(QLatin1String("plugins")).toArray()) {
        const QJsonObject p = value.toObject();
        Entry e;
        e.id = p.value(QLatin1String("id")).toString();
        if (!kId.match(e.id).hasMatch() || ids.contains(e.id)) {
            return fail(QStringLiteral("invalid or repeated plugin id \"%1\"").arg(e.id));
        }
        ids.insert(e.id);
        e.version = p.value(QLatin1String("version")).toString().trimmed();
        if (QVersionNumber::fromString(e.version).isNull()) {
            return fail(QStringLiteral("%1: invalid version \"%2\"").arg(e.id, e.version));
        }
        e.name = p.value(QLatin1String("name")).toString().trimmed();
        if (e.name.isEmpty()) {
            e.name = e.id;
        }
        e.description = p.value(QLatin1String("description")).toString().trimmed();
        e.author = p.value(QLatin1String("author")).toString().trimmed();
        if (const QUrl homepage(p.value(QLatin1String("homepage")).toString());
            homepage.scheme() == QLatin1String("https")) {
            e.homepage = homepage.toString();
        }
        e.permissions = stringList(p.value(QLatin1String("permissions")));
        if (e.permissions.contains(QLatin1String("audio.container"))) {
            return fail(QStringLiteral("%1: native plugins cannot be installed from a source").arg(e.id));
        }
        bool hasManifest = false;
        QSet<QString> paths;
        for (const QJsonValue& fv : p.value(QLatin1String("files")).toArray()) {
            const QJsonObject f = fv.toObject();
            File file{f.value(QLatin1String("path")).toString(),
                      QUrl(f.value(QLatin1String("url")).toString()),
                      f.value(QLatin1String("sha256")).toString().toLower().toLatin1()};
            if (!isAllowedPath(file.path) || paths.contains(file.path)) {
                return fail(QStringLiteral("%1: file \"%2\" is not allowed").arg(e.id, file.path));
            }
            if (!isAllowedUrl(file.url)) {
                return fail(QStringLiteral("%1: \"%2\" must be an https URL").arg(e.id, file.url.toString()));
            }
            if (!kSha.match(QString::fromLatin1(file.sha256)).hasMatch()) {
                return fail(QStringLiteral("%1: \"%2\" has no valid sha256").arg(e.id, file.path));
            }
            paths.insert(file.path);
            hasManifest = hasManifest || file.path == QLatin1String("manifest.json");
            e.files.push_back(std::move(file));
        }
        if (!hasManifest) {
            return fail(QStringLiteral("%1: no manifest.json").arg(e.id));
        }
        index.plugins.push_back(std::move(e));
    }
    return index;
}

QStringList PluginCatalog::userSources() const {
    return openSettings().value(QLatin1String(kSourcesKey)).toStringList();
}

QStringList PluginCatalog::sources() const {
    QStringList all{m_official.toString()};
    all += userSources();
    return all;
}

void PluginCatalog::refresh() {
    setStatus({});
    for (const QString& url : sources()) {
        fetchSource(url);
    }
}

bool PluginCatalog::addSource(const QString& url) {
    const QUrl parsed(url.trimmed());
    if (!isAllowedUrl(parsed) || sources().contains(parsed.toString())) {
        return false;
    }
    QStringList mine = userSources();
    mine.append(parsed.toString());
    openSettings().setValue(QLatin1String(kSourcesKey), mine);
    emit sourcesChanged();
    fetchSource(parsed.toString());
    return true;
}

void PluginCatalog::removeSource(const QString& url) {
    QStringList mine = userSources();
    if (!mine.removeAll(url)) {
        return; // unknown, or the official source, which stays
    }
    openSettings().setValue(QLatin1String(kSourcesKey), mine);
    m_indexes.remove(url);
    emit sourcesChanged();
    rebuildAvailable();
}

void PluginCatalog::fetchSource(const QString& url) {
    m_network.setProxy(
        AppSettings::parseNetworkProxy(openSettings().value(QStringLiteral("net/proxyUrl")).toString()));
    QNetworkReply* reply = m_network.get(makeRequest(QUrl(url)));
    beginWork();
    connect(reply, &QNetworkReply::finished, this, [this, reply, url] {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            setStatus(tr("Could not load the plugin source %1: %2").arg(url, reply->errorString()));
        } else {
            const QByteArray data = reply->read(kMaxIndexBytes + 1);
            QString error;
            const std::optional<Index> index =
                data.size() > kMaxIndexBytes ? std::nullopt : parseIndex(data, &error);
            if (!index) {
                setStatus(tr("Could not use the plugin source %1: %2")
                              .arg(url, error.isEmpty() ? QStringLiteral("larger than 1 MB") : error));
            } else if (sources().contains(url)) {
                m_indexes.insert(url, *index);
                rebuildAvailable();
            }
        }
        endWork();
    });
}

void PluginCatalog::rebuildAvailable() {
    QVariantList out;
    for (const QString& source : sources()) {
        const auto it = m_indexes.constFind(source);
        if (it == m_indexes.cend()) {
            continue;
        }
        const QString sourceName = it->name.isEmpty() ? QUrl(source).host() : it->name;
        for (const Entry& e : it->plugins) {
            const QString installed = readManifest(e.id).value(QLatin1String("version")).toString();
            const QString state = installed.isEmpty() ? QStringLiteral("install")
                                  : QVersionNumber::compare(QVersionNumber::fromString(e.version),
                                                            QVersionNumber::fromString(installed)) > 0
                                      ? QStringLiteral("update")
                                      : QStringLiteral("installed");
            out.append(QVariantMap{{QStringLiteral("id"), e.id},
                                   {QStringLiteral("name"), e.name},
                                   {QStringLiteral("version"), e.version},
                                   {QStringLiteral("description"), e.description},
                                   {QStringLiteral("author"), e.author},
                                   {QStringLiteral("homepage"), e.homepage},
                                   {QStringLiteral("permissions"), e.permissions},
                                   {QStringLiteral("sourceUrl"), source},
                                   {QStringLiteral("sourceName"), sourceName},
                                   {QStringLiteral("official"), source == m_official.toString()},
                                   {QStringLiteral("installedVersion"), installed},
                                   {QStringLiteral("state"), state}});
        }
    }
    m_available = out;
    emit availableChanged();
}

void PluginCatalog::install(const QString& sourceUrl, const QString& id) {
    const auto it = m_indexes.constFind(sourceUrl);
    const Entry* entry = nullptr;
    if (it != m_indexes.cend()) {
        for (const Entry& e : it->plugins) {
            if (e.id == id) {
                entry = &e;
            }
        }
    }
    if (entry == nullptr) {
        setStatus(tr("Plugin %1 is not in that source any more. Refresh and try again.").arg(id));
        return;
    }
    struct Download {
        Entry entry;
        QHash<QString, QByteArray> files;
        int remaining = 0;
        QString error;
    };
    auto download = std::make_shared<Download>();
    download->entry = *entry;
    download->remaining = static_cast<int>(entry->files.size());
    setStatus({});
    beginWork();
    for (const File& file : entry->files) {
        QNetworkReply* reply = m_network.get(makeRequest(file.url));
        connect(reply, &QNetworkReply::finished, this, [this, reply, file, download, sourceUrl] {
            reply->deleteLater();
            if (download->error.isEmpty()) {
                const QByteArray data = reply->read(kMaxFileBytes + 1);
                if (reply->error() != QNetworkReply::NoError) {
                    download->error = reply->errorString();
                } else if (data.size() > kMaxFileBytes) {
                    download->error = tr("%1 is larger than 4 MB").arg(file.path);
                } else if (QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex() !=
                           file.sha256) {
                    download->error = tr("%1 does not match its SHA-256 in the source").arg(file.path);
                } else {
                    download->files.insert(file.path, data);
                }
            }
            if (--download->remaining == 0) {
                if (download->error.isEmpty()) {
                    finishInstall(sourceUrl, download->entry, download->files);
                } else {
                    setStatus(tr("Did not install %1: %2").arg(download->entry.name, download->error));
                }
                endWork();
            }
        });
    }
}

void PluginCatalog::finishInstall(const QString& sourceUrl, const Entry& entry,
                                  const QHash<QString, QByteArray>& files) {
    Q_UNUSED(sourceUrl)
    const auto refuse = [this, &entry](const QString& why) {
        setStatus(tr("Did not install %1: %2").arg(entry.name, why));
    };
    // The manifest must say what the source said, so the source cannot hide a permission.
    const QJsonObject manifest =
        QJsonDocument::fromJson(files.value(QStringLiteral("manifest.json"))).object();
    const QStringList permissions = stringList(manifest.value(QLatin1String("permissions")));
    const QString entryFile = manifest.value(QLatin1String("entry")).toString(QStringLiteral("main.js"));
    if (manifest.value(QLatin1String("id")).toString() != entry.id ||
        manifest.value(QLatin1String("version")).toString().trimmed() != entry.version ||
        QSet<QString>(permissions.cbegin(), permissions.cend()) !=
            QSet<QString>(entry.permissions.cbegin(), entry.permissions.cend()) ||
        !files.contains(entryFile)) {
        refuse(tr("its manifest does not match the source (id, version, permissions or entry file)"));
        return;
    }

    const QDir root(PluginManager::directoryPath());
    const QString target = root.filePath(entry.id);
    const QString staging = root.filePath(QStringLiteral(".installing-") + entry.id);
    QDir(staging).removeRecursively();
    for (auto it = files.cbegin(); it != files.cend(); ++it) {
        const QString path = QDir(staging).filePath(it.key());
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile out(path);
        if (!out.open(QIODevice::WriteOnly) || out.write(it.value()) != it.value().size()) {
            QDir(staging).removeRecursively();
            refuse(tr("could not write to the plugins folder"));
            return;
        }
    }
    // The plugin's own settings (API keys, tokens) stay across updates.
    const QString storage = QDir(target).filePath(QStringLiteral("storage.json"));
    if (QFile::exists(storage)) {
        QFile::copy(storage, QDir(staging).filePath(QStringLiteral("storage.json")));
    }
    const QStringList oldPermissions = stringList(readManifest(entry.id).value(QLatin1String("permissions")));
    const bool wasInstalled = QFileInfo::exists(target);
    bool needsApproval = false;
    for (const QString& p : permissions) {
        needsApproval = needsApproval || (wasInstalled && !oldPermissions.contains(p));
    }

    const QString old = root.filePath(
        QStringLiteral(".replaced-%1-%2").arg(entry.id).arg(QDateTime::currentMSecsSinceEpoch()));
    if (wasInstalled && !QDir().rename(target, old)) {
        QDir(staging).removeRecursively();
        refuse(tr("the installed copy is in use; close what uses it and try again"));
        return;
    }
    if (!QDir().rename(staging, target)) {
        if (wasInstalled) {
            QDir().rename(old, target); // put the previous copy back
        }
        QDir(staging).removeRecursively();
        refuse(tr("could not write to the plugins folder"));
        return;
    }
    QDir(old).removeRecursively();
    rebuildAvailable();
    emit installed(entry.id, needsApproval);
}

void PluginCatalog::setStatus(const QString& status) {
    if (status != m_status) {
        m_status = status;
        emit statusChanged();
    }
}

void PluginCatalog::beginWork() {
    if (m_pending++ == 0) {
        emit busyChanged();
    }
}

void PluginCatalog::endWork() {
    if (--m_pending == 0) {
        emit busyChanged();
    }
}

} // namespace opus::ui
