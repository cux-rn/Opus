// SPDX-License-Identifier: GPL-3.0-or-later
#include "PluginManager.h"

#include "AppSettings.h"
#include "LibraryModel.h"
#include "LyricsModel.h"
#include "PlaybackController.h"
#include "UserLibrary.h"
#include "opus/audio/ContainerPluginRegistry.h"
#include "opus/audio/PlayOrder.h"
#include "opus/audio/TagWriter.h"
#include "opus/audio/Tags.h"
#include "opus/library/ThirdPartyImport.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QEventLoop>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMetaObject>
#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>
#include <QtCore/QRandomGenerator>
#include <QtCore/QSaveFile>
#include <QtCore/QSettings>
#include <QtCore/QStandardPaths>
#include <QtCore/QThreadPool>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtCore/QUrlQuery>
#include <QtGui/QDesktopServices>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkProxy>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>
#include <QtQml/QJSEngine>
#include <QtQml/QJSValue>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <span>

namespace opus::ui {

namespace {

constexpr int kHttpTimeoutMs = 6000;
constexpr int kWorkerHttpTimeoutMs = 6500;
constexpr qint64 kMaxHttpBytes = 16 * 1024 * 1024; // 16 MiB cap per plugin HTTP response
constexpr int kMaxOnlineAutoSkipStreak = 6;

QMutex& pluginStorageMutex() {
    static QMutex m;
    return m;
}

void applyHostDefaultHeaders(QNetworkRequest& req, const QUrl& url) {
    req.setHeader(QNetworkRequest::UserAgentHeader,
                  QStringLiteral("Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
                                 "(KHTML, like Gecko) Chrome/126.0.0.0 Safari/537.36"));
    if (!req.hasRawHeader("Referer")) {
        const QString host = url.host().toLower();
        if (host.endsWith(QLatin1String("126.net")) || host.endsWith(QLatin1String("163.com"))) {
            req.setRawHeader("Referer", "https://music.163.com/");
        } else if (host.endsWith(QLatin1String("gtimg.cn")) || host.endsWith(QLatin1String("qq.com"))) {
            req.setRawHeader("Referer", "https://y.qq.com/");
        } else if (host.endsWith(QLatin1String("kugou.com"))) {
            req.setRawHeader("Referer", "https://www.kugou.com/");
        } else if (host.endsWith(QLatin1String("hdslb.com")) ||
                   host.endsWith(QLatin1String("bilibili.com")) ||
                   host.endsWith(QLatin1String("bilivideo.com")) ||
                   host.endsWith(QLatin1String("bilivideo.cn"))) {
            req.setRawHeader("Referer", "https://www.bilibili.com/");
        } else if (host.endsWith(QLatin1String("kuwo.cn"))) {
            req.setRawHeader("Referer", "https://www.kuwo.cn/");
        }
    }
}

QString& testDirOverride() {
    static QString dir;
    return dir;
}

QString resolvePluginsDir() {
    if (!testDirOverride().isEmpty()) {
        return testDirOverride();
    }
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/plugins");
}

QString resolveSettingsFile() {
    if (!testDirOverride().isEmpty()) {
        return testDirOverride() + QStringLiteral("/plugins.ini");
    }
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) +
           QStringLiteral("/settings.ini");
}

QStringList sanitizePermissions(const QJsonArray& arr) {
    static const QSet<QString> kKnown = {
        QStringLiteral("playback.read"),   QStringLiteral("playback.control"), QStringLiteral("library.read"),
        QStringLiteral("settings.read"),   QStringLiteral("network"),          QStringLiteral("storage"),
        QStringLiteral("audio.container"),
    };
    QStringList out;
    for (const QJsonValue& v : arr) {
        const QString p = v.toString().trimmed();
        if (kKnown.contains(p) && !out.contains(p)) {
            out.append(p);
        }
    }
    return out;
}

bool isSafeRelativePluginPath(const QString& rel) {
    if (rel.isEmpty() || rel.startsWith(u'/') || rel.startsWith(u'\\') ||
        rel.contains(QStringLiteral(".."))) {
        return false;
    }
    return QDir::isRelativePath(rel);
}

QVariantList parseSettingsSchema(const QJsonArray& arr) {
    QVariantList out;
    for (const QJsonValue& v : arr) {
        if (!v.isObject()) {
            continue;
        }
        const QJsonObject o = v.toObject();
        const QString key = o.value(QStringLiteral("key")).toString().trimmed();
        if (key.isEmpty()) {
            continue;
        }
        QString type = o.value(QStringLiteral("type")).toString(QStringLiteral("text")).trimmed().toLower();
        if (type != QLatin1String("text") && type != QLatin1String("secret") &&
            type != QLatin1String("select")) {
            type = QStringLiteral("text");
        }
        QVariantList options;
        if (type == QLatin1String("select")) {
            const QJsonArray optsArr = o.value(QStringLiteral("options")).toArray();
            for (const QJsonValue& ov : optsArr) {
                if (ov.isObject()) {
                    const QJsonObject oo = ov.toObject();
                    const QString val = oo.value(QStringLiteral("value")).toString();
                    const QString lbl = oo.value(QStringLiteral("label")).toString(val);
                    if (!val.isEmpty()) {
                        options.append(
                            QVariantMap{{QStringLiteral("value"), val}, {QStringLiteral("label"), lbl}});
                    }
                } else if (ov.isString() && !ov.toString().isEmpty()) {
                    const QString s = ov.toString();
                    options.append(QVariantMap{{QStringLiteral("value"), s}, {QStringLiteral("label"), s}});
                }
            }
        }
        out.append(QVariantMap{
            {QStringLiteral("key"), key},
            {QStringLiteral("label"), o.value(QStringLiteral("label")).toString(key).trimmed()},
            {QStringLiteral("type"), type},
            {QStringLiteral("placeholder"), o.value(QStringLiteral("placeholder")).toString()},
            {QStringLiteral("description"), o.value(QStringLiteral("description")).toString()},
            {QStringLiteral("defaultValue"), o.value(QStringLiteral("default")).toString()},
            {QStringLiteral("options"), options},
        });
    }
    return out;
}

QVariantList parseActionsSchema(const QJsonArray& arr) {
    QVariantList out;
    for (const QJsonValue& v : arr) {
        if (!v.isObject()) {
            continue;
        }
        const QJsonObject o = v.toObject();
        const QString id = o.value(QStringLiteral("id")).toString().trimmed();
        if (id.isEmpty()) {
            continue;
        }
        out.append(QVariantMap{
            {QStringLiteral("id"), id},
            {QStringLiteral("label"), o.value(QStringLiteral("label")).toString(id).trimmed()},
        });
    }
    return out;
}

/// Permission-checked bridge object injected as `opus` inside each plugin's isolated QJSEngine.
class PluginHostBridge final : public QObject {
    Q_OBJECT

public:
    PluginHostBridge(QString pluginId, QSet<QString> permissions, QString storagePath,
                     QPointer<PlaybackController> playback, QPointer<LibraryModel> library,
                     QPointer<AppSettings> settings, QObject* parent = nullptr, QString proxyUrlOverride = {},
                     int httpTimeoutMs = kHttpTimeoutMs,
                     std::shared_ptr<std::atomic_bool> cancelFlag = nullptr)
        : QObject(parent)
        , m_pluginId(std::move(pluginId))
        , m_permissions(std::move(permissions))
        , m_storagePath(std::move(storagePath))
        , m_playback(std::move(playback))
        , m_library(std::move(library))
        , m_settings(std::move(settings))
        , m_proxyUrlOverride(std::move(proxyUrlOverride))
        , m_httpTimeoutMs(httpTimeoutMs)
        , m_cancelFlag(std::move(cancelFlag)) {}

    Q_INVOKABLE [[nodiscard]] bool hasPermission(const QString& perm) const {
        return m_permissions.contains(perm);
    }

    Q_INVOKABLE [[nodiscard]] QVariantMap playbackState() const {
        if (!m_permissions.contains(QStringLiteral("playback.read")) || !m_playback) {
            return {{QStringLiteral("denied"), !m_permissions.contains(QStringLiteral("playback.read"))}};
        }
        return {{QStringLiteral("hasTrack"), m_playback->hasTrack()},
                {QStringLiteral("playing"), m_playback->playing()},
                {QStringLiteral("title"), m_playback->title()},
                {QStringLiteral("artist"), m_playback->artist()},
                {QStringLiteral("path"), m_playback->currentPath()},
                {QStringLiteral("position"), m_playback->position()},
                {QStringLiteral("duration"), m_playback->duration()},
                {QStringLiteral("speed"), m_playback->speed()},
                {QStringLiteral("volume"), m_playback->volume()}};
    }

    Q_INVOKABLE bool playbackCommand(const QString& action, double value = 0.0) {
        if (!m_permissions.contains(QStringLiteral("playback.control")) || !m_playback) {
            return false;
        }
        if (action == QLatin1String("togglePlay")) {
            if (m_playback->hasTrack()) {
                m_playback->togglePlay();
            }
            return true;
        }
        if (action == QLatin1String("next")) {
            if (m_playback->hasTrack()) {
                m_playback->next();
            }
            return true;
        }
        if (action == QLatin1String("previous")) {
            if (m_playback->hasTrack()) {
                m_playback->previous();
            }
            return true;
        }
        if (action == QLatin1String("seek")) {
            if (m_playback->hasTrack()) {
                m_playback->seek(value);
            }
            return true;
        }
        if (action == QLatin1String("setSpeed")) {
            m_playback->setSpeed(value);
            return true;
        }
        if (action == QLatin1String("setVolume")) {
            m_playback->setVolume(value);
            return true;
        }
        return false;
    }

    Q_INVOKABLE [[nodiscard]] QVariantList searchLibrary(const QString& query, int maxResults = 20) const {
        if (!m_permissions.contains(QStringLiteral("library.read")) || !m_library) {
            return {};
        }
        return m_library->quickSearch(query, std::clamp(maxResults, 1, 100));
    }

    Q_INVOKABLE [[nodiscard]] int libraryCount() const {
        if (!m_permissions.contains(QStringLiteral("library.read")) || !m_library) {
            return -1;
        }
        return m_library->totalCount();
    }

    Q_INVOKABLE [[nodiscard]] QVariantMap settingsInfo() const {
        if (!m_permissions.contains(QStringLiteral("settings.read")) || !m_settings) {
            return {{QStringLiteral("denied"), !m_permissions.contains(QStringLiteral("settings.read"))}};
        }
        return {{QStringLiteral("theme"), m_settings->theme()},
                {QStringLiteral("accentTheme"), m_settings->accentTheme()}};
    }

    Q_INVOKABLE [[nodiscard]] QVariantMap httpGet(const QString& urlStr) {
        return httpRequest(QStringLiteral("GET"), urlStr, {}, {});
    }

    Q_INVOKABLE [[nodiscard]] QVariantMap httpRequest(const QString& method, const QString& urlStr,
                                                      const QVariantMap& headers = {},
                                                      const QString& bodyStr = {}) {
        if (!m_permissions.contains(QStringLiteral("network"))) {
            return {{QStringLiteral("ok"), false},
                    {QStringLiteral("error"), QStringLiteral("Permission denied: network")}};
        }
        const QString trimmed = urlStr.trimmed();
        if (!trimmed.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) &&
            !trimmed.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
            return {{QStringLiteral("ok"), false},
                    {QStringLiteral("error"), QStringLiteral("Only http:// and https:// URLs are allowed.")}};
        }
        QNetworkAccessManager nam;
        const QString proxyUrl = m_settings ? m_settings->networkProxyUrl() : m_proxyUrlOverride;
        if (!proxyUrl.trimmed().isEmpty()) {
            nam.setProxy(AppSettings::parseNetworkProxy(proxyUrl));
        }
        QNetworkRequest req{QUrl(trimmed)};
        req.setTransferTimeout(m_httpTimeoutMs);
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
        req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("OpusPlugin/%1").arg(m_pluginId));
        for (auto it = headers.constBegin(); it != headers.constEnd(); ++it) {
            const QByteArray k = it.key().trimmed().toUtf8();
            const QByteArray v = it.value().toString().toUtf8();
            if (!k.isEmpty()) {
                req.setRawHeader(k, v);
            }
        }
        if (m_cancelFlag && m_cancelFlag->load(std::memory_order_acquire)) {
            return {{QStringLiteral("ok"), false},
                    {QStringLiteral("status"), 0},
                    {QStringLiteral("body"), QString()},
                    {QStringLiteral("error"), QStringLiteral("cancelled")}};
        }
        const QString upperMethod = method.trimmed().toUpper();
        const QByteArray bodyBytes = bodyStr.toUtf8();
        QNetworkReply* reply = nullptr;
        if (upperMethod == QLatin1String("GET") || upperMethod.isEmpty()) {
            reply = nam.get(req);
        } else if (upperMethod == QLatin1String("POST")) {
            reply = nam.post(req, bodyBytes);
        } else if (upperMethod == QLatin1String("PUT")) {
            reply = nam.put(req, bodyBytes);
        } else if (upperMethod == QLatin1String("HEAD")) {
            reply = nam.head(req);
        } else if (upperMethod == QLatin1String("DELETE") && bodyBytes.isEmpty()) {
            reply = nam.deleteResource(req);
        } else {
            reply = nam.sendCustomRequest(req, upperMethod.toLatin1(), bodyBytes);
        }
        QEventLoop loop;
        QTimer timeoutTimer;
        timeoutTimer.setSingleShot(true);
        QObject::connect(&timeoutTimer, &QTimer::timeout, reply, &QNetworkReply::abort);
        QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        QTimer cancelPollTimer;
        if (m_cancelFlag) {
            cancelPollTimer.setInterval(40);
            QObject::connect(&cancelPollTimer, &QTimer::timeout, reply, [this, reply]() {
                if (m_cancelFlag && m_cancelFlag->load(std::memory_order_acquire)) {
                    reply->abort();
                }
            });
            cancelPollTimer.start();
        }
        timeoutTimer.start(m_httpTimeoutMs + 500);
        if (!reply->isFinished()) {
            loop.exec();
        }
        cancelPollTimer.stop();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool ok = reply->error() == QNetworkReply::NoError;
        const QString err = ok ? QString() : reply->errorString();
        const QString finalUrl = reply->url().toString();
        QVariantMap respHeaders;
        for (const auto& pair : reply->rawHeaderPairs()) {
            respHeaders.insert(QString::fromLatin1(pair.first).toLower(), QString::fromUtf8(pair.second));
        }
        const QByteArray body = reply->read(kMaxHttpBytes);
        reply->deleteLater();
        return {{QStringLiteral("ok"), ok},
                {QStringLiteral("status"), status},
                {QStringLiteral("finalUrl"), finalUrl},
                {QStringLiteral("headers"), respHeaders},
                {QStringLiteral("body"), QString::fromUtf8(body)},
                {QStringLiteral("error"), err}};
    }

    Q_INVOKABLE [[nodiscard]] QString storageGet(const QString& key) const {
        if (!m_permissions.contains(QStringLiteral("storage")) || m_storagePath.isEmpty()) {
            return {};
        }
        const QMutexLocker lock(&pluginStorageMutex());
        QFile f(m_storagePath);
        if (!f.open(QIODevice::ReadOnly)) {
            return {};
        }
        const QJsonObject obj = QJsonDocument::fromJson(f.readAll()).object();
        return obj.value(key).toString();
    }

    Q_INVOKABLE bool storageSet(const QString& key, const QString& value) {
        if (!m_permissions.contains(QStringLiteral("storage")) || m_storagePath.isEmpty() || key.isEmpty()) {
            return false;
        }
        const QMutexLocker lock(&pluginStorageMutex());
        QJsonObject obj;
        {
            QFile f(m_storagePath);
            if (f.open(QIODevice::ReadOnly)) {
                obj = QJsonDocument::fromJson(f.readAll()).object();
            }
        }
        obj.insert(key, value);
        QSaveFile out(m_storagePath);
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            return false;
        }
        out.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
        return out.commit();
    }

    Q_INVOKABLE [[nodiscard]] QString md5Hex(const QString& text) const {
        return QString::fromLatin1(QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Md5).toHex());
    }

    Q_INVOKABLE void log(const QString& message) const {
        qInfo("[plugin:%s] %s", qPrintable(m_pluginId), qPrintable(message));
    }

private:
    QString m_pluginId;
    QSet<QString> m_permissions;
    QString m_storagePath;
    QPointer<PlaybackController> m_playback;
    QPointer<LibraryModel> m_library;
    QPointer<AppSettings> m_settings;
    QString m_proxyUrlOverride;
    int m_httpTimeoutMs = kHttpTimeoutMs;
    std::shared_ptr<std::atomic_bool> m_cancelFlag;
};

} // namespace

PluginManager::PluginManager(QObject* parent)
    : QObject(parent)
    , m_onlineOrder(std::make_unique<audio::PlayOrder>()) {
    m_resolvePool.setMaxThreadCount(4);
    m_cachePool.setMaxThreadCount(2);
    m_cacheCancel = std::make_shared<std::atomic_bool>(false);
    loadEnabledSet();
    loadOnlineSearchHistory();
    reloadPlugins();
}

PluginManager::~PluginManager() {
    saveOnlineSession();
    if (m_onlineResolveCancel) {
        m_onlineResolveCancel->store(true, std::memory_order_release);
    }
    if (m_cacheCancel) {
        m_cacheCancel->store(true, std::memory_order_release);
    }
    if (m_onlineMvCancel) {
        m_onlineMvCancel->store(true, std::memory_order_release);
    }
    m_resolvePool.waitForDone(1500);
    m_cachePool.waitForDone(1500);
    unloadAllRuntimes();
}

void PluginManager::setPluginsDirForTests(const QString& dirPath) {
    testDirOverride() = dirPath;
}

void PluginManager::preloadEnabledContainerPlugins() {
    QSettings settings(resolveSettingsFile(), QSettings::IniFormat);
    const QStringList list = settings.value(QStringLiteral("plugins/enabled")).toStringList();
    QSet<QString> enabledIds;
    for (const QString& id : list) {
        if (!id.trimmed().isEmpty()) {
            enabledIds.insert(id.trimmed());
        }
    }
    if (enabledIds.isEmpty()) {
        return;
    }
    const QDir root(resolvePluginsDir());
    if (!root.exists()) {
        return;
    }
    const QFileInfoList subdirs = root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo& sub : subdirs) {
        if (sub.fileName().startsWith(u'.')) {
            continue; // PluginCatalog's staging and replaced copies, never plugins
        }
        QFile mf(QDir(sub.absoluteFilePath()).filePath(QStringLiteral("manifest.json")));
        if (!mf.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QJsonObject obj = QJsonDocument::fromJson(mf.readAll()).object();
        QString id = obj.value(QStringLiteral("id")).toString().trimmed();
        if (id.isEmpty()) {
            id = sub.fileName();
        }
        if (!enabledIds.contains(id)) {
            continue;
        }
        const QString nativeRel = obj.value(QStringLiteral("nativeContainer")).toString().trimmed();
        if (nativeRel.isEmpty() || !isSafeRelativePluginPath(nativeRel)) {
            continue;
        }
        const QStringList perms = sanitizePermissions(obj.value(QStringLiteral("permissions")).toArray());
        if (!perms.contains(QStringLiteral("audio.container"))) {
            continue;
        }
        const QString dllPath = QDir(sub.absoluteFilePath()).filePath(nativeRel);
        (void)audio::ContainerPluginRegistry::instance().loadPlugin(
            id.toStdString(), std::filesystem::path(dllPath.toStdWString()));
    }
}

void PluginManager::attachHost(PlaybackController* playback, LibraryModel* library, AppSettings* settings,
                               UserLibrary* userLibrary, QObject* lyrics) {
    m_playback = playback;
    m_library = library;
    m_settings = settings;
    m_userLibrary = userLibrary;
    if (auto* lm = qobject_cast<LyricsModel*>(lyrics)) {
        m_lyricsModel = lm;
    }
    if (m_playback) {
        connect(m_playback, &PlaybackController::externalPlaybackStarted, this,
                [this](bool isPluginOnlineTrack) {
                    if (!isPluginOnlineTrack) {
                        resetOnlinePlaybackContext();
                    }
                });
        connect(m_playback, &PlaybackController::stateChanged, this, [this] {
            if (m_playback && m_playback->playing() && !m_activeOnlineTrack.isEmpty()) {
                m_onlineAutoSkipStreak = 0;
                m_retriedCurrentStream = false;
            }
        });
        connect(m_playback, &PlaybackController::modesChanged, this, [this] {
            syncOnlineOrderModes();
            if (!m_onlineQueue.isEmpty()) {
                emit onlineQueueChanged();
            }
        });
        connect(m_playback, &PlaybackController::streamOpenFailed, this,
                [this](const QString& failedPath, const QString& err) {
                    if (!m_activeOnlineTrack.isEmpty()) {
                        // If a locally cached stream file failed to open in FFmpeg, purge the
                        // corrupt cache entry before retrying from the network.
                        if (!failedPath.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) &&
                            !failedPath.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
                            const QString cacheDir =
                                QDir::fromNativeSeparators(
                                    QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation))
                                        .filePath(QStringLiteral("streams")))
                                    .toCaseFolded();
                            const QString normFailed = QDir::fromNativeSeparators(failedPath).toCaseFolded();
                            if (!cacheDir.isEmpty() && normFailed.startsWith(cacheDir + QLatin1Char('/'))) {
                                QFile::remove(failedPath);
                            }
                        }
                        handleOnlineTrackFailure(err, /*allowRetry=*/true);
                    }
                });
        connect(m_playback, &PlaybackController::trackChanged, this, [this] {
            if (!m_playback || !m_playback->hasTrack()) {
                return;
            }
            const QString path = m_playback->currentPath();
            if (m_onlineMvForTrackPath != path) {
                cancelOnlineMvLoad();
                if (!m_onlineMvError.isEmpty() || !m_onlineMvStatus.isEmpty() || m_onlineMvActive) {
                    m_onlineMvError.clear();
                    m_onlineMvStatus.clear();
                    m_onlineMvActive = false;
                    m_onlineMvForTrackPath.clear();
                    emit onlineMvChanged();
                }
            }
            if (!m_onlineTrackResolving && !path.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) &&
                !path.startsWith(QLatin1String("https://"), Qt::CaseInsensitive) &&
                !path.startsWith(QLatin1String("online://"), Qt::CaseInsensitive)) {
                const bool isActiveCloudLocal =
                    !m_playingCloudQueueLocalPath.isEmpty() &&
                    QDir::fromNativeSeparators(path).compare(
                        QDir::fromNativeSeparators(m_playingCloudQueueLocalPath), Qt::CaseInsensitive) == 0;
                if (!isActiveCloudLocal) {
                    resetOnlinePlaybackContext();
                }
            }
            // Redact embedded credentials (e.g. WebDAV user:pass@host) before notifying third-party plugins.
            QString safePath = path;
            if (path.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) ||
                path.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
                QUrl sanitized(path);
                if (!sanitized.userInfo().isEmpty()) {
                    sanitized.setUserInfo(QString());
                    safePath = sanitized.toString();
                }
            }
            notifyTrackChanged({{QStringLiteral("title"), m_playback->title()},
                                {QStringLiteral("artist"), m_playback->artist()},
                                {QStringLiteral("path"), safePath},
                                {QStringLiteral("duration"), m_playback->duration()}});
        });
        connect(m_playback, &PlaybackController::queueEnded, this,
                [this] { advanceOnlineQueue(+1, /*fromAutoEnd=*/true); });
        connect(m_playback, &PlaybackController::onlineNextRequested, this,
                [this] { advanceOnlineQueue(+1, /*fromAutoEnd=*/false); });
        connect(m_playback, &PlaybackController::onlinePreviousRequested, this,
                [this] { advanceOnlineQueue(-1, /*fromAutoEnd=*/false); });
        connect(m_playback, &PlaybackController::deferredOnlinePlayRequested, this, [this](double startPos) {
            if (m_activeOnlineTrack.isEmpty() || !m_playback) {
                return;
            }
            QVariantMap resumeTrack = m_activeOnlineTrack;
            resumeTrack.remove(QStringLiteral("localPath"));
            playOnlineTrackInternal(resumeTrack, m_playback.data(), m_onlineQueueLyrics.data(),
                                    m_onlineQueueProxy, startPos, /*recordHistory=*/false);
        });
    }
    if (!m_quitHookConnected && QCoreApplication::instance() != nullptr) {
        m_quitHookConnected = true;
        connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this,
                [this] { saveOnlineSession(); });
    }
    reloadPlugins();
    if (m_restoreRequestedBeforeAttach || hasSavedOnlineSession()) {
        m_restoreRequestedBeforeAttach = false;
        LyricsModel* lm = m_pendingRestoreLyrics ? m_pendingRestoreLyrics.data() : m_lyricsModel.data();
        restoreOnlineSession(lm);
    }
}

QString PluginManager::activeOnlineTrackKey() const {
    return m_activeOnlineTrack.isEmpty() ? QString() : UserLibrary::makeOnlineTrackKey(m_activeOnlineTrack);
}

QString PluginManager::onlineSessionFilePath() const {
    if (!testDirOverride().isEmpty()) {
        return QDir(testDirOverride()).filePath(QStringLiteral("online_session.json"));
    }
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
           QStringLiteral("/online_session.json");
}

void PluginManager::saveOnlineSession() {
    const QString path = onlineSessionFilePath();
    if (path.isEmpty()) {
        return;
    }
    QJsonObject root;
    const bool active = !m_activeOnlineTrack.isEmpty();
    root.insert(QStringLiteral("active"), active);
    if (active) {
        QVariantMap cleanTrack = m_activeOnlineTrack;
        cleanTrack.remove(QStringLiteral("streamHeaders"));
        const QString lp = cleanTrack.value(QStringLiteral("localPath")).toString();
        if (QDir::fromNativeSeparators(lp).contains(QLatin1String("/cache/streams/"), Qt::CaseInsensitive)) {
            cleanTrack.remove(QStringLiteral("localPath"));
        }
        root.insert(QStringLiteral("activeTrack"), QJsonObject::fromVariantMap(cleanTrack));
        double pos = 0.0;
        if (m_playback && m_playback->hasTrack()) {
            pos = std::max(0.0, m_playback->position());
        }
        root.insert(QStringLiteral("position"), pos);
        root.insert(QStringLiteral("proxyUrl"), m_onlineQueueProxy);

        // Save up to 200 items centered around m_onlineQueueIndex so Next/Prev & Up Next survive restart.
        QJsonArray qArr;
        int savedIdx = 0;
        if (!m_onlineQueue.isEmpty()) {
            constexpr int kMaxSavedQueue = 200;
            const int total = static_cast<int>(m_onlineQueue.size());
            const int curIdx = std::clamp(m_onlineQueueIndex, 0, total - 1);
            int start = 0;
            int end = total;
            if (total > kMaxSavedQueue) {
                start = std::max(0, curIdx - kMaxSavedQueue / 2);
                end = std::min(total, start + kMaxSavedQueue);
                start = std::max(0, end - kMaxSavedQueue);
            }
            savedIdx = curIdx - start;
            for (int i = start; i < end; ++i) {
                QVariantMap qt = m_onlineQueue.at(i).toMap();
                qt.remove(QStringLiteral("streamHeaders"));
                qArr.append(QJsonObject::fromVariantMap(qt));
            }
        } else {
            qArr.append(QJsonObject::fromVariantMap(cleanTrack));
            savedIdx = 0;
        }
        root.insert(QStringLiteral("queue"), qArr);
        root.insert(QStringLiteral("queueIndex"), savedIdx);
    }
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly)) {
        return;
    }
    out.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
    (void)out.commit();
}

bool PluginManager::hasSavedOnlineSession() const {
    QFile f(onlineSessionFilePath());
    if (!f.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
    if (!root.value(QStringLiteral("active")).toBool(false)) {
        return false;
    }
    const QJsonObject track = root.value(QStringLiteral("activeTrack")).toObject();
    return !track.value(QStringLiteral("title")).toString().trimmed().isEmpty();
}

void PluginManager::restoreOnlineSession(LyricsModel* lyrics) {
    if (lyrics != nullptr) {
        m_lyricsModel = lyrics;
    }
    if (m_onlineSessionRestored) {
        return;
    }
    if (!m_playback) {
        m_restoreRequestedBeforeAttach = true;
        m_pendingRestoreLyrics = lyrics;
        return;
    }
    if (m_playback->hasTrack()) {
        return;
    }
    m_onlineSessionRestored = true;
    const QString path = onlineSessionFilePath();
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        return;
    }
    const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
    if (!root.value(QStringLiteral("active")).toBool(false)) {
        return;
    }
    const QVariantMap track = root.value(QStringLiteral("activeTrack")).toObject().toVariantMap();
    if (track.isEmpty() || track.value(QStringLiteral("title")).toString().trimmed().isEmpty()) {
        return;
    }
    const double savedPos = std::max(0.0, root.value(QStringLiteral("position")).toDouble(0.0));
    const QString savedProxy = root.value(QStringLiteral("proxyUrl")).toString().trimmed();

    QVariantList queue;
    const QJsonArray qArr = root.value(QStringLiteral("queue")).toArray();
    queue.reserve(qArr.size());
    for (const QJsonValue& v : qArr) {
        if (v.isObject()) {
            queue.append(v.toObject().toVariantMap());
        }
    }
    if (queue.isEmpty()) {
        queue.append(track);
    }
    const int idx =
        std::clamp(root.value(QStringLiteral("queueIndex")).toInt(0), 0, static_cast<int>(queue.size()) - 1);

    m_onlineQueue = queue;
    m_onlineQueueIndex = idx;
    m_onlineHistory.clear();
    m_onlineOrder->reset(static_cast<int>(m_onlineQueue.size()));
    syncOnlineOrderModes();
    m_onlineQueueLyrics = lyrics;
    m_onlineQueueProxy =
        !savedProxy.isEmpty() ? savedProxy : (m_settings ? m_settings->networkProxyUrl() : QString());
    m_activeOnlineTrack = track;
    emit activeOnlineTrackChanged();
    m_playback->setOnlineQueueActive(true);
    emit onlineQueueChanged();

    const QString title = track.value(QStringLiteral("title")).toString().trimmed();
    const QString artist = track.value(QStringLiteral("artist")).toString().trimmed();
    const QString album = track.value(QStringLiteral("album")).toString().trimmed();
    const QString coverUrl = track.value(QStringLiteral("coverUrl")).toString().trimmed();
    const double durationSec = std::max(0.0, track.value(QStringLiteral("duration"), 0.0).toDouble());
    const QString pluginId = track.value(QStringLiteral("pluginId")).toString().trimmed();
    const QString trackId = track.value(QStringLiteral("id")).toString().trimmed();
    const QString sourcePlatform = track.value(QStringLiteral("source")).toString().trimmed();

    // Check if we already have the audio cached on SSD (local library or stream cache) so we can
    // prepare it paused with zero network latency; otherwise populate deferred UI state and resolve on Play.
    QString localPath = track.value(QStringLiteral("localPath")).toString().trimmed();
    if (localPath.isEmpty() || !QFileInfo::exists(localPath)) {
        localPath = findLocalLibraryTrackPath(title, artist, durationSec);
    }
    bool fromStreamCache = false;
    if (localPath.isEmpty() && !pluginId.isEmpty() && !trackId.isEmpty()) {
        const QString cachedStream = findCachedStreamPath(pluginId, trackId);
        if (!cachedStream.isEmpty()) {
            localPath = cachedStream;
            fromStreamCache = true;
        }
    }
    if (!localPath.isEmpty() && QFileInfo::exists(localPath)) {
        m_playingCloudQueueLocalPath = localPath;
        m_playback->playLocalTrackInCloudQueue(m_library.data(), localPath, title, artist, coverUrl,
                                               durationSec, album, sourcePlatform, fromStreamCache, savedPos,
                                               /*startPaused=*/true);
        if (lyrics != nullptr) {
            lyrics->setTrackPath(localPath);
        }
    } else {
        m_playingCloudQueueLocalPath.clear();
        const QString key = UserLibrary::makeOnlineTrackKey(track);
        m_playback->prepareDeferredOnlineTrack(key, title, artist, coverUrl, durationSec, savedPos, album,
                                               sourcePlatform);
    }
}

void PluginManager::resetOnlinePlaybackContext(bool clearPersistedSession) {
    ++m_onlineResolveGen;
    if (m_onlineResolveCancel) {
        m_onlineResolveCancel->store(true, std::memory_order_release);
    }
    const bool wasResolving = m_onlineTrackResolving;
    m_onlineTrackResolving = false;
    const bool hadQueue = !m_onlineQueue.isEmpty();
    m_playingCloudQueueLocalPath.clear();
    m_onlineQueue.clear();
    m_onlineQueueIndex = -1;
    m_onlineOrder->reset(0);
    m_onlineHistory.clear();
    m_onlineAutoSkipStreak = 0;
    m_retriedCurrentStream = false;
    if (m_playback) {
        m_playback->setOnlineQueueActive(false);
    }
    if (wasResolving) {
        emit onlineTracksChanged();
    }
    if (hadQueue) {
        emit onlineQueueChanged();
    }
    if (!m_activeOnlineTrack.isEmpty()) {
        m_activeOnlineTrack.clear();
        emit activeOnlineTrackChanged();
    }
    if (clearPersistedSession) {
        saveOnlineSession();
    }
}

void PluginManager::syncOnlineOrderModes() {
    if (!m_playback || m_onlineQueue.isEmpty()) {
        return;
    }
    const int rep = m_playback->repeatMode();
    m_onlineOrder->setRepeat(rep == 1   ? audio::RepeatMode::All
                             : rep == 2 ? audio::RepeatMode::One
                                        : audio::RepeatMode::Off);
    const bool wantShuffle = m_playback->shuffle();
    if (wantShuffle != m_onlineOrder->shuffle()) {
        const std::uint64_t seed = QRandomGenerator::global()->generate64();
        m_onlineOrder->setShuffle(wantShuffle, std::max(0, m_onlineQueueIndex), seed ? seed : 1ULL);
    }
}

QString PluginManager::pluginsDirectory() const {
    return resolvePluginsDir();
}

QString PluginManager::directoryPath() {
    return resolvePluginsDir();
}

QVariantList PluginManager::plugins() const {
    QVariantList out;
    out.reserve(static_cast<qsizetype>(m_plugins.size()));
    for (const PluginInfo& p : m_plugins) {
        out.append(QVariantMap{
            {QStringLiteral("id"), p.id},
            {QStringLiteral("name"), p.name},
            {QStringLiteral("version"), p.version},
            {QStringLiteral("author"), p.author},
            {QStringLiteral("description"), p.description},
            {QStringLiteral("permissions"), p.permissions},
            {QStringLiteral("extensions"), p.containerExtensions},
            {QStringLiteral("nativeContainer"), p.nativeContainer},
            {QStringLiteral("settings"), p.settingsSchema},
            {QStringLiteral("actions"), p.actionsSchema},
            {QStringLiteral("configurable"), !p.settingsSchema.isEmpty() || !p.actionsSchema.isEmpty()},
            {QStringLiteral("enabled"), p.enabled},
            {QStringLiteral("loaded"), p.loaded},
            {QStringLiteral("error"), p.error}});
    }
    return out;
}

int PluginManager::enabledCount() const {
    int n = 0;
    for (const PluginInfo& p : m_plugins) {
        if (p.enabled) {
            ++n;
        }
    }
    return n;
}

QStringList PluginManager::containerExtensions() const {
    const auto exts = audio::ContainerPluginRegistry::instance().registeredExtensions();
    QStringList out;
    out.reserve(static_cast<qsizetype>(exts.size()));
    for (const std::string& e : exts) {
        out.append(QString::fromUtf8(e.data(), static_cast<qsizetype>(e.size())));
    }
    return out;
}

void PluginManager::loadEnabledSet() {
    m_enabledIds.clear();
    QSettings settings(resolveSettingsFile(), QSettings::IniFormat);
    const QStringList list = settings.value(QStringLiteral("plugins/enabled")).toStringList();
    for (const QString& id : list) {
        if (!id.trimmed().isEmpty()) {
            m_enabledIds.insert(id.trimmed());
        }
    }
}

void PluginManager::saveEnabledSet() const {
    QSettings settings(resolveSettingsFile(), QSettings::IniFormat);
    QStringList list(m_enabledIds.begin(), m_enabledIds.end());
    std::sort(list.begin(), list.end());
    settings.setValue(QStringLiteral("plugins/enabled"), list);
}

void PluginManager::unloadAllRuntimes() {
    for (LoadedRuntime& rt : m_runtimes) {
        if (rt.engine) {
            QJSValue fn = rt.engine->globalObject().property(QStringLiteral("onUnload"));
            if (fn.isCallable()) {
                (void)fn.call();
            }
        }
    }
    m_runtimes.clear();
    audio::ContainerPluginRegistry::instance().unloadAll();
}

void PluginManager::unloadPluginRuntime(const QString& id) {
    audio::ContainerPluginRegistry::instance().unloadPlugin(id.toStdString());
    for (auto it = m_runtimes.begin(); it != m_runtimes.end(); ++it) {
        if (it->id == id) {
            if (it->engine) {
                QJSValue fn = it->engine->globalObject().property(QStringLiteral("onUnload"));
                if (fn.isCallable()) {
                    (void)fn.call();
                }
            }
            m_runtimes.erase(it);
            return;
        }
    }
}

void PluginManager::loadPluginRuntime(PluginInfo& info) {
    unloadPluginRuntime(info.id);
    info.loaded = false;
    info.error.clear();
    info.containerExtensions.clear();

    bool loadedAny = false;
    if (!info.nativeContainer.isEmpty()) {
        if (!info.permissions.contains(QStringLiteral("audio.container"))) {
            info.error = QStringLiteral("Missing required permission: audio.container");
            return;
        }
        if (!isSafeRelativePluginPath(info.nativeContainer)) {
            info.error = QStringLiteral("Invalid nativeContainer path: %1").arg(info.nativeContainer);
            return;
        }
        const QString dllPath = QDir(info.dirPath).filePath(info.nativeContainer);
        auto res = audio::ContainerPluginRegistry::instance().loadPlugin(
            info.id.toStdString(), std::filesystem::path(dllPath.toStdWString()));
        if (!res) {
            info.error = QString::fromStdString(res.error().message);
            return;
        }
        for (const std::string& ext : *res) {
            info.containerExtensions.append(
                QString::fromUtf8(ext.data(), static_cast<qsizetype>(ext.size())));
        }
        loadedAny = true;
    }

    const QString scriptPath =
        info.entryFile.isEmpty() ? QString() : QDir(info.dirPath).filePath(info.entryFile);
    if (scriptPath.isEmpty() || (loadedAny && !QFile::exists(scriptPath))) {
        info.loaded = loadedAny;
        return;
    }
    QFile f(scriptPath);
    if (!f.open(QIODevice::ReadOnly)) {
        if (!loadedAny) {
            info.error = QStringLiteral("Cannot open entry script: %1").arg(info.entryFile);
        } else {
            info.loaded = true;
        }
        return;
    }
    const QString source = QString::fromUtf8(f.readAll());

    auto engine = std::make_unique<QJSEngine>();
    const QSet<QString> permSet(info.permissions.begin(), info.permissions.end());
    const QString storagePath = QDir(info.dirPath).filePath(QStringLiteral("storage.json"));
    auto* bridge =
        new PluginHostBridge(info.id, permSet, storagePath, m_playback, m_library, m_settings, engine.get());
    engine->globalObject().setProperty(QStringLiteral("opus"), engine->newQObject(bridge));

    const QJSValue evalRes = engine->evaluate(source, scriptPath);
    if (evalRes.isError()) {
        info.error = QStringLiteral("Line %1: %2")
                         .arg(evalRes.property(QStringLiteral("lineNumber")).toInt())
                         .arg(evalRes.toString());
        return;
    }
    QJSValue onLoad = engine->globalObject().property(QStringLiteral("onLoad"));
    if (onLoad.isCallable()) {
        const QJSValue loadRes = onLoad.call();
        if (loadRes.isError()) {
            info.error = loadRes.toString();
            return;
        }
    }
    const bool hasLyricsFn = engine->globalObject().property(QStringLiteral("searchLyrics")).isCallable();
    const bool hasMetadataFn = engine->globalObject().property(QStringLiteral("searchMetadata")).isCallable();
    const bool hasArtistFn = engine->globalObject().property(QStringLiteral("searchArtist")).isCallable();
    const bool hasTracksFn = engine->globalObject().property(QStringLiteral("searchTracks")).isCallable();
    const bool hasResolveStreamFn =
        engine->globalObject().property(QStringLiteral("resolveTrackStream")).isCallable();
    const bool hasAccountPlaylistsFn =
        engine->globalObject().property(QStringLiteral("listAccountPlaylists")).isCallable();
    const bool hasAccountPlaylistTracksFn =
        engine->globalObject().property(QStringLiteral("loadAccountPlaylistTracks")).isCallable();
    const bool hasAccountLikeFn =
        engine->globalObject().property(QStringLiteral("toggleAccountLike")).isCallable();
    const bool hasAccountPlaylistEditFn =
        engine->globalObject().property(QStringLiteral("modifyAccountPlaylistTrack")).isCallable();
    const bool hasSearchArtistsFn =
        engine->globalObject().property(QStringLiteral("searchArtists")).isCallable();
    const bool hasSearchAlbumsFn =
        engine->globalObject().property(QStringLiteral("searchAlbums")).isCallable();
    const bool hasSearchPlaylistsFn =
        engine->globalObject().property(QStringLiteral("searchPlaylists")).isCallable();
    const bool hasArtistDetailFn =
        engine->globalObject().property(QStringLiteral("getArtistDetail")).isCallable();
    const bool hasAlbumTracksFn =
        engine->globalObject().property(QStringLiteral("getAlbumTracks")).isCallable();
    const bool hasSearchSuggestionsFn =
        engine->globalObject().property(QStringLiteral("getSearchSuggestions")).isCallable();
    const bool hasHotSearchFn =
        engine->globalObject().property(QStringLiteral("getHotSearchKeywords")).isCallable();
    const bool hasResolveMvFn =
        engine->globalObject().property(QStringLiteral("resolveTrackMv")).isCallable();
    info.loaded = true;
    m_runtimes.push_back({info.id,
                          info.name.isEmpty() ? info.id : info.name,
                          scriptPath,
                          source,
                          permSet,
                          std::move(engine),
                          storagePath,
                          hasLyricsFn,
                          hasMetadataFn,
                          hasArtistFn,
                          hasTracksFn,
                          hasResolveStreamFn,
                          hasAccountPlaylistsFn,
                          hasAccountPlaylistTracksFn,
                          hasAccountLikeFn,
                          hasAccountPlaylistEditFn,
                          hasSearchArtistsFn,
                          hasSearchAlbumsFn,
                          hasSearchPlaylistsFn,
                          hasArtistDetailFn,
                          hasAlbumTracksFn,
                          hasSearchSuggestionsFn,
                          hasHotSearchFn,
                          hasResolveMvFn});
}

void PluginManager::reloadPlugins() {
    unloadAllRuntimes();
    m_plugins.clear();

    const QDir root(resolvePluginsDir());
    if (root.exists()) {
        const QFileInfoList subdirs = root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        for (const QFileInfo& sub : subdirs) {
            if (sub.fileName().startsWith(u'.')) {
                continue; // PluginCatalog's staging and replaced copies, never plugins
            }
            const QString manifestPath =
                QDir(sub.absoluteFilePath()).filePath(QStringLiteral("manifest.json"));
            QFile mf(manifestPath);
            if (!mf.open(QIODevice::ReadOnly)) {
                continue;
            }
            const QJsonObject obj = QJsonDocument::fromJson(mf.readAll()).object();
            if (obj.isEmpty()) {
                continue;
            }
            PluginInfo info;
            info.id = obj.value(QStringLiteral("id")).toString().trimmed();
            if (info.id.isEmpty()) {
                info.id = sub.fileName();
            }
            info.name = obj.value(QStringLiteral("name")).toString().trimmed();
            if (info.name.isEmpty()) {
                info.name = info.id;
            }
            info.version = obj.value(QStringLiteral("version")).toString(QStringLiteral("1.0.0")).trimmed();
            info.author = obj.value(QStringLiteral("author")).toString().trimmed();
            info.description = obj.value(QStringLiteral("description")).toString().trimmed();
            info.nativeContainer = obj.value(QStringLiteral("nativeContainer")).toString().trimmed();
            info.entryFile =
                obj.value(QStringLiteral("entry"))
                    .toString(info.nativeContainer.isEmpty() ? QStringLiteral("main.js") : QString())
                    .trimmed();
            info.dirPath = sub.absoluteFilePath();
            info.permissions = sanitizePermissions(obj.value(QStringLiteral("permissions")).toArray());
            info.settingsSchema = parseSettingsSchema(obj.value(QStringLiteral("settings")).toArray());
            info.actionsSchema = parseActionsSchema(obj.value(QStringLiteral("actions")).toArray());
            info.enabled = m_enabledIds.contains(info.id);
            if (info.enabled) {
                loadPluginRuntime(info);
            }
            m_plugins.push_back(std::move(info));
        }
    }
    emit pluginsChanged();
    loadCloudPlaylistsCache();
}

void PluginManager::setPluginEnabled(const QString& id, bool enabled) {
    if (enabled) {
        m_enabledIds.insert(id);
    } else {
        m_enabledIds.remove(id);
    }
    saveEnabledSet();
    bool containerChanged = false;
    for (PluginInfo& info : m_plugins) {
        if (info.id == id) {
            info.enabled = enabled;
            containerChanged = !info.nativeContainer.isEmpty();
            if (enabled) {
                loadPluginRuntime(info);
            } else {
                unloadPluginRuntime(id);
                info.containerExtensions.clear();
                info.loaded = false;
                info.error.clear();
            }
            break;
        }
    }
    emit pluginsChanged();
    if (containerChanged && m_library) {
        m_library->rescan();
    }
}

void PluginManager::openPluginsDirectory() const {
    const QString path = resolvePluginsDir();
    QDir().mkpath(path);
    QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}

bool PluginManager::installSamplePlugin() {
    const QString sampleDir = QDir(resolvePluginsDir()).filePath(QStringLiteral("hello-opus"));
    if (!QDir().mkpath(sampleDir)) {
        return false;
    }
    const QByteArray manifest = R"({
  "id": "hello-opus",
  "name": "Sample Lyrics & Track Logger",
  "version": "1.0.0",
  "author": "Opus Community",
  "description": "Starter plugin showing playback events, isolated storage, and custom searchLyrics/searchMetadata hooks.",
  "entry": "main.js",
  "permissions": ["playback.read", "storage"]
}
)";
    const QByteArray script = R"(function onLoad() {
  opus.log("Sample plugin loaded.");
}

function onTrackChanged(track) {
  if (track && track.title) {
    opus.storageSet("lastTitle", String(track.title));
  }
}

function searchLyrics(query) {
  return [];
}

function searchMetadata(query) {
  return [];
}
)";
    QFile mf(QDir(sampleDir).filePath(QStringLiteral("manifest.json")));
    if (!mf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    mf.write(manifest);
    mf.close();

    QFile sf(QDir(sampleDir).filePath(QStringLiteral("main.js")));
    if (!sf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    sf.write(script);
    sf.close();

    reloadPlugins();
    return true;
}

bool PluginManager::installLrclibPlugin() {
    const QString pluginDir = QDir(resolvePluginsDir()).filePath(QStringLiteral("lrclib-lyrics"));
    if (!QDir().mkpath(pluginDir)) {
        return false;
    }
    const QByteArray manifest = R"({
  "id": "lrclib-lyrics",
  "name": "LRCLIB Open Synced Lyrics",
  "version": "1.0.0",
  "author": "Opus Community",
  "description": "On-demand synced & plain lyrics lookup via lrclib.net open public API (zero background network traffic).",
  "entry": "main.js",
  "permissions": ["network"]
}
)";
    const QByteArray script = R"(function onLoad() {
  opus.log("LRCLIB lyrics provider ready (strictly on-demand).");
}

function searchLyrics(query) {
  if (!query || !query.title) {
    return [];
  }
  var title = String(query.title || "").trim();
  var artist = String(query.artist || "").trim();
  if (!title) {
    return [];
  }
  var url = "https://lrclib.net/api/search?track_name=" + encodeURIComponent(title);
  if (artist) {
    url += "&artist_name=" + encodeURIComponent(artist);
  }
  var resp = opus.httpGet(url);
  if (!resp || !resp.ok || !resp.body) {
    return [];
  }
  var rows = [];
  try {
    rows = JSON.parse(resp.body);
  } catch (e) {
    return [];
  }
  if (!Array.isArray(rows)) {
    return [];
  }
  var out = [];
  for (var i = 0; i < rows.length && out.length < 10; ++i) {
    var row = rows[i] || {};
    var synced = String(row.syncedLyrics || "").trim();
    var plain = String(row.plainLyrics || "").trim();
    var text = synced || plain;
    if (!text) {
      continue;
    }
    out.push({
      title: String(row.trackName || title),
      artist: String(row.artistName || artist),
      synced: synced.length > 0,
      lyrics: text
    });
  }
  return out;
}
)";
    QFile mf(QDir(pluginDir).filePath(QStringLiteral("manifest.json")));
    if (!mf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    mf.write(manifest);
    mf.close();

    QFile sf(QDir(pluginDir).filePath(QStringLiteral("main.js")));
    if (!sf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    sf.write(script);
    sf.close();

    reloadPlugins();
    return true;
}

void PluginManager::notifyTrackChanged(const QVariantMap& trackInfo) {
    for (LoadedRuntime& rt : m_runtimes) {
        if (!rt.engine || !rt.permissions.contains(QStringLiteral("playback.read"))) {
            continue;
        }
        QJSValue fn = rt.engine->globalObject().property(QStringLiteral("onTrackChanged"));
        if (fn.isCallable()) {
            (void)fn.call({rt.engine->toScriptValue(trackInfo)});
        }
    }
}

QVariantList PluginManager::queryPluginLyrics(const QString& title, const QString& artist) {
    QVariantList out;
    const QVariantMap query{{QStringLiteral("title"), title}, {QStringLiteral("artist"), artist}};
    for (LoadedRuntime& rt : m_runtimes) {
        if (!rt.engine) {
            continue;
        }
        QJSValue fn = rt.engine->globalObject().property(QStringLiteral("searchLyrics"));
        if (!fn.isCallable()) {
            continue;
        }
        const QJSValue res = fn.call({rt.engine->toScriptValue(query)});
        if (res.isError() || !res.isArray()) {
            continue;
        }
        QString pluginName = rt.id;
        for (const PluginInfo& info : m_plugins) {
            if (info.id == rt.id) {
                pluginName = info.name;
                break;
            }
        }
        const QVariantList arr = res.toVariant().toList();
        for (const QVariant& item : arr) {
            QVariantMap m = item.toMap();
            if (m.value(QStringLiteral("lyrics")).toString().trimmed().isEmpty()) {
                continue;
            }
            m.insert(QStringLiteral("pluginId"), rt.id);
            m.insert(QStringLiteral("pluginName"), pluginName);
            out.append(m);
        }
    }
    return out;
}

QVariantList PluginManager::queryPluginMetadata(const QString& title, const QString& artist) {
    QVariantList out;
    const QVariantMap query{{QStringLiteral("title"), title}, {QStringLiteral("artist"), artist}};
    for (LoadedRuntime& rt : m_runtimes) {
        if (!rt.engine) {
            continue;
        }
        QJSValue fn = rt.engine->globalObject().property(QStringLiteral("searchMetadata"));
        if (!fn.isCallable()) {
            continue;
        }
        const QJSValue res = fn.call({rt.engine->toScriptValue(query)});
        if (res.isError() || !res.isArray()) {
            continue;
        }
        QString pluginName = rt.id;
        for (const PluginInfo& info : m_plugins) {
            if (info.id == rt.id) {
                pluginName = info.name;
                break;
            }
        }
        const QVariantList arr = res.toVariant().toList();
        for (const QVariant& item : arr) {
            QVariantMap m = item.toMap();
            if (m.value(QStringLiteral("title")).toString().trimmed().isEmpty()) {
                continue;
            }
            m.insert(QStringLiteral("pluginId"), rt.id);
            m.insert(QStringLiteral("pluginName"), pluginName);
            out.append(m);
        }
    }
    return out;
}

QVariantList PluginManager::queryPluginArtistInfo(const QString& artist) {
    QVariantList out;
    const QString trimmed = artist.trimmed();
    if (trimmed.isEmpty()) {
        return out;
    }
    const QVariantMap query{{QStringLiteral("artist"), trimmed}, {QStringLiteral("name"), trimmed}};
    for (LoadedRuntime& rt : m_runtimes) {
        if (!rt.engine) {
            continue;
        }
        QJSValue fn = rt.engine->globalObject().property(QStringLiteral("searchArtist"));
        if (!fn.isCallable()) {
            continue;
        }
        const QJSValue res = fn.call({rt.engine->toScriptValue(query)});
        if (res.isError()) {
            continue;
        }
        QString pluginName = rt.id;
        for (const PluginInfo& info : m_plugins) {
            if (info.id == rt.id) {
                pluginName = info.name;
                break;
            }
        }
        auto appendOne = [&](const QVariant& item) {
            QVariantMap m = item.toMap();
            if (m.value(QStringLiteral("bio")).toString().trimmed().isEmpty() &&
                m.value(QStringLiteral("imageUrl")).toString().trimmed().isEmpty() &&
                m.value(QStringLiteral("tags")).toString().trimmed().isEmpty()) {
                return;
            }
            if (m.value(QStringLiteral("name")).toString().trimmed().isEmpty()) {
                m.insert(QStringLiteral("name"), trimmed);
            }
            m.insert(QStringLiteral("pluginId"), rt.id);
            m.insert(QStringLiteral("pluginName"), pluginName);
            out.append(m);
        };
        if (res.isArray()) {
            const QVariantList arr = res.toVariant().toList();
            for (const QVariant& item : arr) {
                appendOne(item);
            }
        } else if (res.isObject()) {
            appendOne(res.toVariant());
        }
    }
    return out;
}

int PluginManager::runPluginHookAsync(
    const QString& hookName, const QVariantMap& query,
    std::function<void(const QString& pluginId, const QString& pluginName, const QVariant& result)>
        onEachPlugin,
    std::function<void()> onAllDone, const QString& pluginFilterId) {
    struct TaskSpec {
        QString id;
        QString name;
        QString scriptPath;
        QString scriptSource;
        QSet<QString> permissions;
        QString storagePath;
    };

    const QString filterTrim = pluginFilterId.trimmed();
    std::vector<TaskSpec> tasks;
    for (const LoadedRuntime& rt : m_runtimes) {
        if (!filterTrim.isEmpty() && rt.id != filterTrim) {
            continue;
        }
        const bool match = (hookName == QLatin1String("searchLyrics") && rt.hasLyricsFn) ||
                           (hookName == QLatin1String("searchMetadata") && rt.hasMetadataFn) ||
                           (hookName == QLatin1String("searchArtist") && rt.hasArtistFn) ||
                           (hookName == QLatin1String("searchTracks") && rt.hasTracksFn) ||
                           (hookName == QLatin1String("searchArtists") && rt.hasSearchArtistsFn) ||
                           (hookName == QLatin1String("searchAlbums") && rt.hasSearchAlbumsFn) ||
                           (hookName == QLatin1String("searchPlaylists") && rt.hasSearchPlaylistsFn) ||
                           (hookName == QLatin1String("getSearchSuggestions") && rt.hasSearchSuggestionsFn) ||
                           (hookName == QLatin1String("getHotSearchKeywords") && rt.hasHotSearchFn);
        if (!match || rt.scriptSource.isEmpty()) {
            continue;
        }
        tasks.push_back({rt.id, rt.name, rt.scriptPath, rt.scriptSource, rt.permissions, rt.storagePath});
    }
    if (tasks.empty()) {
        return 0;
    }

    const QString proxyUrl = m_settings ? m_settings->networkProxyUrl() : QString();
    auto remaining = std::make_shared<std::atomic_int>(static_cast<int>(tasks.size()));
    auto sharedEach = std::make_shared<std::function<void(const QString&, const QString&, const QVariant&)>>(
        std::move(onEachPlugin));
    auto sharedDone = std::make_shared<std::function<void()>>(std::move(onAllDone));
    const QPointer<PluginManager> self(this);

    for (const TaskSpec& task : tasks) {
        QThreadPool::globalInstance()->start(
            [self, task, hookName, query, proxyUrl, remaining, sharedEach, sharedDone] {
                QVariant result;
                {
                    QJSEngine engine;
                    auto* bridge =
                        new PluginHostBridge(task.id, task.permissions, task.storagePath, nullptr, nullptr,
                                             nullptr, &engine, proxyUrl, kWorkerHttpTimeoutMs);
                    engine.globalObject().setProperty(QStringLiteral("opus"), engine.newQObject(bridge));
                    const QJSValue evalRes = engine.evaluate(task.scriptSource, task.scriptPath);
                    if (!evalRes.isError()) {
                        QJSValue fn = engine.globalObject().property(hookName);
                        if (fn.isCallable()) {
                            const QJSValue res = fn.call({engine.toScriptValue(query)});
                            if (!res.isError() && !res.isNull() && !res.isUndefined()) {
                                result = res.toVariant();
                            }
                        }
                    }
                }
                if (!self) {
                    return;
                }
                QMetaObject::invokeMethod(
                    self.data(),
                    [self, id = task.id, name = task.name, result = std::move(result), remaining, sharedEach,
                     sharedDone]() mutable {
                        if (!self) {
                            return;
                        }
                        if (sharedEach && *sharedEach) {
                            (*sharedEach)(id, name, result);
                        }
                        if (remaining->fetch_sub(1) == 1 && sharedDone && *sharedDone) {
                            (*sharedDone)();
                        }
                    },
                    Qt::QueuedConnection);
            });
    }
    return static_cast<int>(tasks.size());
}

int PluginManager::queryPluginLyricsAsync(const QString& title, const QString& artist,
                                          std::function<void(const QVariantList& hits)> onPluginHits,
                                          std::function<void()> onAllDone) {
    const QVariantMap query{{QStringLiteral("title"), title}, {QStringLiteral("artist"), artist}};
    auto cb = std::make_shared<std::function<void(const QVariantList&)>>(std::move(onPluginHits));
    return runPluginHookAsync(
        QStringLiteral("searchLyrics"), query,
        [cb](const QString& pluginId, const QString& pluginName, const QVariant& result) {
            if (!cb || !*cb || result.typeId() != QMetaType::QVariantList) {
                return;
            }
            QVariantList hits;
            const QVariantList arr = result.toList();
            for (const QVariant& item : arr) {
                QVariantMap m = item.toMap();
                if (m.value(QStringLiteral("lyrics")).toString().trimmed().isEmpty()) {
                    continue;
                }
                m.insert(QStringLiteral("pluginId"), pluginId);
                m.insert(QStringLiteral("pluginName"), pluginName);
                hits.append(m);
            }
            if (!hits.isEmpty()) {
                (*cb)(hits);
            }
        },
        std::move(onAllDone));
}

int PluginManager::queryPluginMetadataAsync(const QString& title, const QString& artist,
                                            std::function<void(const QVariantList& hits)> onPluginHits,
                                            std::function<void()> onAllDone) {
    const QVariantMap query{{QStringLiteral("title"), title}, {QStringLiteral("artist"), artist}};
    auto cb = std::make_shared<std::function<void(const QVariantList&)>>(std::move(onPluginHits));
    return runPluginHookAsync(
        QStringLiteral("searchMetadata"), query,
        [cb](const QString& pluginId, const QString& pluginName, const QVariant& result) {
            if (!cb || !*cb || result.typeId() != QMetaType::QVariantList) {
                return;
            }
            QVariantList hits;
            const QVariantList arr = result.toList();
            for (const QVariant& item : arr) {
                QVariantMap m = item.toMap();
                if (m.value(QStringLiteral("title")).toString().trimmed().isEmpty()) {
                    continue;
                }
                m.insert(QStringLiteral("pluginId"), pluginId);
                m.insert(QStringLiteral("pluginName"), pluginName);
                hits.append(m);
            }
            if (!hits.isEmpty()) {
                (*cb)(hits);
            }
        },
        std::move(onAllDone));
}

int PluginManager::queryPluginArtistInfoAsync(const QString& artist,
                                              std::function<void(const QVariantList& hits)> onPluginHits,
                                              std::function<void()> onAllDone) {
    const QString trimmed = artist.trimmed();
    if (trimmed.isEmpty()) {
        return 0;
    }
    const QVariantMap query{{QStringLiteral("artist"), trimmed}, {QStringLiteral("name"), trimmed}};
    auto cb = std::make_shared<std::function<void(const QVariantList&)>>(std::move(onPluginHits));
    return runPluginHookAsync(
        QStringLiteral("searchArtist"), query,
        [cb, trimmed](const QString& pluginId, const QString& pluginName, const QVariant& result) {
            if (!cb || !*cb || !result.isValid()) {
                return;
            }
            QVariantList hits;
            auto appendOne = [&](const QVariant& item) {
                QVariantMap m = item.toMap();
                if (m.value(QStringLiteral("bio")).toString().trimmed().isEmpty() &&
                    m.value(QStringLiteral("imageUrl")).toString().trimmed().isEmpty() &&
                    m.value(QStringLiteral("tags")).toString().trimmed().isEmpty()) {
                    return;
                }
                if (m.value(QStringLiteral("name")).toString().trimmed().isEmpty()) {
                    m.insert(QStringLiteral("name"), trimmed);
                }
                m.insert(QStringLiteral("pluginId"), pluginId);
                m.insert(QStringLiteral("pluginName"), pluginName);
                hits.append(m);
            };
            if (result.typeId() == QMetaType::QVariantList) {
                for (const QVariant& item : result.toList()) {
                    appendOne(item);
                }
            } else if (result.typeId() == QMetaType::QVariantMap) {
                appendOne(result);
            }
            if (!hits.isEmpty()) {
                (*cb)(hits);
            }
        },
        std::move(onAllDone));
}

bool PluginManager::hasOnlineTrackPlugins() const {
    for (const LoadedRuntime& rt : m_runtimes) {
        if (rt.hasTracksFn) {
            return true;
        }
    }
    return false;
}

bool PluginManager::hasOnlineMvPlugins() const {
    for (const LoadedRuntime& rt : m_runtimes) {
        if (rt.hasResolveMvFn) {
            return true;
        }
    }
    return false;
}

QVariantList PluginManager::onlineTrackSources() const {
    QVariantList out;
    for (const LoadedRuntime& rt : m_runtimes) {
        if (rt.hasTracksFn) {
            out.append(QVariantMap{{QStringLiteral("id"), rt.id}, {QStringLiteral("name"), rt.name}});
        }
    }
    return out;
}

void PluginManager::loadOnlineSearchHistory() {
    QSettings settings(resolveSettingsFile(), QSettings::IniFormat);
    const QStringList raw = settings.value(QStringLiteral("online/searchHistory")).toStringList();
    m_onlineSearchHistory.clear();
    for (const QString& item : raw) {
        const QString t = item.trimmed();
        if (!t.isEmpty() && !m_onlineSearchHistory.contains(t, Qt::CaseInsensitive)) {
            m_onlineSearchHistory.append(t);
            if (m_onlineSearchHistory.size() >= 15) {
                break;
            }
        }
    }
}

void PluginManager::saveOnlineSearchHistory() const {
    QSettings settings(resolveSettingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("online/searchHistory"), m_onlineSearchHistory);
    settings.sync();
}

void PluginManager::recordOnlineSearchHistory(const QString& keyword) {
    const QString t = keyword.trimmed();
    if (t.isEmpty()) {
        return;
    }
    for (qsizetype i = m_onlineSearchHistory.size() - 1; i >= 0; --i) {
        if (m_onlineSearchHistory[i].compare(t, Qt::CaseInsensitive) == 0) {
            m_onlineSearchHistory.removeAt(i);
        }
    }
    m_onlineSearchHistory.prepend(t);
    while (m_onlineSearchHistory.size() > 15) {
        m_onlineSearchHistory.removeLast();
    }
    saveOnlineSearchHistory();
    emit onlineSearchHistoryChanged();
}

void PluginManager::removeOnlineSearchHistory(const QString& keyword) {
    const QString t = keyword.trimmed();
    if (t.isEmpty()) {
        return;
    }
    bool changed = false;
    for (qsizetype i = m_onlineSearchHistory.size() - 1; i >= 0; --i) {
        if (m_onlineSearchHistory[i].compare(t, Qt::CaseInsensitive) == 0) {
            m_onlineSearchHistory.removeAt(i);
            changed = true;
        }
    }
    if (changed) {
        saveOnlineSearchHistory();
        emit onlineSearchHistoryChanged();
    }
}

void PluginManager::clearOnlineSearchHistory() {
    if (m_onlineSearchHistory.isEmpty()) {
        return;
    }
    m_onlineSearchHistory.clear();
    saveOnlineSearchHistory();
    emit onlineSearchHistoryChanged();
}

void PluginManager::clearOnlineSearchSuggestions() {
    ++m_onlineSuggestGen;
    if (m_onlineSearchSuggestions.isEmpty()) {
        return;
    }
    m_onlineSearchSuggestions.clear();
    emit onlineSuggestionsChanged();
}

void PluginManager::requestOnlineSearchSuggestions(const QString& keyword, const QString& pluginFilterId) {
    const QString trimmed = keyword.trimmed();
    if (trimmed.isEmpty()) {
        clearOnlineSearchSuggestions();
        return;
    }
    ++m_onlineSuggestGen;
    const std::uint64_t gen = m_onlineSuggestGen;
    auto seen = std::make_shared<QSet<QString>>();
    m_onlineSearchSuggestions.clear();
    const QVariantMap query{{QStringLiteral("keyword"), trimmed}};
    const int started = runPluginHookAsync(
        QStringLiteral("getSearchSuggestions"), query,
        [this, gen, seen](const QString& pluginId, const QString& pluginName, const QVariant& result) {
            if (gen != m_onlineSuggestGen || result.typeId() != QMetaType::QVariantList) {
                return;
            }
            bool added = false;
            for (const QVariant& item : result.toList()) {
                if (m_onlineSearchSuggestions.size() >= 10) {
                    break;
                }
                QVariantMap m;
                if (item.typeId() == QMetaType::QString) {
                    const QString txt = item.toString().trimmed();
                    if (txt.isEmpty()) {
                        continue;
                    }
                    m.insert(QStringLiteral("text"), txt);
                    m.insert(QStringLiteral("type"), QStringLiteral("keyword"));
                } else {
                    m = item.toMap();
                    const QString txt = m.value(QStringLiteral("text")).toString().trimmed();
                    if (txt.isEmpty()) {
                        continue;
                    }
                    m.insert(QStringLiteral("text"), txt);
                    if (m.value(QStringLiteral("type")).toString().trimmed().isEmpty()) {
                        m.insert(QStringLiteral("type"), QStringLiteral("keyword"));
                    }
                }
                const QString dedupKey = m.value(QStringLiteral("type")).toString().toLower() +
                                         QLatin1Char(':') +
                                         m.value(QStringLiteral("text")).toString().toLower();
                if (seen->contains(dedupKey)) {
                    continue;
                }
                seen->insert(dedupKey);
                m.insert(QStringLiteral("pluginId"), pluginId);
                m.insert(QStringLiteral("source"), pluginName);
                m_onlineSearchSuggestions.append(m);
                added = true;
            }
            if (added) {
                emit onlineSuggestionsChanged();
            }
        },
        [this, gen]() {
            if (gen == m_onlineSuggestGen) {
                emit onlineSuggestionsChanged();
            }
        },
        pluginFilterId);
    if (started == 0) {
        emit onlineSuggestionsChanged();
    }
}

void PluginManager::loadOnlineHotKeywords(const QString& pluginFilterId) {
    ++m_onlineHotGen;
    const std::uint64_t gen = m_onlineHotGen;
    auto seen = std::make_shared<QSet<QString>>();
    auto freshBox = std::make_shared<QStringList>();
    const int started = runPluginHookAsync(
        QStringLiteral("getHotSearchKeywords"), QVariantMap{},
        [this, gen, seen, freshBox](const QString& /*pluginId*/, const QString& /*pluginName*/,
                                    const QVariant& result) {
            if (gen != m_onlineHotGen || result.typeId() != QMetaType::QVariantList) {
                return;
            }
            bool added = false;
            for (const QVariant& item : result.toList()) {
                if (freshBox->size() >= 16) {
                    break;
                }
                const QString kw = (item.typeId() == QMetaType::QString)
                                       ? item.toString().trimmed()
                                       : item.toMap().value(QStringLiteral("keyword")).toString().trimmed();
                if (kw.isEmpty()) {
                    continue;
                }
                const QString lower = kw.toLower();
                if (seen->contains(lower)) {
                    continue;
                }
                seen->insert(lower);
                freshBox->append(kw);
                added = true;
            }
            if (added) {
                m_onlineHotKeywords = *freshBox;
                emit onlineHotKeywordsChanged();
            }
        },
        []() {}, pluginFilterId);
    (void)started;
}

void PluginManager::clearOnlineTracks() {
    ++m_onlineTracksGen;
    ++m_onlineResolveGen;
    if (!m_onlineTracksSearching && !m_onlineTrackResolving && m_onlineTrackResults.isEmpty() &&
        m_onlineArtistResults.isEmpty() && m_onlineAlbumResults.isEmpty() &&
        m_onlinePlaylistResults.isEmpty() && m_onlineTracksError.isEmpty() &&
        m_onlineSearchKeyword.isEmpty()) {
        return;
    }
    m_onlineTracksSearching = false;
    m_onlineTrackResolving = false;
    m_onlineTrackResults.clear();
    m_onlineArtistResults.clear();
    m_onlineAlbumResults.clear();
    m_onlinePlaylistResults.clear();
    m_onlineTracksError.clear();
    m_onlineSearchKeyword.clear();
    m_onlineSearchOffset = 0;
    m_onlineSearchCanLoadMore = false;
    emit onlineTracksChanged();
}

void PluginManager::clearOnlineTracksError() {
    if (m_onlineTracksError.isEmpty()) {
        return;
    }
    m_onlineTracksError.clear();
    emit onlineTracksChanged();
}

void PluginManager::searchOnlineTracks(const QString& keyword, const QString& pluginFilterId) {
    searchOnline(keyword, QStringLiteral("track"), pluginFilterId, false);
}

void PluginManager::searchOnline(const QString& keyword, const QString& type, const QString& pluginFilterId,
                                 bool loadMore) {
    const QString trimmed = keyword.trimmed();
    if (trimmed.isEmpty()) {
        clearOnlineTracks();
        return;
    }
    const QString normType = (type == QLatin1String("artist") || type == QLatin1String("album") ||
                              type == QLatin1String("playlist"))
                                 ? type
                                 : QStringLiteral("track");
    const QString filterId = pluginFilterId.trimmed();
    const bool appendMode = loadMore && trimmed == m_onlineSearchKeyword && normType == m_onlineSearchType &&
                            filterId == m_onlineSearchFilterId;

    if (!appendMode) {
        recordOnlineSearchHistory(trimmed);
        clearOnlineSearchSuggestions();
    }

    ++m_onlineTracksGen;
    const std::uint64_t gen = m_onlineTracksGen;
    m_onlineSearchType = normType;
    m_onlineSearchKeyword = trimmed;
    m_onlineSearchFilterId = filterId;
    m_onlineTracksError.clear();

    constexpr int kPageLimit = 20;
    if (appendMode) {
        m_onlineSearchOffset += kPageLimit;
    } else {
        m_onlineSearchOffset = 0;
        m_onlineSearchCanLoadMore = false;
        m_onlineTrackResults.clear();
        m_onlineArtistResults.clear();
        m_onlineAlbumResults.clear();
        m_onlinePlaylistResults.clear();
    }
    const int offset = m_onlineSearchOffset;

    auto dedupKeys = std::make_shared<QSet<QString>>();
    const auto seedExisting = [&](const QVariantList& existing, const QString& fallbackField) {
        for (const QVariant& item : existing) {
            const QVariantMap m = item.toMap();
            const QString pid = m.value(QStringLiteral("pluginId")).toString();
            const QString id = m.value(QStringLiteral("id")).toString();
            const QString key =
                pid + QLatin1Char(':') + (id.isEmpty() ? m.value(fallbackField).toString().toLower() : id);
            dedupKeys->insert(key);
        }
    };
    if (appendMode) {
        if (normType == QLatin1String("track")) {
            seedExisting(m_onlineTrackResults, QStringLiteral("title"));
        } else if (normType == QLatin1String("artist")) {
            seedExisting(m_onlineArtistResults, QStringLiteral("name"));
        } else if (normType == QLatin1String("album")) {
            seedExisting(m_onlineAlbumResults, QStringLiteral("name"));
        } else if (normType == QLatin1String("playlist")) {
            seedExisting(m_onlinePlaylistResults, QStringLiteral("name"));
        }
    }

    auto gotNewItems = std::make_shared<int>(0);
    const QVariantMap query{
        {QStringLiteral("keyword"), trimmed},
        {QStringLiteral("limit"), kPageLimit},
        {QStringLiteral("offset"), offset},
        {QStringLiteral("page"), (offset / kPageLimit) + 1},
    };

    const QString hookName = (normType == QLatin1String("artist"))     ? QStringLiteral("searchArtists")
                             : (normType == QLatin1String("album"))    ? QStringLiteral("searchAlbums")
                             : (normType == QLatin1String("playlist")) ? QStringLiteral("searchPlaylists")
                                                                       : QStringLiteral("searchTracks");

    int started = runPluginHookAsync(
        hookName, query,
        [this, gen, normType, dedupKeys, gotNewItems](const QString& pluginId, const QString& pluginName,
                                                      const QVariant& result) {
            if (gen != m_onlineTracksGen || result.typeId() != QMetaType::QVariantList) {
                return;
            }
            const QVariantList arr = result.toList();
            bool added = false;
            for (const QVariant& item : arr) {
                QVariantMap m = item.toMap();
                const QString primaryField =
                    (normType == QLatin1String("track")) ? QStringLiteral("title") : QStringLiteral("name");
                if (m.value(primaryField).toString().trimmed().isEmpty()) {
                    continue;
                }
                const QString itemId = m.value(QStringLiteral("id")).toString().trimmed();
                const QString dkey =
                    pluginId + QLatin1Char(':') +
                    (itemId.isEmpty() ? m.value(primaryField).toString().trimmed().toLower() : itemId);
                if (dedupKeys->contains(dkey)) {
                    continue;
                }
                dedupKeys->insert(dkey);
                const QString customSrc = m.value(QStringLiteral("source")).toString().trimmed();
                m.insert(QStringLiteral("pluginId"), pluginId);
                m.insert(QStringLiteral("source"), customSrc.isEmpty() ? pluginName : customSrc);
                if (normType == QLatin1String("track")) {
                    const QString localMatch =
                        findLocalLibraryTrackPathFast(m.value(QStringLiteral("title")).toString(),
                                                      m.value(QStringLiteral("artist")).toString(),
                                                      m.value(QStringLiteral("duration"), 0.0).toDouble());
                    if (!localMatch.isEmpty()) {
                        m.insert(QStringLiteral("localPath"), localMatch);
                    }
                    m_onlineTrackResults.append(m);
                } else if (normType == QLatin1String("artist")) {
                    m_onlineArtistResults.append(m);
                } else if (normType == QLatin1String("album")) {
                    m_onlineAlbumResults.append(m);
                } else {
                    m_onlinePlaylistResults.append(m);
                }
                (*gotNewItems) += 1;
                added = true;
            }
            if (added) {
                m_onlineSearchCanLoadMore = (*gotNewItems >= 6);
                emit onlineTracksChanged();
            }
        },
        [this, gen, normType, appendMode, gotNewItems]() {
            if (gen != m_onlineTracksGen) {
                return;
            }
            m_onlineTracksSearching = false;
            m_onlineSearchCanLoadMore = (*gotNewItems >= 6);
            const bool empty = (normType == QLatin1String("track"))    ? m_onlineTrackResults.isEmpty()
                               : (normType == QLatin1String("artist")) ? m_onlineArtistResults.isEmpty()
                               : (normType == QLatin1String("album"))  ? m_onlineAlbumResults.isEmpty()
                                                                       : m_onlinePlaylistResults.isEmpty();
            if (empty && !appendMode) {
                if (normType == QLatin1String("artist")) {
                    m_onlineTracksError = tr("No matching artists found.");
                } else if (normType == QLatin1String("album")) {
                    m_onlineTracksError = tr("No matching albums found.");
                } else if (normType == QLatin1String("playlist")) {
                    m_onlineTracksError = tr("No matching playlists found.");
                } else {
                    m_onlineTracksError = tr("No playable online tracks matched this query.");
                }
            }
            emit onlineTracksChanged();
        },
        filterId);

    // Graceful fallback: if searching for Artists/Albums and no enabled plugin implements that hook,
    // synthesize unique artist/album cards from `searchTracks` so every plugin stays usable.
    if (started == 0 && normType == QLatin1String("artist") && !appendMode) {
        started = runPluginHookAsync(
            QStringLiteral("searchTracks"), query,
            [this, gen, dedupKeys](const QString& pluginId, const QString& pluginName,
                                   const QVariant& result) {
                if (gen != m_onlineTracksGen || result.typeId() != QMetaType::QVariantList) {
                    return;
                }
                bool added = false;
                for (const QVariant& item : result.toList()) {
                    const QVariantMap tm = item.toMap();
                    const QString rawArtist = tm.value(QStringLiteral("artist")).toString().trimmed();
                    if (rawArtist.isEmpty()) {
                        continue;
                    }
                    const QString firstArtist = rawArtist.section(QLatin1Char('/'), 0, 0).trimmed();
                    if (firstArtist.isEmpty()) {
                        continue;
                    }
                    const QString dkey = pluginId + QLatin1Char(':') + firstArtist.toLower();
                    if (dedupKeys->contains(dkey)) {
                        continue;
                    }
                    dedupKeys->insert(dkey);
                    const QString customSrc = tm.value(QStringLiteral("source")).toString().trimmed();
                    m_onlineArtistResults.append(QVariantMap{
                        {QStringLiteral("id"), tm.value(QStringLiteral("artistId")).toString()},
                        {QStringLiteral("name"), firstArtist},
                        {QStringLiteral("avatarUrl"), tm.value(QStringLiteral("coverUrl")).toString()},
                        {QStringLiteral("pluginId"), pluginId},
                        {QStringLiteral("source"), customSrc.isEmpty() ? pluginName : customSrc},
                    });
                    added = true;
                }
                if (added) {
                    emit onlineTracksChanged();
                }
            },
            [this, gen]() {
                if (gen != m_onlineTracksGen) {
                    return;
                }
                m_onlineTracksSearching = false;
                if (m_onlineArtistResults.isEmpty()) {
                    m_onlineTracksError = tr("No matching artists found.");
                }
                emit onlineTracksChanged();
            },
            filterId);
    }

    if (started == 0) {
        m_onlineTracksSearching = false;
        m_onlineSearchCanLoadMore = false;
        m_onlineTracksError =
            (normType == QLatin1String("track"))
                ? tr("No online music search plugin is enabled. Install and enable a searchTracks plugin in "
                     "Settings → Plugins.")
                : tr("No enabled online plugin supports this search category yet.");
        emit onlineTracksChanged();
        return;
    }

    m_onlineTracksSearching = true;
    emit onlineTracksChanged();
}

void PluginManager::openOnlineArtist(const QVariantMap& artist) {
    if (artist.isEmpty()) {
        return;
    }
    const QString pluginId = artist.value(QStringLiteral("pluginId")).toString().trimmed();
    const QString artistName = artist.value(QStringLiteral("name")).toString().trimmed();
    if (artistName.isEmpty() && artist.value(QStringLiteral("id")).toString().trimmed().isEmpty()) {
        return;
    }

    const LoadedRuntime* targetRt = nullptr;
    for (const LoadedRuntime& rt : m_runtimes) {
        if (!pluginId.isEmpty() && rt.id == pluginId && !rt.scriptSource.isEmpty()) {
            targetRt = &rt;
            break;
        }
    }
    if (targetRt == nullptr) {
        for (const LoadedRuntime& rt : m_runtimes) {
            if ((rt.hasArtistDetailFn || rt.hasTracksFn) && !rt.scriptSource.isEmpty()) {
                targetRt = &rt;
                break;
            }
        }
    }
    if (targetRt == nullptr) {
        m_onlineArtistOpen = true;
        m_onlineArtistLoading = false;
        m_activeOnlineArtist = artist;
        m_activeOnlineArtistTracks.clear();
        m_activeOnlineArtistAlbums.clear();
        m_onlineArtistError = tr("No enabled online plugin can load this artist page.");
        emit onlineArtistChanged();
        return;
    }

    ++m_onlineArtistGen;
    const std::uint64_t gen = m_onlineArtistGen;
    m_onlineArtistOpen = true;
    m_onlineArtistLoading = true;
    m_activeOnlineArtist = artist;
    if (m_activeOnlineArtist.value(QStringLiteral("pluginId")).toString().trimmed().isEmpty()) {
        m_activeOnlineArtist.insert(QStringLiteral("pluginId"), targetRt->id);
    }
    if (m_activeOnlineArtist.value(QStringLiteral("source")).toString().trimmed().isEmpty()) {
        m_activeOnlineArtist.insert(QStringLiteral("source"), targetRt->name);
    }
    m_activeOnlineArtistTracks.clear();
    m_activeOnlineArtistAlbums.clear();
    m_onlineArtistError.clear();
    m_onlineArtistSongsOrder = QStringLiteral("hot");
    m_onlineArtistSongsOffset = 0;
    m_onlineArtistSongsCanLoadMore = false;
    m_onlineArtistSongsLoadingMore = false;
    ++m_onlineArtistSongsGen;
    m_onlineArtistAlbumsOffset = 0;
    m_onlineArtistAlbumsCanLoadMore = false;
    m_onlineArtistAlbumsLoadingMore = false;
    ++m_onlineArtistAlbumsGen;
    m_onlineArtistSearchKeyword.clear();
    m_onlineArtistSearchLoading = false;
    m_onlineArtistSearchResults.clear();
    ++m_onlineArtistSearchGen;
    emit onlineArtistChanged();

    const QString id = targetRt->id;
    const QString name = targetRt->name;
    const QString scriptPath = targetRt->scriptPath;
    const QString scriptSource = targetRt->scriptSource;
    const QSet<QString> perms = targetRt->permissions;
    const QString storagePath = targetRt->storagePath;
    const QString effProxy = m_settings ? m_settings->networkProxyUrl() : QString();
    const QVariantMap reqArtist = m_activeOnlineArtist;
    const QPointer<PluginManager> self(this);

    QThreadPool::globalInstance()->start([self, gen, id, name, scriptPath, scriptSource, perms, storagePath,
                                          effProxy, reqArtist] {
        QVariantMap profile = reqArtist;
        QVariantList tracks;
        QVariantList albums;
        bool songsMore = false;
        bool albumsMore = false;
        QString err;
        {
            QJSEngine engine;
            auto* bridge = new PluginHostBridge(id, perms, storagePath, nullptr, nullptr, nullptr, &engine,
                                                effProxy, 12000);
            engine.globalObject().setProperty(QStringLiteral("opus"), engine.newQObject(bridge));
            const QJSValue evalRes = engine.evaluate(scriptSource, scriptPath);
            if (evalRes.isError()) {
                err = evalRes.toString();
            } else {
                QVariantMap lookupArg = reqArtist;
                const QString reqArtistId = lookupArg.value(QStringLiteral("id")).toString().trimmed();
                const QString reqArtistName = lookupArg.value(QStringLiteral("name")).toString().trimmed();
                // If caller clicked an artist name without an explicit artistId, resolve it via searchArtists
                // first.
                if (reqArtistId.isEmpty() && !reqArtistName.isEmpty()) {
                    QJSValue searchFn = engine.globalObject().property(QStringLiteral("searchArtists"));
                    if (searchFn.isCallable()) {
                        const QJSValue sRes = searchFn.call({engine.toScriptValue(QVariantMap{
                            {QStringLiteral("keyword"), reqArtistName}, {QStringLiteral("limit"), 5}})});
                        if (!sRes.isError() && sRes.isArray()) {
                            const QVariantList hits = sRes.toVariant().toList();
                            QVariantMap best;
                            for (const QVariant& hv : hits) {
                                const QVariantMap hm = hv.toMap();
                                if (hm.value(QStringLiteral("name"))
                                        .toString()
                                        .trimmed()
                                        .compare(reqArtistName, Qt::CaseInsensitive) == 0) {
                                    best = hm;
                                    break;
                                }
                                if (best.isEmpty()) {
                                    best = hm;
                                }
                            }
                            if (!best.isEmpty()) {
                                for (auto it = best.cbegin(); it != best.cend(); ++it) {
                                    if (!it.value().toString().trimmed().isEmpty() ||
                                        it.value().toInt() > 0) {
                                        lookupArg.insert(it.key(), it.value());
                                        profile.insert(it.key(), it.value());
                                    }
                                }
                            }
                        }
                    }
                }

                QJSValue detailFn = engine.globalObject().property(QStringLiteral("getArtistDetail"));
                if (detailFn.isCallable()) {
                    const QJSValue dRes = detailFn.call({engine.toScriptValue(lookupArg)});
                    if (dRes.isError()) {
                        err = dRes.toString();
                    } else if (dRes.isObject()) {
                        const QVariantMap obj = dRes.toVariant().toMap();
                        err = obj.value(QStringLiteral("error")).toString().trimmed();
                        const QVariantMap retArtist = obj.value(QStringLiteral("artist")).toMap();
                        for (auto it = retArtist.cbegin(); it != retArtist.cend(); ++it) {
                            const QVariant& v = it.value();
                            if (!v.isValid()) {
                                continue;
                            }
                            if (v.typeId() == QMetaType::QVariantList) {
                                if (!v.toList().isEmpty()) {
                                    profile.insert(it.key(), v);
                                }
                            } else if (v.typeId() == QMetaType::QVariantMap) {
                                if (!v.toMap().isEmpty()) {
                                    profile.insert(it.key(), v);
                                }
                            } else if (!v.toString().trimmed().isEmpty() || v.toInt() > 0) {
                                profile.insert(it.key(), v);
                            }
                        }
                        if (obj.contains(QStringLiteral("songsMore"))) {
                            songsMore = obj.value(QStringLiteral("songsMore")).toBool();
                        }
                        if (obj.contains(QStringLiteral("albumsMore"))) {
                            albumsMore = obj.value(QStringLiteral("albumsMore")).toBool();
                        }
                        for (const QVariant& tv : obj.value(QStringLiteral("tracks")).toList()) {
                            QVariantMap tm = tv.toMap();
                            if (tm.value(QStringLiteral("title")).toString().trimmed().isEmpty()) {
                                continue;
                            }
                            tm.insert(QStringLiteral("pluginId"), id);
                            if (tm.value(QStringLiteral("source")).toString().trimmed().isEmpty()) {
                                tm.insert(QStringLiteral("source"), name);
                            }
                            tracks.append(tm);
                        }
                        for (const QVariant& av : obj.value(QStringLiteral("albums")).toList()) {
                            QVariantMap am = av.toMap();
                            if (am.value(QStringLiteral("name")).toString().trimmed().isEmpty()) {
                                continue;
                            }
                            am.insert(QStringLiteral("pluginId"), id);
                            if (am.value(QStringLiteral("source")).toString().trimmed().isEmpty()) {
                                am.insert(QStringLiteral("source"), name);
                            }
                            albums.append(am);
                        }
                    }
                }

                // Fallback if plugin has no getArtistDetail or returned 0 tracks: query searchTracks by
                // artist name.
                if (tracks.isEmpty() && !reqArtistName.isEmpty()) {
                    QJSValue tracksFn = engine.globalObject().property(QStringLiteral("searchTracks"));
                    if (tracksFn.isCallable()) {
                        const QJSValue tRes = tracksFn.call(
                            {engine.toScriptValue(QVariantMap{{QStringLiteral("keyword"), reqArtistName},
                                                              {QStringLiteral("limit"), 30},
                                                              {QStringLiteral("offset"), 0}})});
                        if (!tRes.isError() && tRes.isArray()) {
                            for (const QVariant& tv : tRes.toVariant().toList()) {
                                QVariantMap tm = tv.toMap();
                                if (tm.value(QStringLiteral("title")).toString().trimmed().isEmpty()) {
                                    continue;
                                }
                                tm.insert(QStringLiteral("pluginId"), id);
                                if (tm.value(QStringLiteral("source")).toString().trimmed().isEmpty()) {
                                    tm.insert(QStringLiteral("source"), name);
                                }
                                tracks.append(tm);
                            }
                            if (!tracks.isEmpty()) {
                                err.clear();
                            }
                        }
                    }
                }
            }
        }
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self.data(),
            [self, gen, profile = std::move(profile), tracks = std::move(tracks), albums = std::move(albums),
             songsMore, albumsMore, err = std::move(err)]() mutable {
                if (!self || gen != self->m_onlineArtistGen) {
                    return;
                }
                self->m_onlineArtistLoading = false;
                self->m_activeOnlineArtist = std::move(profile);
                self->m_activeOnlineArtistTracks.clear();
                self->m_activeOnlineArtistTracks.reserve(tracks.size());
                for (const QVariant& tv : tracks) {
                    QVariantMap tm = tv.toMap();
                    const QString localMatch = self->findLocalLibraryTrackPathFast(
                        tm.value(QStringLiteral("title")).toString(),
                        tm.value(QStringLiteral("artist")).toString(),
                        tm.value(QStringLiteral("duration"), 0.0).toDouble());
                    if (!localMatch.isEmpty()) {
                        tm.insert(QStringLiteral("localPath"), localMatch);
                    }
                    self->m_activeOnlineArtistTracks.append(tm);
                }
                self->m_activeOnlineArtistAlbums = std::move(albums);
                self->m_onlineArtistSongsOffset = static_cast<int>(self->m_activeOnlineArtistTracks.size());
                const int totalSongs = self->m_activeOnlineArtist.value(QStringLiteral("songCount")).toInt();
                self->m_onlineArtistSongsCanLoadMore =
                    songsMore ||
                    (totalSongs > self->m_onlineArtistSongsOffset && self->m_onlineArtistSongsOffset > 0);
                self->m_onlineArtistAlbumsOffset = static_cast<int>(self->m_activeOnlineArtistAlbums.size());
                const int totalAlbums =
                    self->m_activeOnlineArtist.value(QStringLiteral("albumCount")).toInt();
                self->m_onlineArtistAlbumsCanLoadMore =
                    albumsMore ||
                    (totalAlbums > self->m_onlineArtistAlbumsOffset && self->m_onlineArtistAlbumsOffset > 0);
                self->m_onlineArtistError =
                    (!err.isEmpty() && self->m_activeOnlineArtistTracks.isEmpty()) ? err : QString();
                emit self->onlineArtistChanged();
            },
            Qt::QueuedConnection);
    });
}

void PluginManager::openOnlineArtistByName(const QString& artistName, const QString& pluginId) {
    const QString clean = artistName.section(QLatin1Char('/'), 0, 0).trimmed();
    if (clean.isEmpty()) {
        return;
    }
    QVariantMap m{{QStringLiteral("name"), clean}};
    if (!pluginId.trimmed().isEmpty()) {
        m.insert(QStringLiteral("pluginId"), pluginId.trimmed());
    }
    openOnlineArtist(m);
}

void PluginManager::closeOnlineArtist() {
    ++m_onlineArtistGen;
    ++m_onlineArtistSongsGen;
    ++m_onlineArtistAlbumsGen;
    ++m_onlineArtistSearchGen;
    if (!m_onlineArtistOpen && !m_onlineArtistLoading) {
        return;
    }
    m_onlineArtistOpen = false;
    m_onlineArtistLoading = false;
    m_onlineArtistSongsLoadingMore = false;
    m_onlineArtistSongsCanLoadMore = false;
    m_onlineArtistAlbumsLoadingMore = false;
    m_onlineArtistAlbumsCanLoadMore = false;
    m_onlineArtistSearchLoading = false;
    m_onlineArtistSearchKeyword.clear();
    m_onlineArtistSearchResults.clear();
    m_activeOnlineArtist.clear();
    m_activeOnlineArtistTracks.clear();
    m_activeOnlineArtistAlbums.clear();
    m_onlineArtistError.clear();
    emit onlineArtistChanged();
}

void PluginManager::setOnlineArtistSongsOrder(const QString& order) {
    const QString norm =
        (order.trimmed().toLower() == QLatin1String("time")) ? QStringLiteral("time") : QStringLiteral("hot");
    if (!m_onlineArtistOpen || m_onlineArtistLoading || m_activeOnlineArtist.isEmpty() ||
        norm == m_onlineArtistSongsOrder) {
        return;
    }
    m_onlineArtistSongsOrder = norm;
    m_onlineArtistSongsOffset = 0;
    fetchOnlineArtistSongsPage(/*append=*/false);
}

void PluginManager::loadMoreOnlineArtistSongs() {
    if (!m_onlineArtistOpen || m_onlineArtistLoading || m_onlineArtistSongsLoadingMore ||
        !m_onlineArtistSongsCanLoadMore) {
        return;
    }
    fetchOnlineArtistSongsPage(/*append=*/true);
}

void PluginManager::fetchOnlineArtistSongsPage(bool append) {
    const QString pluginId = m_activeOnlineArtist.value(QStringLiteral("pluginId")).toString().trimmed();
    const QString artistId = m_activeOnlineArtist.value(QStringLiteral("id")).toString().trimmed();
    const QString artistName = m_activeOnlineArtist.value(QStringLiteral("name")).toString().trimmed();
    if (pluginId.isEmpty() || artistId.isEmpty()) {
        return;
    }
    const LoadedRuntime* targetRt = nullptr;
    for (const LoadedRuntime& rt : m_runtimes) {
        if (rt.id == pluginId && !rt.scriptSource.isEmpty()) {
            targetRt = &rt;
            break;
        }
    }
    if (targetRt == nullptr) {
        return;
    }

    ++m_onlineArtistSongsGen;
    const std::uint64_t gen = m_onlineArtistSongsGen;
    const std::uint64_t artistGen = m_onlineArtistGen;
    m_onlineArtistSongsLoadingMore = true;
    if (!append) {
        m_activeOnlineArtistTracks.clear();
        m_onlineArtistSongsOffset = 0;
    }
    emit onlineArtistChanged();

    const int reqOffset = append ? m_onlineArtistSongsOffset : 0;
    constexpr int kPageSize = 50;
    const QString reqOrder = m_onlineArtistSongsOrder;
    const QString id = targetRt->id;
    const QString name = targetRt->name;
    const QString scriptPath = targetRt->scriptPath;
    const QString scriptSource = targetRt->scriptSource;
    const QSet<QString> perms = targetRt->permissions;
    const QString storagePath = targetRt->storagePath;
    const QString effProxy = m_settings ? m_settings->networkProxyUrl() : QString();
    const QPointer<PluginManager> self(this);

    QThreadPool::globalInstance()->start([self, gen, artistGen, append, id, name, scriptPath, scriptSource,
                                          perms, storagePath, effProxy, artistId, artistName, reqOrder,
                                          reqOffset] {
        QVariantList pageTracks;
        bool hasMore = false;
        int totalCount = 0;
        {
            QJSEngine engine;
            auto* bridge = new PluginHostBridge(id, perms, storagePath, nullptr, nullptr, nullptr, &engine,
                                                effProxy, 12000);
            engine.globalObject().setProperty(QStringLiteral("opus"), engine.newQObject(bridge));
            const QJSValue evalRes = engine.evaluate(scriptSource, scriptPath);
            if (!evalRes.isError()) {
                QJSValue fn = engine.globalObject().property(QStringLiteral("getArtistSongs"));
                if (fn.isCallable()) {
                    const QJSValue res =
                        fn.call({engine.toScriptValue(QVariantMap{{QStringLiteral("id"), artistId},
                                                                  {QStringLiteral("name"), artistName},
                                                                  {QStringLiteral("order"), reqOrder},
                                                                  {QStringLiteral("offset"), reqOffset},
                                                                  {QStringLiteral("limit"), kPageSize}})});
                    if (!res.isError() && res.isObject()) {
                        const QVariantMap obj = res.toVariant().toMap();
                        totalCount = obj.value(QStringLiteral("total")).toInt();
                        hasMore = obj.value(QStringLiteral("more")).toBool();
                        for (const QVariant& tv : obj.value(QStringLiteral("tracks")).toList()) {
                            QVariantMap tm = tv.toMap();
                            if (tm.value(QStringLiteral("title")).toString().trimmed().isEmpty()) {
                                continue;
                            }
                            tm.insert(QStringLiteral("pluginId"), id);
                            if (tm.value(QStringLiteral("source")).toString().trimmed().isEmpty()) {
                                tm.insert(QStringLiteral("source"), name);
                            }
                            pageTracks.append(tm);
                        }
                    }
                }
            }
        }
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self.data(),
            [self, gen, artistGen, append, reqOffset, pageTracks = std::move(pageTracks), hasMore,
             totalCount]() mutable {
                if (!self || gen != self->m_onlineArtistSongsGen || artistGen != self->m_onlineArtistGen) {
                    return;
                }
                self->m_onlineArtistSongsLoadingMore = false;
                QSet<QString> seen;
                if (append) {
                    for (const QVariant& existing : self->m_activeOnlineArtistTracks) {
                        const QVariantMap em = existing.toMap();
                        const QString tid = em.value(QStringLiteral("id")).toString().trimmed();
                        seen.insert(!tid.isEmpty()
                                        ? tid
                                        : (em.value(QStringLiteral("title")).toString().toLower() +
                                           QLatin1Char('|') +
                                           em.value(QStringLiteral("album")).toString().toLower()));
                    }
                } else {
                    self->m_activeOnlineArtistTracks.clear();
                }
                int added = 0;
                for (const QVariant& tv : pageTracks) {
                    QVariantMap tm = tv.toMap();
                    const QString tid = tm.value(QStringLiteral("id")).toString().trimmed();
                    const QString dedupKey =
                        !tid.isEmpty()
                            ? tid
                            : (tm.value(QStringLiteral("title")).toString().toLower() + QLatin1Char('|') +
                               tm.value(QStringLiteral("album")).toString().toLower());
                    if (seen.contains(dedupKey)) {
                        continue;
                    }
                    seen.insert(dedupKey);
                    const QString localMatch = self->findLocalLibraryTrackPathFast(
                        tm.value(QStringLiteral("title")).toString(),
                        tm.value(QStringLiteral("artist")).toString(),
                        tm.value(QStringLiteral("duration"), 0.0).toDouble());
                    if (!localMatch.isEmpty()) {
                        tm.insert(QStringLiteral("localPath"), localMatch);
                    }
                    self->m_activeOnlineArtistTracks.append(tm);
                    ++added;
                }
                if (totalCount > 0 &&
                    totalCount > self->m_activeOnlineArtist.value(QStringLiteral("songCount")).toInt()) {
                    self->m_activeOnlineArtist.insert(QStringLiteral("songCount"), totalCount);
                }
                self->m_onlineArtistSongsOffset = reqOffset + static_cast<int>(pageTracks.size());
                const int knownTotal = std::max(
                    totalCount, self->m_activeOnlineArtist.value(QStringLiteral("songCount")).toInt());
                self->m_onlineArtistSongsCanLoadMore =
                    added > 0 &&
                    (hasMore || (knownTotal > 0 && self->m_onlineArtistSongsOffset < knownTotal));
                if (!append && pageTracks.isEmpty()) {
                    self->m_onlineArtistError = tr("Unable to load artist songs right now.");
                } else if (!append) {
                    self->m_onlineArtistError.clear();
                }
                emit self->onlineArtistChanged();
            },
            Qt::QueuedConnection);
    });
}

void PluginManager::loadMoreOnlineArtistAlbums() {
    if (!m_onlineArtistOpen || m_onlineArtistLoading || m_onlineArtistAlbumsLoadingMore ||
        !m_onlineArtistAlbumsCanLoadMore) {
        return;
    }
    fetchOnlineArtistAlbumsPage();
}

void PluginManager::fetchOnlineArtistAlbumsPage() {
    const QString pluginId = m_activeOnlineArtist.value(QStringLiteral("pluginId")).toString().trimmed();
    const QString artistId = m_activeOnlineArtist.value(QStringLiteral("id")).toString().trimmed();
    const QString artistName = m_activeOnlineArtist.value(QStringLiteral("name")).toString().trimmed();
    if (pluginId.isEmpty() || artistId.isEmpty()) {
        return;
    }
    const LoadedRuntime* targetRt = nullptr;
    for (const LoadedRuntime& rt : m_runtimes) {
        if (rt.id == pluginId && !rt.scriptSource.isEmpty()) {
            targetRt = &rt;
            break;
        }
    }
    if (targetRt == nullptr) {
        return;
    }

    ++m_onlineArtistAlbumsGen;
    const std::uint64_t gen = m_onlineArtistAlbumsGen;
    const std::uint64_t artistGen = m_onlineArtistGen;
    m_onlineArtistAlbumsLoadingMore = true;
    emit onlineArtistChanged();

    const int reqOffset = m_onlineArtistAlbumsOffset;
    constexpr int kPageSize = 30;
    const QString id = targetRt->id;
    const QString name = targetRt->name;
    const QString scriptPath = targetRt->scriptPath;
    const QString scriptSource = targetRt->scriptSource;
    const QSet<QString> perms = targetRt->permissions;
    const QString storagePath = targetRt->storagePath;
    const QString effProxy = m_settings ? m_settings->networkProxyUrl() : QString();
    const QPointer<PluginManager> self(this);

    QThreadPool::globalInstance()->start([self, gen, artistGen, id, name, scriptPath, scriptSource, perms,
                                          storagePath, effProxy, artistId, artistName, reqOffset] {
        QVariantList pageAlbums;
        bool hasMore = false;
        int totalCount = 0;
        {
            QJSEngine engine;
            auto* bridge = new PluginHostBridge(id, perms, storagePath, nullptr, nullptr, nullptr, &engine,
                                                effProxy, 12000);
            engine.globalObject().setProperty(QStringLiteral("opus"), engine.newQObject(bridge));
            const QJSValue evalRes = engine.evaluate(scriptSource, scriptPath);
            if (!evalRes.isError()) {
                QJSValue fn = engine.globalObject().property(QStringLiteral("getArtistAlbums"));
                if (fn.isCallable()) {
                    const QJSValue res =
                        fn.call({engine.toScriptValue(QVariantMap{{QStringLiteral("id"), artistId},
                                                                  {QStringLiteral("name"), artistName},
                                                                  {QStringLiteral("offset"), reqOffset},
                                                                  {QStringLiteral("limit"), kPageSize}})});
                    if (!res.isError() && res.isObject()) {
                        const QVariantMap obj = res.toVariant().toMap();
                        totalCount = obj.value(QStringLiteral("total")).toInt();
                        hasMore = obj.value(QStringLiteral("more")).toBool();
                        for (const QVariant& av : obj.value(QStringLiteral("albums")).toList()) {
                            QVariantMap am = av.toMap();
                            if (am.value(QStringLiteral("name")).toString().trimmed().isEmpty()) {
                                continue;
                            }
                            am.insert(QStringLiteral("pluginId"), id);
                            if (am.value(QStringLiteral("source")).toString().trimmed().isEmpty()) {
                                am.insert(QStringLiteral("source"), name);
                            }
                            pageAlbums.append(am);
                        }
                    }
                }
            }
        }
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self.data(),
            [self, gen, artistGen, reqOffset, pageAlbums = std::move(pageAlbums), hasMore,
             totalCount]() mutable {
                if (!self || gen != self->m_onlineArtistAlbumsGen || artistGen != self->m_onlineArtistGen) {
                    return;
                }
                self->m_onlineArtistAlbumsLoadingMore = false;
                QSet<QString> seen;
                for (const QVariant& existing : self->m_activeOnlineArtistAlbums) {
                    const QVariantMap em = existing.toMap();
                    const QString aid = em.value(QStringLiteral("id")).toString().trimmed();
                    seen.insert(!aid.isEmpty() ? aid : em.value(QStringLiteral("name")).toString().toLower());
                }
                int added = 0;
                for (const QVariant& av : pageAlbums) {
                    const QVariantMap am = av.toMap();
                    const QString aid = am.value(QStringLiteral("id")).toString().trimmed();
                    const QString key =
                        !aid.isEmpty() ? aid : am.value(QStringLiteral("name")).toString().toLower();
                    if (seen.contains(key)) {
                        continue;
                    }
                    seen.insert(key);
                    self->m_activeOnlineArtistAlbums.append(am);
                    ++added;
                }
                self->m_onlineArtistAlbumsOffset = reqOffset + static_cast<int>(pageAlbums.size());
                const int knownTotal = std::max(
                    totalCount, self->m_activeOnlineArtist.value(QStringLiteral("albumCount")).toInt());
                self->m_onlineArtistAlbumsCanLoadMore =
                    added > 0 &&
                    (hasMore || (knownTotal > 0 && self->m_onlineArtistAlbumsOffset < knownTotal));
                emit self->onlineArtistChanged();
            },
            Qt::QueuedConnection);
    });
}

void PluginManager::searchOnlineArtistSongs(const QString& keyword) {
    const QString kw = keyword.trimmed();
    if (!m_onlineArtistOpen || m_activeOnlineArtist.isEmpty()) {
        return;
    }
    if (kw.isEmpty()) {
        clearOnlineArtistSearch();
        return;
    }
    m_onlineArtistSearchKeyword = kw;
    ++m_onlineArtistSearchGen;
    const std::uint64_t gen = m_onlineArtistSearchGen;
    const std::uint64_t artistGen = m_onlineArtistGen;

    // Step 1: instant local match across already-loaded artist tracks so UI responds in 0 ms.
    const QString lowKw = kw.toCaseFolded();
    QVariantList initialMatches;
    QSet<QString> seen;
    for (const QVariant& tv : m_activeOnlineArtistTracks) {
        const QVariantMap tm = tv.toMap();
        const QString title = tm.value(QStringLiteral("title")).toString();
        const QString album = tm.value(QStringLiteral("album")).toString();
        if (title.toCaseFolded().contains(lowKw) || album.toCaseFolded().contains(lowKw)) {
            const QString tid = tm.value(QStringLiteral("id")).toString().trimmed();
            seen.insert(!tid.isEmpty() ? tid : (title.toLower() + QLatin1Char('|') + album.toLower()));
            initialMatches.append(tm);
        }
    }
    m_onlineArtistSearchResults = initialMatches;

    const QString pluginId = m_activeOnlineArtist.value(QStringLiteral("pluginId")).toString().trimmed();
    const QString artistId = m_activeOnlineArtist.value(QStringLiteral("id")).toString().trimmed();
    const QString artistName = m_activeOnlineArtist.value(QStringLiteral("name")).toString().trimmed();
    const LoadedRuntime* targetRt = nullptr;
    for (const LoadedRuntime& rt : m_runtimes) {
        if (rt.id == pluginId && !rt.scriptSource.isEmpty()) {
            targetRt = &rt;
            break;
        }
    }
    if (targetRt == nullptr || artistName.isEmpty()) {
        m_onlineArtistSearchLoading = false;
        emit onlineArtistChanged();
        return;
    }

    // Step 2: remote artist-scoped search so songs beyond the loaded pages are also found.
    m_onlineArtistSearchLoading = true;
    emit onlineArtistChanged();

    const QString id = targetRt->id;
    const QString name = targetRt->name;
    const QString scriptPath = targetRt->scriptPath;
    const QString scriptSource = targetRt->scriptSource;
    const QSet<QString> perms = targetRt->permissions;
    const QString storagePath = targetRt->storagePath;
    const QString effProxy = m_settings ? m_settings->networkProxyUrl() : QString();
    const QPointer<PluginManager> self(this);

    QThreadPool::globalInstance()->start([self, gen, artistGen, id, name, scriptPath, scriptSource, perms,
                                          storagePath, effProxy, artistId, artistName, kw, seen] {
        QVariantList remoteMatches;
        const QString normArtist = artistName.trimmed().toCaseFolded();
        const QString normKw = kw.trimmed().toCaseFolded();
        {
            QJSEngine engine;
            auto* bridge = new PluginHostBridge(id, perms, storagePath, nullptr, nullptr, nullptr, &engine,
                                                effProxy, 10000);
            engine.globalObject().setProperty(QStringLiteral("opus"), engine.newQObject(bridge));
            const QJSValue evalRes = engine.evaluate(scriptSource, scriptPath);
            if (!evalRes.isError()) {
                QJSValue fn = engine.globalObject().property(QStringLiteral("searchTracks"));
                if (fn.isCallable()) {
                    const QString combinedQuery = artistName + QLatin1Char(' ') + kw;
                    const QJSValue res =
                        fn.call({engine.toScriptValue(QVariantMap{{QStringLiteral("keyword"), combinedQuery},
                                                                  {QStringLiteral("limit"), 40},
                                                                  {QStringLiteral("offset"), 0},
                                                                  {QStringLiteral("page"), 1}})});
                    if (!res.isError() && res.isArray()) {
                        for (const QVariant& tv : res.toVariant().toList()) {
                            QVariantMap tm = tv.toMap();
                            const QString tTitle = tm.value(QStringLiteral("title")).toString().trimmed();
                            const QString tArtist = tm.value(QStringLiteral("artist")).toString().trimmed();
                            const QString tAlbum = tm.value(QStringLiteral("album")).toString().trimmed();
                            const QString tArtistId =
                                tm.value(QStringLiteral("artistId")).toString().trimmed();
                            if (tTitle.isEmpty()) {
                                continue;
                            }
                            const bool artistMatch =
                                (!artistId.isEmpty() && !tArtistId.isEmpty() && tArtistId == artistId) ||
                                tArtist.toCaseFolded().contains(normArtist);
                            const bool kwMatch = tTitle.toCaseFolded().contains(normKw) ||
                                                 tAlbum.toCaseFolded().contains(normKw);
                            if (!artistMatch || !kwMatch) {
                                continue;
                            }
                            tm.insert(QStringLiteral("pluginId"), id);
                            if (tm.value(QStringLiteral("source")).toString().trimmed().isEmpty()) {
                                tm.insert(QStringLiteral("source"), name);
                            }
                            remoteMatches.append(tm);
                        }
                    }
                }
            }
        }
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self.data(),
            [self, gen, artistGen, seen, remoteMatches = std::move(remoteMatches)]() mutable {
                if (!self || gen != self->m_onlineArtistSearchGen || artistGen != self->m_onlineArtistGen) {
                    return;
                }
                self->m_onlineArtistSearchLoading = false;
                QSet<QString> mergedSeen = seen;
                for (const QVariant& tv : remoteMatches) {
                    QVariantMap tm = tv.toMap();
                    const QString tid = tm.value(QStringLiteral("id")).toString().trimmed();
                    const QString key =
                        !tid.isEmpty()
                            ? tid
                            : (tm.value(QStringLiteral("title")).toString().toLower() + QLatin1Char('|') +
                               tm.value(QStringLiteral("album")).toString().toLower());
                    if (mergedSeen.contains(key)) {
                        continue;
                    }
                    mergedSeen.insert(key);
                    const QString localMatch = self->findLocalLibraryTrackPathFast(
                        tm.value(QStringLiteral("title")).toString(),
                        tm.value(QStringLiteral("artist")).toString(),
                        tm.value(QStringLiteral("duration"), 0.0).toDouble());
                    if (!localMatch.isEmpty()) {
                        tm.insert(QStringLiteral("localPath"), localMatch);
                    }
                    self->m_onlineArtistSearchResults.append(tm);
                }
                emit self->onlineArtistChanged();
            },
            Qt::QueuedConnection);
    });
}

void PluginManager::clearOnlineArtistSearch() {
    ++m_onlineArtistSearchGen;
    if (m_onlineArtistSearchKeyword.isEmpty() && !m_onlineArtistSearchLoading &&
        m_onlineArtistSearchResults.isEmpty()) {
        return;
    }
    m_onlineArtistSearchKeyword.clear();
    m_onlineArtistSearchLoading = false;
    m_onlineArtistSearchResults.clear();
    emit onlineArtistChanged();
}

void PluginManager::openOnlineAlbum(const QVariantMap& album) {
    if (album.isEmpty()) {
        return;
    }
    const QString pluginId = album.value(QStringLiteral("pluginId")).toString().trimmed();
    const LoadedRuntime* targetRt = nullptr;
    for (const LoadedRuntime& rt : m_runtimes) {
        if (!pluginId.isEmpty() && rt.id == pluginId && rt.hasAlbumTracksFn && !rt.scriptSource.isEmpty()) {
            targetRt = &rt;
            break;
        }
    }
    if (targetRt == nullptr) {
        for (const LoadedRuntime& rt : m_runtimes) {
            if (rt.hasAlbumTracksFn && !rt.scriptSource.isEmpty()) {
                targetRt = &rt;
                break;
            }
        }
    }
    if (targetRt == nullptr) {
        m_onlineAlbumOpen = true;
        m_onlineAlbumLoading = false;
        m_activeOnlineAlbum = album;
        m_activeOnlineAlbumTracks.clear();
        m_onlineAlbumError = tr("This plugin cannot load album tracklists.");
        emit onlineAlbumChanged();
        return;
    }

    ++m_onlineAlbumGen;
    const std::uint64_t gen = m_onlineAlbumGen;
    m_onlineAlbumOpen = true;
    m_onlineAlbumLoading = true;
    m_activeOnlineAlbum = album;
    if (m_activeOnlineAlbum.value(QStringLiteral("pluginId")).toString().trimmed().isEmpty()) {
        m_activeOnlineAlbum.insert(QStringLiteral("pluginId"), targetRt->id);
    }
    if (m_activeOnlineAlbum.value(QStringLiteral("source")).toString().trimmed().isEmpty()) {
        m_activeOnlineAlbum.insert(QStringLiteral("source"), targetRt->name);
    }
    m_activeOnlineAlbumTracks.clear();
    m_onlineAlbumError.clear();
    emit onlineAlbumChanged();

    const QString id = targetRt->id;
    const QString name = targetRt->name;
    const QString scriptPath = targetRt->scriptPath;
    const QString scriptSource = targetRt->scriptSource;
    const QSet<QString> perms = targetRt->permissions;
    const QString storagePath = targetRt->storagePath;
    const QString effProxy = m_settings ? m_settings->networkProxyUrl() : QString();
    const QVariantMap reqAlbum = m_activeOnlineAlbum;
    const QPointer<PluginManager> self(this);

    QThreadPool::globalInstance()->start(
        [self, gen, id, name, scriptPath, scriptSource, perms, storagePath, effProxy, reqAlbum] {
            QVariantMap albumInfo = reqAlbum;
            QVariantList tracks;
            QString err;
            {
                QJSEngine engine;
                auto* bridge = new PluginHostBridge(id, perms, storagePath, nullptr, nullptr, nullptr,
                                                    &engine, effProxy, 12000);
                engine.globalObject().setProperty(QStringLiteral("opus"), engine.newQObject(bridge));
                const QJSValue evalRes = engine.evaluate(scriptSource, scriptPath);
                if (evalRes.isError()) {
                    err = evalRes.toString();
                } else {
                    QJSValue fn = engine.globalObject().property(QStringLiteral("getAlbumTracks"));
                    if (fn.isCallable()) {
                        const QJSValue res = fn.call({engine.toScriptValue(reqAlbum)});
                        if (res.isError()) {
                            err = res.toString();
                        } else {
                            QVariantList rawTracks;
                            if (res.isArray()) {
                                rawTracks = res.toVariant().toList();
                            } else if (res.isObject()) {
                                const QVariantMap obj = res.toVariant().toMap();
                                err = obj.value(QStringLiteral("error")).toString().trimmed();
                                const QVariantMap retAlbum = obj.value(QStringLiteral("album")).toMap();
                                for (auto it = retAlbum.cbegin(); it != retAlbum.cend(); ++it) {
                                    if (it.value().isValid() && !it.value().toString().trimmed().isEmpty()) {
                                        albumInfo.insert(it.key(), it.value());
                                    } else if (it.value().toInt() > 0) {
                                        albumInfo.insert(it.key(), it.value());
                                    }
                                }
                                rawTracks = obj.value(QStringLiteral("tracks")).toList();
                            }
                            for (const QVariant& tv : rawTracks) {
                                QVariantMap tm = tv.toMap();
                                if (tm.value(QStringLiteral("title")).toString().trimmed().isEmpty()) {
                                    continue;
                                }
                                tm.insert(QStringLiteral("pluginId"), id);
                                if (tm.value(QStringLiteral("source")).toString().trimmed().isEmpty()) {
                                    tm.insert(QStringLiteral("source"), name);
                                }
                                tracks.append(tm);
                            }
                        }
                    }
                }
            }
            if (!self) {
                return;
            }
            QMetaObject::invokeMethod(
                self.data(),
                [self, gen, albumInfo = std::move(albumInfo), tracks = std::move(tracks),
                 err = std::move(err)]() mutable {
                    if (!self || gen != self->m_onlineAlbumGen) {
                        return;
                    }
                    self->m_onlineAlbumLoading = false;
                    self->m_activeOnlineAlbum = std::move(albumInfo);
                    self->m_activeOnlineAlbumTracks.clear();
                    self->m_activeOnlineAlbumTracks.reserve(tracks.size());
                    for (const QVariant& tv : tracks) {
                        QVariantMap tm = tv.toMap();
                        const QString localMatch = self->findLocalLibraryTrackPathFast(
                            tm.value(QStringLiteral("title")).toString(),
                            tm.value(QStringLiteral("artist")).toString(),
                            tm.value(QStringLiteral("duration"), 0.0).toDouble());
                        if (!localMatch.isEmpty()) {
                            tm.insert(QStringLiteral("localPath"), localMatch);
                        }
                        self->m_activeOnlineAlbumTracks.append(tm);
                    }
                    self->m_onlineAlbumError =
                        (!err.isEmpty() && self->m_activeOnlineAlbumTracks.isEmpty()) ? err : QString();
                    emit self->onlineAlbumChanged();
                },
                Qt::QueuedConnection);
        });
}

void PluginManager::closeOnlineAlbum() {
    ++m_onlineAlbumGen;
    if (!m_onlineAlbumOpen && !m_onlineAlbumLoading) {
        return;
    }
    m_onlineAlbumOpen = false;
    m_onlineAlbumLoading = false;
    m_activeOnlineAlbum.clear();
    m_activeOnlineAlbumTracks.clear();
    m_onlineAlbumError.clear();
    emit onlineAlbumChanged();
}

void PluginManager::playOnlineTrackResult(const QVariantMap& track, PlaybackController* playback,
                                          LyricsModel* lyrics, const QString& proxyUrl) {
    playOnlineTrackInternal(track, playback, lyrics, proxyUrl, /*startPosition=*/0.0, /*recordHistory=*/true);
}

void PluginManager::playOnlineTrackInternal(const QVariantMap& track, PlaybackController* playback,
                                            LyricsModel* lyrics, const QString& proxyUrl,
                                            double startPosition, bool recordHistory) {
    if (playback == nullptr || track.isEmpty()) {
        return;
    }
    const QString title = track.value(QStringLiteral("title")).toString().trimmed();
    const QString artist = track.value(QStringLiteral("artist")).toString().trimmed();
    const QString album = track.value(QStringLiteral("album")).toString().trimmed();
    const QString coverUrl = track.value(QStringLiteral("coverUrl")).toString().trimmed();
    const double durationSec = track.value(QStringLiteral("duration"), 0.0).toDouble();
    const QString directUrl = track.value(QStringLiteral("streamUrl")).toString().trimmed();
    const QString pluginId = track.value(QStringLiteral("pluginId")).toString().trimmed();

    const double directBpm = track.value(QStringLiteral("bpm"), 0.0).toDouble();
    const QString trackId = track.value(QStringLiteral("id")).toString().trimmed();
    const QString sourcePlatform = track.value(QStringLiteral("source")).toString().trimmed();

    auto upgradeCoverForHero = [](QString cov) -> QString {
        cov = cov.trimmed();
        if (cov.isEmpty()) {
            return cov;
        }
        if (cov.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) &&
            (cov.contains(QLatin1String("126.net"), Qt::CaseInsensitive) ||
             cov.contains(QLatin1String("gtimg.cn"), Qt::CaseInsensitive) ||
             cov.contains(QLatin1String("kugou.com"), Qt::CaseInsensitive))) {
            cov = QStringLiteral("https://") + cov.mid(7);
        }
        if (cov.contains(QLatin1String("126.net"), Qt::CaseInsensitive)) {
            QUrl u(cov);
            if (u.isValid()) {
                QUrlQuery q(u);
                q.removeAllQueryItems(QStringLiteral("param"));
                q.addQueryItem(QStringLiteral("param"), QStringLiteral("1200y1200"));
                u.setQuery(q);
                return u.toString();
            }
        } else if (cov.contains(QLatin1String("gtimg.cn"), Qt::CaseInsensitive)) {
            static const QRegularExpression kQqSize(QStringLiteral(R"(T002R\d+x\d+M000)"));
            cov.replace(kQqSize, QStringLiteral("T002R800x800M000"));
        } else if (cov.contains(QLatin1String("{size}"))) {
            cov.replace(QStringLiteral("{size}"), QStringLiteral("480"));
        } else if (cov.contains(QLatin1String("googleusercontent.com"), Qt::CaseInsensitive) ||
                   cov.contains(QLatin1String("ggpht.com"), Qt::CaseInsensitive)) {
            static const QRegularExpression kYtSize(QStringLiteral(R"(=w\d+-h\d+[^&]*)"));
            cov.replace(kYtSize, QStringLiteral("=w800-h800-l90-rj"));
        }
        return cov;
    };
    const QString hdCoverUrl = upgradeCoverForHero(coverUrl);

    // Priority 1 (Local-first): if the user already has this song in their local Opus library
    // (e.g. pre-downloaded via NetEase/QQ desktop client or Opus Downloads), play the local lossless
    // file immediately with 0 ms network latency while keeping the cloud queue & cloud actions live.
    // Priority 2 (Stream cache): if we previously streamed & cached this exact cloud track on SSD,
    // play it directly from the local stream cache with 0 ms network wait + instant waveform/seek.
    QString localPath = track.value(QStringLiteral("localPath")).toString().trimmed();
    if (localPath.isEmpty() || !QFileInfo::exists(localPath)) {
        localPath = findLocalLibraryTrackPath(title, artist, durationSec);
    }
    bool fromStreamCache = false;
    if (localPath.isEmpty() && !pluginId.isEmpty() && !trackId.isEmpty()) {
        const QString cachedStream = findCachedStreamPath(pluginId, trackId);
        if (!cachedStream.isEmpty()) {
            localPath = cachedStream;
            fromStreamCache = true;
        }
    }
    if (!localPath.isEmpty() && QFileInfo::exists(localPath)) {
        ++m_onlineResolveGen;
        if (m_onlineResolveCancel) {
            m_onlineResolveCancel->store(true, std::memory_order_release);
        }
        m_playingCloudQueueLocalPath = localPath;
        m_activeOnlineTrack = track;
        emit activeOnlineTrackChanged();
        if (recordHistory && m_userLibrary != nullptr) {
            (void)m_userLibrary->recordOnlinePlay(m_activeOnlineTrack);
        }
        m_onlineTrackResolving = false;
        m_onlineTracksError.clear();
        m_retriedCurrentStream = false;
        emit onlineTracksChanged();
        playback->setOnlineQueueActive(!m_onlineQueue.isEmpty());
        playback->playLocalTrackInCloudQueue(m_library.data(), localPath, title, artist, hdCoverUrl,
                                             durationSec, album, sourcePlatform, fromStreamCache,
                                             startPosition, /*startPaused=*/false);
        saveOnlineSession();
        return;
    }

    auto startStream =
        [this, track, pluginId, trackId, sourcePlatform, upgradeCoverForHero, startPosition, recordHistory](
            PlaybackController* pb, LyricsModel* lm, const QString& url, const QString& t, const QString& a,
            const QString& alb, const QString& cov, double dur, const QString& proxy, const QString& lrcText,
            double bpmHint, const QVariantMap& streamHeaders, const QString& formatHint, bool isTrial) {
            m_playingCloudQueueLocalPath.clear();
            const QString heroCov = upgradeCoverForHero(cov);
            QVariantMap activeCopy = track;
            if (!heroCov.isEmpty()) {
                activeCopy.insert(QStringLiteral("coverUrl"), heroCov);
            }
            if (!streamHeaders.isEmpty()) {
                activeCopy.insert(QStringLiteral("streamHeaders"), streamHeaders);
            }
            if (!formatHint.isEmpty()) {
                activeCopy.insert(QStringLiteral("format"), formatHint);
            }
            activeCopy.insert(QStringLiteral("isTrial"), isTrial);
            m_activeOnlineTrack = activeCopy;
            emit activeOnlineTrackChanged();
            if (recordHistory && m_userLibrary != nullptr) {
                (void)m_userLibrary->recordOnlinePlay(m_activeOnlineTrack);
            }
            pb->setOnlineQueueActive(!m_onlineQueue.isEmpty());
            pb->setCanonicalOnlineTrackKey(UserLibrary::makeOnlineTrackKey(m_activeOnlineTrack));
            const QString platformLabel =
                isTrial
                    ? (sourcePlatform.isEmpty() ? tr("Preview")
                                                : (sourcePlatform + QStringLiteral(" · ") + tr("Preview")))
                    : sourcePlatform;
            pb->playOnlineTrack(url, t, a, heroCov, dur, proxy, bpmHint, alb, streamHeaders, platformLabel,
                                /*isLiveHint=*/false, /*isPluginManaged=*/true, startPosition);
            saveOnlineSession();
            if (!pluginId.isEmpty() && !trackId.isEmpty()) {
                cacheOnlineStreamInBackground(pluginId, trackId, url, lrcText, proxy, streamHeaders,
                                              formatHint, dur, isTrial);
            }
            LyricsModel* effLm = lm != nullptr ? lm : m_lyricsModel.data();
            if (effLm != nullptr && !lrcText.trimmed().isEmpty()) {
                const QPointer<LyricsModel> lmPtr(effLm);
                const QString expectedUrl = url;
                QMetaObject::invokeMethod(
                    effLm,
                    [lmPtr, lrcText, expectedUrl]() {
                        if (lmPtr && lmPtr->trackPath() == expectedUrl) {
                            lmPtr->loadLrcText(lrcText);
                        }
                    },
                    Qt::QueuedConnection);
            }
        };

    // Find matching plugin runtime if resolveTrackStream is available.
    const LoadedRuntime* resolverRt = nullptr;
    for (const LoadedRuntime& rt : m_runtimes) {
        if (rt.id == pluginId && rt.hasResolveStreamFn && !rt.scriptSource.isEmpty()) {
            resolverRt = &rt;
            break;
        }
    }

    if (resolverRt == nullptr) {
        if (directUrl.isEmpty()) {
            handleOnlineTrackFailure(tr("This track has no playable stream URL."), /*allowRetry=*/false);
            return;
        }
        const bool isPreviewBadge =
            track.value(QStringLiteral("isTrial")).toBool() ||
            track.value(QStringLiteral("isPreview")).toBool() ||
            track.value(QStringLiteral("badge")).toString().contains(QStringLiteral("试听"));
        m_onlineTracksError.clear();
        m_onlineAutoSkipStreak = 0;
        m_retriedCurrentStream = false;
        emit onlineTracksChanged();
        startStream(playback, lyrics, directUrl, title, artist, album, hdCoverUrl, durationSec, proxyUrl, {},
                    directBpm, track.value(QStringLiteral("streamHeaders")).toMap(),
                    track.value(QStringLiteral("format")).toString(), isPreviewBadge);
        return;
    }

    ++m_onlineResolveGen;
    const std::uint64_t gen = m_onlineResolveGen;
    if (m_onlineResolveCancel) {
        m_onlineResolveCancel->store(true, std::memory_order_release);
    }
    auto cancelFlag = std::make_shared<std::atomic_bool>(false);
    m_onlineResolveCancel = cancelFlag;
    m_activeOnlineTrack = track;
    emit activeOnlineTrackChanged();
    m_onlineTrackResolving = true;
    m_onlineTracksError.clear();
    emit onlineTracksChanged();

    const QString id = resolverRt->id;
    const QString scriptPath = resolverRt->scriptPath;
    const QString scriptSource = resolverRt->scriptSource;
    const QSet<QString> perms = resolverRt->permissions;
    const QString storagePath = resolverRt->storagePath;
    const QString effProxy = !proxyUrl.trimmed().isEmpty()
                                 ? proxyUrl.trimmed()
                                 : (m_settings ? m_settings->networkProxyUrl() : QString());
    const QPointer<PluginManager> self(this);
    const QPointer<PlaybackController> pbPtr(playback);
    const QPointer<LyricsModel> lmPtr(lyrics);

    m_resolvePool.start([self, gen, cancelFlag, id, scriptPath, scriptSource, perms, storagePath, effProxy,
                         track, title, artist, album, coverUrl, durationSec, directUrl, directBpm, pbPtr,
                         lmPtr, startStream] {
        if (cancelFlag->load(std::memory_order_acquire)) {
            return;
        }
        QString resolvedUrl;
        QString resolvedCover = coverUrl;
        QString resolvedLyrics;
        QString resolvedFormat;
        QVariantMap resolvedHeaders;
        bool resolvedTrial = false;
        double resolvedBpm = directBpm;
        QString err;
        {
            QJSEngine engine;
            auto* bridge = new PluginHostBridge(id, perms, storagePath, nullptr, nullptr, nullptr, &engine,
                                                effProxy, kWorkerHttpTimeoutMs, cancelFlag);
            engine.globalObject().setProperty(QStringLiteral("opus"), engine.newQObject(bridge));
            const QJSValue evalRes = engine.evaluate(scriptSource, scriptPath);
            if (!evalRes.isError() && !cancelFlag->load(std::memory_order_acquire)) {
                QJSValue fn = engine.globalObject().property(QStringLiteral("resolveTrackStream"));
                if (fn.isCallable()) {
                    const QJSValue res = fn.call({engine.toScriptValue(track)});
                    if (res.isError()) {
                        err = res.toString();
                    } else if (res.isObject()) {
                        const QVariantMap m = res.toVariant().toMap();
                        const QString u = m.value(QStringLiteral("url")).toString().trimmed();
                        if (!u.isEmpty()) {
                            resolvedUrl = u;
                        }
                        const QString c = m.value(QStringLiteral("coverUrl")).toString().trimmed();
                        if (!c.isEmpty()) {
                            resolvedCover = c;
                        }
                        resolvedLyrics = m.value(QStringLiteral("lyrics")).toString().trimmed();
                        resolvedFormat = m.value(QStringLiteral("format")).toString().trimmed().toLower();
                        resolvedHeaders = m.value(QStringLiteral("headers")).toMap();
                        if (resolvedHeaders.isEmpty()) {
                            resolvedHeaders = m.value(QStringLiteral("streamHeaders")).toMap();
                        }
                        resolvedTrial = m.value(QStringLiteral("isTrial")).toBool() ||
                                        m.value(QStringLiteral("isPreview")).toBool();
                        const double b = m.value(QStringLiteral("bpm"), 0.0).toDouble();
                        if (std::isfinite(b) && b >= 40.0 && b <= 300.0) {
                            resolvedBpm = b;
                        }
                        err = m.value(QStringLiteral("error")).toString().trimmed();
                    }
                }
            }
        }
        if (!self || cancelFlag->load(std::memory_order_acquire)) {
            return;
        }
        QMetaObject::invokeMethod(
            self.data(),
            [self, gen, resolvedUrl, resolvedCover, resolvedLyrics, resolvedBpm, resolvedHeaders,
             resolvedFormat, resolvedTrial, err, title, artist, album, durationSec, effProxy, pbPtr, lmPtr,
             startStream]() {
                if (!self || gen != self->m_onlineResolveGen) {
                    return;
                }
                self->m_onlineTrackResolving = false;
                if (!resolvedUrl.isEmpty() && pbPtr) {
                    self->m_onlineTracksError.clear();
                    startStream(pbPtr.data(), lmPtr.data(), resolvedUrl, title, artist, album, resolvedCover,
                                durationSec, effProxy, resolvedLyrics, resolvedBpm, resolvedHeaders,
                                resolvedFormat, resolvedTrial);
                    emit self->onlineTracksChanged();
                } else {
                    const QString reason =
                        !err.isEmpty() ? err : tr("Unable to resolve a playable stream for this track.");
                    self->handleOnlineTrackFailure(reason, /*allowRetry=*/false);
                }
            },
            Qt::QueuedConnection);
    });
}

void PluginManager::handleOnlineTrackFailure(const QString& reason, bool allowRetry) {
    if (m_playback) {
        m_playback->resetDeferredOnlineResolving();
    }
    const QString title = m_activeOnlineTrack.value(QStringLiteral("title")).toString().trimmed();
    if (allowRetry && !m_retriedCurrentStream && !m_activeOnlineTrack.isEmpty() && m_playback) {
        // Retry once with a fresh stream resolve (handles expired signed CDN URLs / transient 403).
        m_retriedCurrentStream = true;
        QVariantMap retryTrack = m_activeOnlineTrack;
        retryTrack.remove(QStringLiteral("localPath"));
        playOnlineTrackResult(retryTrack, m_playback.data(),
                              m_onlineQueueLyrics ? m_onlineQueueLyrics.data() : m_lyricsModel.data(),
                              m_onlineQueueProxy);
        return;
    }
    m_retriedCurrentStream = false;
    const bool hasQueueNext = m_onlineOrder && m_onlineOrder->count() > 1 && m_onlineQueueIndex >= 0;
    if (hasQueueNext && ++m_onlineAutoSkipStreak <= kMaxOnlineAutoSkipStreak) {
        m_onlineTracksError = title.isEmpty() ? tr("Skipped unplayable track: %1").arg(reason)
                                              : tr("Skipped “%1”: %2").arg(title, reason);
        emit onlineTracksChanged();
        advanceOnlineQueue(+1, /*fromAutoEnd=*/true);
        return;
    }
    m_onlineTracksError = (hasQueueNext && m_onlineAutoSkipStreak > kMaxOnlineAutoSkipStreak)
                              ? tr("Stopped after %1 consecutive unplayable tracks. Last error: %2")
                                    .arg(kMaxOnlineAutoSkipStreak)
                                    .arg(reason)
                              : reason;
    emit onlineTracksChanged();
}

void PluginManager::playOnlineTrackList(const QVariantList& tracks, int startIndex,
                                        PlaybackController* playback, LyricsModel* lyrics,
                                        const QString& proxyUrl) {
    if (playback == nullptr || tracks.isEmpty()) {
        return;
    }
    const int idx = std::clamp(startIndex, 0, static_cast<int>(tracks.size()) - 1);
    m_onlineQueue = tracks;
    m_onlineQueueIndex = idx;
    m_onlineHistory.clear();
    m_onlineOrder->reset(static_cast<int>(m_onlineQueue.size()));
    const int rep = playback->repeatMode();
    m_onlineOrder->setRepeat(rep == 1   ? audio::RepeatMode::All
                             : rep == 2 ? audio::RepeatMode::One
                                        : audio::RepeatMode::Off);
    if (playback->shuffle()) {
        const std::uint64_t seed = QRandomGenerator::global()->generate64();
        m_onlineOrder->setShuffle(true, idx, seed ? seed : 1ULL);
    }
    m_onlineQueueLyrics = lyrics;
    m_onlineQueueProxy = proxyUrl;
    m_onlineAutoSkipStreak = 0;
    m_retriedCurrentStream = false;
    playback->setOnlineQueueActive(true);
    emit onlineQueueChanged();
    playOnlineTrackResult(tracks.at(idx).toMap(), playback, lyrics, proxyUrl);
}

QVariantList PluginManager::onlineUpNext() const {
    QVariantList out;
    if (m_onlineQueue.isEmpty() || m_onlineQueueIndex < 0) {
        return out;
    }
    const std::vector<int> upcoming = m_onlineOrder->upcoming(m_onlineQueueIndex, 80);
    out.reserve(static_cast<qsizetype>(upcoming.size()));
    for (const int idx : upcoming) {
        if (idx < 0 || idx >= m_onlineQueue.size()) {
            continue;
        }
        const QVariantMap t = m_onlineQueue.at(idx).toMap();
        out.append(QVariantMap{
            {QStringLiteral("entry"), idx},
            {QStringLiteral("title"), t.value(QStringLiteral("title")).toString()},
            {QStringLiteral("titleFont"), QString()},
            {QStringLiteral("artist"), t.value(QStringLiteral("artist")).toString()},
            {QStringLiteral("artistFont"), QString()},
            {QStringLiteral("artwork"), QUrl(t.value(QStringLiteral("coverUrl")).toString())},
            {QStringLiteral("duration"), t.value(QStringLiteral("duration"), 0.0).toDouble()},
            {QStringLiteral("source"), t.value(QStringLiteral("source")).toString()},
        });
    }
    return out;
}

double PluginManager::onlineUpNextDurationSeconds() const {
    double total = 0.0;
    if (m_onlineQueue.isEmpty() || m_onlineQueueIndex < 0) {
        return total;
    }
    const std::vector<int> upcoming = m_onlineOrder->upcoming(m_onlineQueueIndex, 80);
    for (const int idx : upcoming) {
        if (idx >= 0 && idx < m_onlineQueue.size()) {
            total += std::max(
                0.0, m_onlineQueue.at(idx).toMap().value(QStringLiteral("duration"), 0.0).toDouble());
        }
    }
    return total;
}

void PluginManager::playOnlineQueueIndex(int index) {
    if (!m_playback || index < 0 || index >= m_onlineQueue.size()) {
        return;
    }
    if (m_onlineQueueIndex >= 0 && m_onlineQueueIndex != index) {
        m_onlineHistory.push_back(m_onlineQueueIndex);
        if (m_onlineHistory.size() > 128) {
            m_onlineHistory.erase(m_onlineHistory.begin());
        }
    }
    m_onlineQueueIndex = index;
    m_onlineAutoSkipStreak = 0;
    m_retriedCurrentStream = false;
    m_playback->setOnlineQueueActive(true);
    emit onlineQueueChanged();
    playOnlineTrackResult(m_onlineQueue.at(index).toMap(), m_playback.data(), m_onlineQueueLyrics.data(),
                          m_onlineQueueProxy);
}

void PluginManager::removeOnlineQueueIndex(int index) {
    if (index < 0 || index >= m_onlineQueue.size() || index == m_onlineQueueIndex || !m_onlineOrder) {
        return;
    }
    if (!m_onlineOrder->remove(index)) {
        return;
    }
    m_onlineHistory.erase(std::remove(m_onlineHistory.begin(), m_onlineHistory.end(), index),
                          m_onlineHistory.end());
    emit onlineQueueChanged();
}

void PluginManager::moveOnlineQueueEntry(int index, int delta) {
    if (delta == 0 || index < 0 || index >= m_onlineQueue.size() || index == m_onlineQueueIndex ||
        !m_onlineOrder) {
        return;
    }
    if (!m_onlineOrder->move(index, delta, m_onlineQueueIndex)) {
        return;
    }
    emit onlineQueueChanged();
}

void PluginManager::shuffleOnlineUpNext() {
    if (!m_onlineOrder || m_onlineQueueIndex < 0) {
        return;
    }
    const std::uint64_t seed = QRandomGenerator::global()->generate64();
    if (m_onlineOrder->shuffleAfter(m_onlineQueueIndex, seed ? seed : 1ULL)) {
        emit onlineQueueChanged();
    }
}

void PluginManager::reverseOnlineUpNext() {
    if (!m_onlineOrder || m_onlineQueueIndex < 0) {
        return;
    }
    if (m_onlineOrder->reverseAfter(m_onlineQueueIndex)) {
        emit onlineQueueChanged();
    }
}

void PluginManager::clearOnlineQueue() {
    if (m_onlineQueue.isEmpty()) {
        return;
    }
    if (m_onlineQueueIndex >= 0 && m_onlineQueueIndex < m_onlineQueue.size() && m_onlineOrder) {
        m_onlineOrder->trimAfter(m_onlineQueueIndex);
        emit onlineQueueChanged();
        return;
    }
    m_onlineQueue.clear();
    m_onlineQueueIndex = -1;
    m_onlineHistory.clear();
    m_onlineOrder->reset(0);
    if (m_playback) {
        m_playback->setOnlineQueueActive(false);
    }
    emit onlineQueueChanged();
}

void PluginManager::enqueueOnlineTrack(const QVariantMap& track) {
    if (track.isEmpty()) {
        return;
    }
    LyricsModel* lm = m_onlineQueueLyrics ? m_onlineQueueLyrics.data() : m_lyricsModel.data();
    const QString effProxy = !m_onlineQueueProxy.trimmed().isEmpty()
                                 ? m_onlineQueueProxy.trimmed()
                                 : (m_settings ? m_settings->networkProxyUrl() : QString());
    if (m_onlineQueue.isEmpty() || m_onlineQueueIndex < 0 || !m_onlineOrder) {
        if (m_playback) {
            playOnlineTrackList(QVariantList{track}, 0, m_playback.data(), lm, effProxy);
        }
        return;
    }
    m_onlineQueue.append(track);
    (void)m_onlineOrder->append();
    m_cloudActionOk = true;
    m_cloudActionMessage = tr("Added “%1” to queue").arg(track.value(QStringLiteral("title")).toString());
    emit onlineQueueChanged();
    emit cloudActionChanged();
}

void PluginManager::playNextOnlineTrack(const QVariantMap& track) {
    if (track.isEmpty()) {
        return;
    }
    LyricsModel* lm = m_onlineQueueLyrics ? m_onlineQueueLyrics.data() : m_lyricsModel.data();
    const QString effProxy = !m_onlineQueueProxy.trimmed().isEmpty()
                                 ? m_onlineQueueProxy.trimmed()
                                 : (m_settings ? m_settings->networkProxyUrl() : QString());
    if (m_onlineQueue.isEmpty() || m_onlineQueueIndex < 0 || !m_onlineOrder) {
        if (m_playback) {
            playOnlineTrackList(QVariantList{track}, 0, m_playback.data(), lm, effProxy);
        }
        return;
    }
    m_onlineQueue.append(track);
    (void)m_onlineOrder->insertAfter(m_onlineQueueIndex);
    m_cloudActionOk = true;
    m_cloudActionMessage = tr("Playing “%1” next").arg(track.value(QStringLiteral("title")).toString());
    emit onlineQueueChanged();
    emit cloudActionChanged();
}

void PluginManager::advanceOnlineQueue(int delta, bool fromAutoEnd) {
    if (!m_playback || m_onlineQueue.isEmpty() || m_onlineQueueIndex < 0) {
        return;
    }
    const int n = static_cast<int>(m_onlineQueue.size());
    if (n <= 0) {
        return;
    }
    syncOnlineOrderModes();

    std::optional<int> target;
    if (delta < 0) {
        if (!m_onlineHistory.empty()) {
            const int prevIdx = m_onlineHistory.back();
            m_onlineHistory.pop_back();
            if (prevIdx >= 0 && prevIdx < n) {
                target = prevIdx;
            }
        }
        if (!target) {
            target = m_onlineOrder->previous(m_onlineQueueIndex);
        }
    } else {
        target =
            fromAutoEnd ? m_onlineOrder->after(m_onlineQueueIndex) : m_onlineOrder->next(m_onlineQueueIndex);
        if (!target && !fromAutoEnd && n > 0) {
            target = 0; // Explicit Next wraps around cleanly
        }
        if (target && *target != m_onlineQueueIndex) {
            m_onlineHistory.push_back(m_onlineQueueIndex);
            if (m_onlineHistory.size() > 128) {
                m_onlineHistory.erase(m_onlineHistory.begin());
            }
        }
    }
    if (!target) {
        return; // Natural end of online queue with repeat off
    }
    m_onlineQueueIndex = *target;
    m_retriedCurrentStream = false;
    m_playback->setOnlineQueueActive(true);
    emit onlineQueueChanged();
    playOnlineTrackResult(m_onlineQueue.at(m_onlineQueueIndex).toMap(), m_playback.data(),
                          m_onlineQueueLyrics.data(), m_onlineQueueProxy);
}

namespace {

QString downloadsDirPath() {
    QString base = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
    if (base.isEmpty()) {
        base = QDir::homePath() + QStringLiteral("/Music");
    }
    return QDir(base).filePath(QStringLiteral("Opus Downloads"));
}

QString sanitizeDownloadName(QString raw) {
    raw = raw.trimmed();
    static const QString kBad = QStringLiteral("<>:\"/\\|?*");
    for (QChar& ch : raw) {
        if (ch.unicode() < 32 || kBad.contains(ch)) {
            ch = QLatin1Char('_');
        }
    }
    while (raw.endsWith(QLatin1Char('.')) || raw.endsWith(QLatin1Char(' '))) {
        raw.chop(1);
    }
    raw = raw.trimmed();
    if (raw.size() > 140) {
        raw = raw.left(140).trimmed();
    }
    return raw.isEmpty() ? QStringLiteral("Opus Track") : raw;
}

QString inferAudioExtension(const QString& formatHint, const QString& urlStr, const QString& contentType) {
    auto cleanExt = [](QString e) -> QString {
        e = e.trimmed().toLower();
        if (e.startsWith(QLatin1Char('.'))) {
            e.remove(0, 1);
        }
        if (e == QLatin1String("mpeg")) {
            return QStringLiteral("mp3");
        }
        if (e == QLatin1String("mp4")) {
            return QStringLiteral("m4a");
        }
        static const QStringList kAllowed = {
            QStringLiteral("flac"), QStringLiteral("mp3"),  QStringLiteral("m4a"), QStringLiteral("aac"),
            QStringLiteral("ogg"),  QStringLiteral("opus"), QStringLiteral("wav"), QStringLiteral("ape"),
            QStringLiteral("wv"),   QStringLiteral("webm"), QStringLiteral("m4s"),
        };
        return kAllowed.contains(e) ? e : QString();
    };
    if (const QString e = cleanExt(formatHint); !e.isEmpty()) {
        return e;
    }
    const QUrl u(urlStr);
    if (const QString e = cleanExt(QFileInfo(u.path()).suffix()); !e.isEmpty()) {
        return e;
    }
    const QString ct = contentType.toLower();
    if (ct.contains(QLatin1String("flac"))) {
        return QStringLiteral("flac");
    }
    if (ct.contains(QLatin1String("mpeg")) || ct.contains(QLatin1String("mp3"))) {
        return QStringLiteral("mp3");
    }
    if (ct.contains(QLatin1String("mp4")) || ct.contains(QLatin1String("aac"))) {
        return QStringLiteral("m4a");
    }
    if (ct.contains(QLatin1String("webm"))) {
        return QStringLiteral("webm");
    }
    if (ct.contains(QLatin1String("ogg")) || ct.contains(QLatin1String("opus"))) {
        return QStringLiteral("ogg");
    }
    if (ct.contains(QLatin1String("wav"))) {
        return QStringLiteral("wav");
    }
    return QStringLiteral("mp3");
}

QString uniqueFilePath(const QDir& dir, const QString& stem, const QString& ext) {
    QString candidate = dir.filePath(stem + QLatin1Char('.') + ext);
    if (!QFileInfo::exists(candidate)) {
        return candidate;
    }
    for (int i = 2; i < 1000; ++i) {
        candidate = dir.filePath(QStringLiteral("%1 (%2).%3").arg(stem).arg(i).arg(ext));
        if (!QFileInfo::exists(candidate)) {
            return candidate;
        }
    }
    return dir.filePath(stem + QLatin1Char('_') + QString::number(QDateTime::currentMSecsSinceEpoch()) +
                        QLatin1Char('.') + ext);
}

QByteArray fetchRemoteBytes(QNetworkAccessManager& nam, const QString& urlStr,
                            qint64 maxBytes = 10 * 1024 * 1024) {
    const QUrl url(urlStr.trimmed());
    if (!url.isValid() || (url.scheme().compare(QLatin1String("http"), Qt::CaseInsensitive) != 0 &&
                           url.scheme().compare(QLatin1String("https"), Qt::CaseInsensitive) != 0)) {
        return {};
    }
    QNetworkRequest req(url);
    applyHostDefaultHeaders(req, url);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(12000);
    QNetworkReply* reply = nam.get(req);
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, reply, &QNetworkReply::abort);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    timer.start(13000);
    if (!reply->isFinished()) {
        loop.exec();
    }
    QByteArray data;
    if (reply->error() == QNetworkReply::NoError) {
        data = reply->read(maxBytes);
    }
    reply->deleteLater();
    return data;
}

QString downloadBaseLabel(const QString& title, const QString& artist) {
    return artist.trimmed().isEmpty()
               ? sanitizeDownloadName(title)
               : sanitizeDownloadName(artist.trimmed() + QStringLiteral(" - ") + title.trimmed());
}

QString findExistingDownloadedFile(const QString& title, const QString& artist) {
    if (title.trimmed().isEmpty()) {
        return {};
    }
    const QDir dir(downloadsDirPath());
    if (!dir.exists()) {
        return {};
    }
    const QString baseLabel = downloadBaseLabel(title, artist);
    static const QStringList kAudioExts = {
        QStringLiteral("flac"), QStringLiteral("mp3"), QStringLiteral("m4a"), QStringLiteral("ogg"),
        QStringLiteral("opus"), QStringLiteral("wav"), QStringLiteral("aac"),
    };
    for (const QString& ext : kAudioExts) {
        const QString candidate = dir.filePath(baseLabel + QLatin1Char('.') + ext);
        const QFileInfo fi(candidate);
        if (fi.exists() && fi.isFile() && fi.size() > 0) {
            return QDir::fromNativeSeparators(fi.absoluteFilePath());
        }
    }
    return {};
}

bool downloadAudioStreamWorker(const QString& urlStr, const QString& title, const QString& artist,
                               const QString& album, const QString& coverUrl, double bpm,
                               const QString& formatHint, const QString& lyricsText, const QString& proxyUrl,
                               const std::function<void(double)>& onProgress,
                               const std::function<void(const QString&)>& onStatus, QString& outSavedPath,
                               QString& outError, const QVariantMap& streamHeaders = {}) {
    const QUrl url(urlStr.trimmed());
    if (!url.isValid() || (url.scheme().compare(QLatin1String("http"), Qt::CaseInsensitive) != 0 &&
                           url.scheme().compare(QLatin1String("https"), Qt::CaseInsensitive) != 0)) {
        outError = QStringLiteral("Invalid audio stream URL.");
        return false;
    }

    const QString dirPath = downloadsDirPath();
    QDir dir(dirPath);
    if (!dir.exists() && !dir.mkpath(QStringLiteral("."))) {
        outError = QStringLiteral("Unable to create downloads folder: ") + dirPath;
        return false;
    }

    QNetworkAccessManager nam;
    if (!proxyUrl.trimmed().isEmpty()) {
        nam.setProxy(AppSettings::parseNetworkProxy(proxyUrl));
    }

    QNetworkRequest req(url);
    for (auto it = streamHeaders.constBegin(); it != streamHeaders.constEnd(); ++it) {
        const QByteArray k = it.key().trimmed().toUtf8();
        const QByteArray v = it.value().toString().trimmed().toUtf8();
        if (!k.isEmpty() && !v.isEmpty()) {
            req.setRawHeader(k, v);
        }
    }
    applyHostDefaultHeaders(req, url);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(60000);

    QNetworkReply* reply = nam.get(req);
    const QString baseLabel = downloadBaseLabel(title, artist);
    const QString partPath =
        dir.filePath(baseLabel + QStringLiteral(".") + QString::number(QDateTime::currentMSecsSinceEpoch()) +
                     QStringLiteral(".part"));
    QFile partFile(partPath);
    if (!partFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        reply->abort();
        reply->deleteLater();
        outError = QStringLiteral("Unable to open output file for writing.");
        return false;
    }

    qint64 bytesWritten = 0;
    double lastReportedProgress = -1.0;
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::readyRead, &loop, [&] {
        const QByteArray chunk = reply->readAll();
        if (!chunk.isEmpty()) {
            bytesWritten += partFile.write(chunk);
        }
    });
    QObject::connect(reply, &QNetworkReply::downloadProgress, &loop, [&](qint64 recv, qint64 total) {
        if (total > 0) {
            const double frac = std::clamp(static_cast<double>(recv) / static_cast<double>(total), 0.0, 1.0);
            if (frac - lastReportedProgress >= 0.03 || frac >= 0.999) {
                lastReportedProgress = frac;
                if (onProgress) {
                    onProgress(frac);
                }
            }
        }
    });
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();

    const QByteArray tail = reply->readAll();
    if (!tail.isEmpty()) {
        bytesWritten += partFile.write(tail);
    }
    partFile.flush();
    partFile.close();

    const auto netErr = reply->error();
    const QString errStr = reply->errorString();
    const QString contentType = reply->header(QNetworkRequest::ContentTypeHeader).toString();
    const QString finalUrlStr = reply->url().toString();
    reply->deleteLater();

    if (netErr != QNetworkReply::NoError || bytesWritten <= 0) {
        QFile::remove(partPath);
        outError = !errStr.isEmpty() ? errStr : QStringLiteral("Download failed (empty response).");
        return false;
    }

    const QString ext = inferAudioExtension(formatHint, finalUrlStr, contentType);
    const QString finalPath = uniqueFilePath(dir, baseLabel, ext);
    if (!QFile::rename(partPath, finalPath)) {
        QFile::remove(partPath);
        outError = QStringLiteral("Failed to save downloaded file.");
        return false;
    }

    // Fetch cover artwork and embed tags + cover losslessly into the downloaded audio container.
    {
        if (onStatus) {
            onStatus(QStringLiteral("embedding"));
        }
        QByteArray coverBytes;
        if (!coverUrl.trimmed().isEmpty()) {
            coverBytes = fetchRemoteBytes(nam, coverUrl);
        }
        audio::TagWriteRequest tagReq;
        if (!title.trimmed().isEmpty()) {
            tagReq.title = title.trimmed().toStdString();
        }
        if (!artist.trimmed().isEmpty()) {
            tagReq.artist = artist.trimmed().toStdString();
        }
        if (!album.trimmed().isEmpty()) {
            tagReq.album = album.trimmed().toStdString();
        }
        if (std::isfinite(bpm) && bpm >= 40.0 && bpm <= 300.0) {
            tagReq.bpm = bpm;
        }
        const std::span<const std::uint8_t> coverSpan(
            reinterpret_cast<const std::uint8_t*>(coverBytes.constData()),
            static_cast<std::size_t>(coverBytes.size()));
        (void)audio::embedMetadataAndCoverInPlace(std::filesystem::path(finalPath.toStdWString()), tagReq,
                                                  coverSpan);
    }

    // Save matching UTF-8 .lrc sidecar alongside the audio file when lyrics are available.
    if (!lyricsText.trimmed().isEmpty()) {
        const QFileInfo fi(finalPath);
        const QString lrcPath = dir.filePath(fi.completeBaseName() + QStringLiteral(".lrc"));
        QSaveFile lrcFile(lrcPath);
        if (lrcFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            lrcFile.write(lyricsText.trimmed().toUtf8());
            lrcFile.commit();
        }
    }

    outSavedPath = QDir::fromNativeSeparators(finalPath);
    return true;
}

} // namespace

void PluginManager::ensureDownloadedIndex() const {
    if (m_downloadedIndexVersion == m_downloadedCatalogVersion) {
        return;
    }
    m_downloadedFilesByBase.clear();
    const QDir dir(downloadsDirPath());
    if (dir.exists()) {
        static const QSet<QString> kAudioExts = {
            QStringLiteral("flac"), QStringLiteral("mp3"), QStringLiteral("m4a"), QStringLiteral("ogg"),
            QStringLiteral("opus"), QStringLiteral("wav"), QStringLiteral("aac"),
        };
        for (const QFileInfo& fi : dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot)) {
            if (fi.size() > 0 && kAudioExts.contains(fi.suffix().toLower())) {
                const QString key = fi.completeBaseName().toCaseFolded();
                if (!m_downloadedFilesByBase.contains(key)) {
                    m_downloadedFilesByBase.insert(key, QDir::fromNativeSeparators(fi.absoluteFilePath()));
                }
            }
        }
    }
    m_downloadedIndexVersion = m_downloadedCatalogVersion;
}

QString PluginManager::findDownloadedTrackPath(const QString& title, const QString& artist) const {
    if (title.trimmed().isEmpty()) {
        return {};
    }
    ensureDownloadedIndex();
    return m_downloadedFilesByBase.value(downloadBaseLabel(title, artist).toCaseFolded());
}

QString PluginManager::findLocalLibraryTrackPathFast(const QString& title, const QString& artist,
                                                     double durationSec) const {
    if (m_library) {
        const QString libMatch =
            m_library->matchTrackHint(title, artist, durationSec, /*allowSwappedOrder=*/false,
                                      /*allowSubstringFallback=*/false);
        if (!libMatch.isEmpty()) {
            return libMatch;
        }
    }
    return findDownloadedTrackPath(title, artist);
}

QString PluginManager::findLocalLibraryTrackPath(const QString& title, const QString& artist,
                                                 double durationSec) const {
    if (m_library) {
        const QString libMatch = m_library->matchTrackHint(title, artist, durationSec, false, true);
        if (!libMatch.isEmpty() && QFileInfo::exists(libMatch)) {
            return libMatch;
        }
    }
    return findDownloadedTrackPath(title, artist);
}

bool PluginManager::isOnlineTrackDownloaded(const QString& title, const QString& artist) const {
    return !findDownloadedTrackPath(title, artist).isEmpty();
}

void PluginManager::syncDownloadsIntoLibrary() {
    ++m_downloadedCatalogVersion;
    if (!m_library) {
        return;
    }
    const QString dirPath = QDir::fromNativeSeparators(downloadsDirPath());
    if (!QDir(dirPath).exists()) {
        return;
    }
    if (!m_library->folders().contains(dirPath, Qt::CaseInsensitive)) {
        m_library->addFolder(QUrl::fromLocalFile(dirPath));
    } else {
        m_library->rescan();
    }
}

void PluginManager::downloadOnlineTrack(const QVariantMap& track, const QString& proxyUrl) {
    if (track.isEmpty()) {
        return;
    }
    const QString title = track.value(QStringLiteral("title")).toString().trimmed();
    const QString artist = track.value(QStringLiteral("artist")).toString().trimmed();
    const QString album = track.value(QStringLiteral("album")).toString().trimmed();
    const QString trackCoverUrl = track.value(QStringLiteral("coverUrl")).toString().trimmed();
    const QString directUrl = track.value(QStringLiteral("streamUrl")).toString().trimmed();
    const QString pluginId = track.value(QStringLiteral("pluginId")).toString().trimmed();
    const double directBpm = track.value(QStringLiteral("bpm"), 0.0).toDouble();

    // Avoid redundant duplicate downloads when the track already exists in Opus Downloads.
    if (const QString existing = findExistingDownloadedFile(title, artist); !existing.isEmpty()) {
        m_onlineDownloading = false;
        m_onlineDownloadOk = true;
        m_onlineDownloadProgress = 1.0;
        m_onlineDownloadTitle = title.isEmpty() ? tr("Online Track") : title;
        m_onlineDownloadArtist = artist;
        m_onlineDownloadPath = existing;
        m_onlineDownloadStatus = tr("Already downloaded: %1").arg(QFileInfo(existing).fileName());
        syncDownloadsIntoLibrary();
        emit onlineDownloadChanged();
        return;
    }

    const LoadedRuntime* resolverRt = nullptr;
    for (const LoadedRuntime& rt : m_runtimes) {
        if (rt.id == pluginId && rt.hasResolveStreamFn && !rt.scriptSource.isEmpty()) {
            resolverRt = &rt;
            break;
        }
    }
    if (resolverRt == nullptr && directUrl.isEmpty()) {
        m_onlineDownloading = false;
        m_onlineDownloadOk = false;
        m_onlineDownloadTitle = title;
        m_onlineDownloadArtist = artist;
        m_onlineDownloadStatus = tr("This track has no downloadable stream URL.");
        emit onlineDownloadChanged();
        return;
    }

    const std::uint64_t gen = ++m_onlineDownloadGen;
    m_onlineDownloading = true;
    m_onlineDownloadProgress = 0.0;
    m_onlineDownloadTitle = title.isEmpty() ? tr("Online Track") : title;
    m_onlineDownloadArtist = artist;
    m_onlineDownloadStatus = tr("Resolving download stream…");
    m_onlineDownloadPath.clear();
    m_onlineDownloadOk = false;
    emit onlineDownloadChanged();

    const bool hasResolver = resolverRt != nullptr;
    const QString id = hasResolver ? resolverRt->id : QString();
    const QString scriptPath = hasResolver ? resolverRt->scriptPath : QString();
    const QString scriptSource = hasResolver ? resolverRt->scriptSource : QString();
    const QSet<QString> perms = hasResolver ? resolverRt->permissions : QSet<QString>{};
    const QString storagePath = hasResolver ? resolverRt->storagePath : QString();
    const QString effProxy = !proxyUrl.trimmed().isEmpty()
                                 ? proxyUrl.trimmed()
                                 : (m_settings ? m_settings->networkProxyUrl() : QString());
    const QPointer<PluginManager> self(this);

    QThreadPool::globalInstance()->start([self, gen, hasResolver, id, scriptPath, scriptSource, perms,
                                          storagePath, effProxy, track, title, artist, album, trackCoverUrl,
                                          directUrl, directBpm] {
        QString urlToFetch = hasResolver ? QString() : directUrl;
        QString resolvedCover = trackCoverUrl;
        double resolvedBpm = directBpm;
        QString fmtHint;
        QString lrcText;
        QVariantMap resolvedHeaders = track.value(QStringLiteral("streamHeaders")).toMap();
        bool resolvedTrial = track.value(QStringLiteral("isTrial")).toBool() ||
                             track.value(QStringLiteral("isPreview")).toBool();
        QString err;
        if (hasResolver) {
            QJSEngine engine;
            auto* bridge = new PluginHostBridge(id, perms, storagePath, nullptr, nullptr, nullptr, &engine,
                                                effProxy, kWorkerHttpTimeoutMs);
            engine.globalObject().setProperty(QStringLiteral("opus"), engine.newQObject(bridge));
            const QJSValue evalRes = engine.evaluate(scriptSource, scriptPath);
            if (!evalRes.isError()) {
                QJSValue fn = engine.globalObject().property(QStringLiteral("resolveTrackStream"));
                if (fn.isCallable()) {
                    const QJSValue res = fn.call({engine.toScriptValue(track)});
                    if (res.isError()) {
                        err = res.toString();
                    } else if (res.isObject()) {
                        const QVariantMap m = res.toVariant().toMap();
                        const QString u = m.value(QStringLiteral("url")).toString().trimmed();
                        if (!u.isEmpty()) {
                            urlToFetch = u;
                        }
                        const QString c = m.value(QStringLiteral("coverUrl")).toString().trimmed();
                        if (!c.isEmpty()) {
                            resolvedCover = c;
                        }
                        const double b = m.value(QStringLiteral("bpm"), 0.0).toDouble();
                        if (std::isfinite(b) && b >= 40.0 && b <= 300.0) {
                            resolvedBpm = b;
                        }
                        fmtHint = m.value(QStringLiteral("format")).toString().trimmed();
                        lrcText = m.value(QStringLiteral("lyrics")).toString().trimmed();
                        QVariantMap hdrs = m.value(QStringLiteral("headers")).toMap();
                        if (hdrs.isEmpty()) {
                            hdrs = m.value(QStringLiteral("streamHeaders")).toMap();
                        }
                        if (!hdrs.isEmpty()) {
                            resolvedHeaders = hdrs;
                        }
                        resolvedTrial = m.value(QStringLiteral("isTrial")).toBool() ||
                                        m.value(QStringLiteral("isPreview")).toBool();
                        err = m.value(QStringLiteral("error")).toString().trimmed();
                    }
                }
            }
        }

        if (resolvedTrial) {
            urlToFetch.clear();
            if (err.isEmpty()) {
                err = tr("Skipped download: only a short VIP preview clip is available for this track.");
            }
        }

        if (urlToFetch.isEmpty()) {
            if (!self) {
                return;
            }
            QMetaObject::invokeMethod(
                self.data(),
                [self, gen, err]() {
                    if (!self || gen != self->m_onlineDownloadGen) {
                        return;
                    }
                    self->m_onlineDownloading = false;
                    self->m_onlineDownloadOk = false;
                    self->m_onlineDownloadStatus =
                        !err.isEmpty() ? err : tr("Unable to resolve a downloadable stream.");
                    emit self->onlineDownloadChanged();
                },
                Qt::QueuedConnection);
            return;
        }

        QString savedPath;
        const bool ok = downloadAudioStreamWorker(
            urlToFetch, title, artist, album, resolvedCover, resolvedBpm, fmtHint, lrcText, effProxy,
            [self, gen](double frac) {
                if (!self) {
                    return;
                }
                QMetaObject::invokeMethod(
                    self.data(),
                    [self, gen, frac]() {
                        if (!self || gen != self->m_onlineDownloadGen) {
                            return;
                        }
                        self->m_onlineDownloadProgress = frac;
                        self->m_onlineDownloadStatus =
                            tr("Downloading… %1%").arg(static_cast<int>(std::llround(frac * 100.0)));
                        emit self->onlineDownloadChanged();
                    },
                    Qt::QueuedConnection);
            },
            [self, gen](const QString&) {
                if (!self) {
                    return;
                }
                QMetaObject::invokeMethod(
                    self.data(),
                    [self, gen]() {
                        if (!self || gen != self->m_onlineDownloadGen) {
                            return;
                        }
                        self->m_onlineDownloadProgress = 0.99;
                        self->m_onlineDownloadStatus = tr("Embedding cover & tags…");
                        emit self->onlineDownloadChanged();
                    },
                    Qt::QueuedConnection);
            },
            savedPath, err, resolvedHeaders);

        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self.data(),
            [self, gen, ok, savedPath, err]() {
                if (!self || gen != self->m_onlineDownloadGen) {
                    return;
                }
                self->m_onlineDownloading = false;
                self->m_onlineDownloadOk = ok;
                self->m_onlineDownloadProgress = ok ? 1.0 : 0.0;
                self->m_onlineDownloadPath = ok ? savedPath : QString();
                self->m_onlineDownloadStatus = ok ? tr("Saved to %1").arg(QFileInfo(savedPath).fileName())
                                                  : (!err.isEmpty() ? err : tr("Download failed."));
                if (ok) {
                    self->syncDownloadsIntoLibrary();
                }
                emit self->onlineDownloadChanged();
            },
            Qt::QueuedConnection);
    });
}

void PluginManager::downloadCurrentOnlineTrack(PlaybackController* playback, LyricsModel* lyrics,
                                               const QString& proxyUrl) {
    if (playback == nullptr || !playback->hasTrack()) {
        return;
    }
    if (playback->liveStream()) {
        m_onlineDownloading = false;
        m_onlineDownloadOk = false;
        m_onlineDownloadStatus = tr("Live radio streams cannot be downloaded.");
        emit onlineDownloadChanged();
        return;
    }
    const QString curPath = playback->currentPath().trimmed();
    const bool isHttp = curPath.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) ||
                        curPath.startsWith(QLatin1String("https://"), Qt::CaseInsensitive);
    const QString pluginId = m_activeOnlineTrack.value(QStringLiteral("pluginId")).toString().trimmed();
    const QString trackId = m_activeOnlineTrack.value(QStringLiteral("id")).toString().trimmed();
    const QString cachedStreamPath =
        (!pluginId.isEmpty() && !trackId.isEmpty()) ? findCachedStreamPath(pluginId, trackId) : QString();
    const bool canExportCached = !cachedStreamPath.isEmpty() && QFileInfo::exists(cachedStreamPath) &&
                                 (!isHttp || playback->isOnlineStreamCached());
    if (!isHttp && !canExportCached) {
        return;
    }
    const QString title = playback->title().trimmed();
    const QString artist = playback->artist().trimmed();
    const QString album = playback->album().trimmed();
    const double bpm = playback->currentBpm();
    QString coverUrl = playback->artwork().toString().trimmed();
    if (!coverUrl.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) &&
        !coverUrl.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
        coverUrl = m_activeOnlineTrack.value(QStringLiteral("coverUrl")).toString().trimmed();
    }
    const QVariantMap streamHeaders = m_activeOnlineTrack.value(QStringLiteral("streamHeaders")).toMap();
    const QString formatHint = m_activeOnlineTrack.value(QStringLiteral("format")).toString().trimmed();
    const QString lrcText =
        (lyrics != nullptr && lyrics->hasLyrics()) ? lyrics->exportCurrentLrcText() : QString();

    // Avoid duplicate download if already saved in Opus Downloads; still ensure library & waveform refresh!
    if (const QString existing = findExistingDownloadedFile(title, artist); !existing.isEmpty()) {
        m_onlineDownloading = false;
        m_onlineDownloadOk = true;
        m_onlineDownloadProgress = 1.0;
        m_onlineDownloadTitle = title.isEmpty() ? tr("Online Track") : title;
        m_onlineDownloadArtist = artist;
        m_onlineDownloadPath = existing;
        m_onlineDownloadStatus = tr("Already downloaded: %1").arg(QFileInfo(existing).fileName());
        syncDownloadsIntoLibrary();
        playback->loadWaveformFromLocalFile(existing);
        emit onlineDownloadChanged();
        return;
    }

    const QString effProxy = !proxyUrl.trimmed().isEmpty()
                                 ? proxyUrl.trimmed()
                                 : (m_settings ? m_settings->networkProxyUrl() : QString());

    const std::uint64_t gen = ++m_onlineDownloadGen;
    m_onlineDownloading = true;
    m_onlineDownloadProgress = 0.0;
    m_onlineDownloadTitle = title.isEmpty() ? tr("Online Track") : title;
    m_onlineDownloadArtist = artist;
    m_onlineDownloadStatus = !cachedStreamPath.isEmpty() ? tr("Saving from cache…") : tr("Downloading… 0%");
    m_onlineDownloadPath.clear();
    m_onlineDownloadOk = false;
    emit onlineDownloadChanged();

    const QPointer<PluginManager> self(this);
    const QPointer<PlaybackController> pbPtr(playback);
    QThreadPool::globalInstance()->start([self, pbPtr, gen, curPath, cachedStreamPath, title, artist, album,
                                          bpm, coverUrl, lrcText, effProxy, streamHeaders, formatHint] {
        QString savedPath;
        QString err;
        bool ok = false;
        // Fast path: if already verified in SSD stream cache, copy locally with zero network traffic!
        if (!cachedStreamPath.isEmpty() && QFileInfo::exists(cachedStreamPath)) {
            const QString dirPath = downloadsDirPath();
            QDir dir(dirPath);
            if (dir.exists() || dir.mkpath(QStringLiteral("."))) {
                const QString ext = QFileInfo(cachedStreamPath).suffix().toLower();
                const QString finalExt = ext.isEmpty() ? QStringLiteral("mp3") : ext;
                const QString baseLabel = downloadBaseLabel(title, artist);
                const QString targetPath = uniqueFilePath(dir, baseLabel, finalExt);
                if (QFile::copy(cachedStreamPath, targetPath)) {
                    audio::TagWriteRequest req;
                    if (!title.isEmpty()) {
                        req.title = title.toStdString();
                    }
                    if (!artist.isEmpty()) {
                        req.artist = artist.toStdString();
                    }
                    if (!album.isEmpty()) {
                        req.album = album.toStdString();
                    }
                    if (std::isfinite(bpm) && bpm >= 40.0 && bpm <= 300.0) {
                        req.bpm = bpm;
                    }
                    QByteArray covBytes;
                    if (!coverUrl.isEmpty()) {
                        QNetworkAccessManager covNam;
                        if (!effProxy.isEmpty()) {
                            covNam.setProxy(AppSettings::parseNetworkProxy(effProxy));
                        }
                        covBytes = fetchRemoteBytes(covNam, coverUrl, 8 * 1024 * 1024);
                    }
                    const std::span<const std::uint8_t> covSpan(
                        reinterpret_cast<const std::uint8_t*>(covBytes.constData()),
                        static_cast<std::size_t>(covBytes.size()));
                    (void)audio::embedMetadataAndCoverInPlace(
                        std::filesystem::path(targetPath.toStdWString()), req, covSpan);
                    if (!lrcText.trimmed().isEmpty()) {
                        const QFileInfo tfi(targetPath);
                        QSaveFile lrcOut(tfi.dir().filePath(tfi.completeBaseName() + QStringLiteral(".lrc")));
                        if (lrcOut.open(QIODevice::WriteOnly)) {
                            lrcOut.write(lrcText.toUtf8());
                            lrcOut.commit();
                        }
                    }
                    savedPath = QDir::fromNativeSeparators(targetPath);
                    ok = true;
                }
            }
        }
        if (!ok) {
            ok = downloadAudioStreamWorker(
                curPath, title, artist, album, coverUrl, bpm, formatHint, lrcText, effProxy,
                [self, gen](double frac) {
                    if (!self) {
                        return;
                    }
                    QMetaObject::invokeMethod(
                        self.data(),
                        [self, gen, frac]() {
                            if (!self || gen != self->m_onlineDownloadGen) {
                                return;
                            }
                            self->m_onlineDownloadProgress = frac;
                            self->m_onlineDownloadStatus =
                                tr("Downloading… %1%").arg(static_cast<int>(std::llround(frac * 100.0)));
                            emit self->onlineDownloadChanged();
                        },
                        Qt::QueuedConnection);
                },
                [self, gen](const QString&) {
                    if (!self) {
                        return;
                    }
                    QMetaObject::invokeMethod(
                        self.data(),
                        [self, gen]() {
                            if (!self || gen != self->m_onlineDownloadGen) {
                                return;
                            }
                            self->m_onlineDownloadProgress = 0.99;
                            self->m_onlineDownloadStatus = tr("Embedding cover & tags…");
                            emit self->onlineDownloadChanged();
                        },
                        Qt::QueuedConnection);
                },
                savedPath, err, streamHeaders);
        }

        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self.data(),
            [self, pbPtr, gen, curPath, ok, savedPath, err]() {
                if (!self || gen != self->m_onlineDownloadGen) {
                    return;
                }
                self->m_onlineDownloading = false;
                self->m_onlineDownloadOk = ok;
                self->m_onlineDownloadProgress = ok ? 1.0 : 0.0;
                self->m_onlineDownloadPath = ok ? savedPath : QString();
                self->m_onlineDownloadStatus = ok ? tr("Saved to %1").arg(QFileInfo(savedPath).fileName())
                                                  : (!err.isEmpty() ? err : tr("Download failed."));
                if (ok) {
                    ++self->m_downloadedCatalogVersion;
                    self->syncDownloadsIntoLibrary();
                }
                emit self->onlineDownloadChanged();
                if (ok && pbPtr && pbPtr->currentPath().trimmed() == curPath) {
                    pbPtr->loadWaveformFromLocalFile(savedPath);
                }
            },
            Qt::QueuedConnection);
    });
}

void PluginManager::openDownloadsDirectory() const {
    const QString dirPath = downloadsDirPath();
    QDir().mkpath(dirPath);
    QDesktopServices::openUrl(QUrl::fromLocalFile(dirPath));
}

void PluginManager::clearOnlineDownloadStatus() {
    if (!m_onlineDownloading && m_onlineDownloadStatus.isEmpty()) {
        return;
    }
    m_onlineDownloadStatus.clear();
    m_onlineDownloadPath.clear();
    m_onlineDownloadOk = false;
    emit onlineDownloadChanged();
}

bool PluginManager::hasAccountPlaylistPlugins() const {
    for (const LoadedRuntime& rt : m_runtimes) {
        if (rt.hasAccountPlaylistsFn) {
            return true;
        }
    }
    return false;
}

void PluginManager::loadAccountPlaylists() {
    struct TaskSpec {
        QString id;
        QString name;
        QString scriptPath;
        QString scriptSource;
        QSet<QString> permissions;
        QString storagePath;
    };
    std::vector<TaskSpec> tasks;
    for (const LoadedRuntime& rt : m_runtimes) {
        if (rt.hasAccountPlaylistsFn && !rt.scriptSource.isEmpty()) {
            tasks.push_back({rt.id, rt.name, rt.scriptPath, rt.scriptSource, rt.permissions, rt.storagePath});
        }
    }
    ++m_accountPlaylistsGen;
    const std::uint64_t gen = m_accountPlaylistsGen;
    m_accountPlaylistsError.clear();
    m_accountPlaylistErrors.clear();

    if (tasks.empty()) {
        m_accountPlaylists.clear();
        m_accountPlaylistsLoading = false;
        m_accountPlaylistsError = tr("No enabled streaming plugin supports cloud account playlists.");
        emit accountPlaylistsChanged();
        return;
    }

    // Keep previously cached cloud playlists visible on screen while refreshing in the background.
    if (m_accountPlaylists.isEmpty()) {
        loadCloudPlaylistsCache();
    }
    m_accountPlaylistsLoading = true;
    emit accountPlaylistsChanged();

    const QString effProxy = m_settings ? m_settings->networkProxyUrl() : QString();
    auto remaining = std::make_shared<std::atomic_int>(static_cast<int>(tasks.size()));
    auto firstError = std::make_shared<QString>();
    auto freshPlaylists = std::make_shared<QVariantList>();
    auto pluginErrors = std::make_shared<QVariantList>();
    const QPointer<PluginManager> self(this);

    for (const TaskSpec& task : tasks) {
        QThreadPool::globalInstance()->start([self, gen, task, effProxy, remaining, firstError,
                                              freshPlaylists, pluginErrors] {
            QVariantList playlists;
            QSet<QString> likedIds;
            bool hasLikedIds = false;
            QString err;
            {
                QJSEngine engine;
                auto* bridge = new PluginHostBridge(task.id, task.permissions, task.storagePath, nullptr,
                                                    nullptr, nullptr, &engine, effProxy, 9000);
                engine.globalObject().setProperty(QStringLiteral("opus"), engine.newQObject(bridge));
                const QJSValue evalRes = engine.evaluate(task.scriptSource, task.scriptPath);
                if (evalRes.isError()) {
                    err = evalRes.toString();
                } else {
                    QJSValue fn = engine.globalObject().property(QStringLiteral("listAccountPlaylists"));
                    if (fn.isCallable()) {
                        const QJSValue res = fn.call({});
                        if (res.isError()) {
                            err = res.toString();
                        } else if (res.isArray()) {
                            const QVariantList arr = res.toVariant().toList();
                            for (const QVariant& v : arr) {
                                QVariantMap m = v.toMap();
                                if (!m.value(QStringLiteral("name")).toString().trimmed().isEmpty()) {
                                    m.insert(QStringLiteral("pluginId"), task.id);
                                    if (m.value(QStringLiteral("source")).toString().trimmed().isEmpty()) {
                                        m.insert(QStringLiteral("source"), task.name);
                                    }
                                    playlists.append(m);
                                }
                            }
                        } else if (res.isObject()) {
                            const QVariantMap obj = res.toVariant().toMap();
                            const QString acct =
                                obj.value(QStringLiteral("accountName")).toString().trimmed();
                            err = obj.value(QStringLiteral("error")).toString().trimmed();
                            if (obj.contains(QStringLiteral("likedTrackIds"))) {
                                hasLikedIds = true;
                                const QVariantList rawLikes =
                                    obj.value(QStringLiteral("likedTrackIds")).toList();
                                for (const QVariant& lv : rawLikes) {
                                    const QString tid = lv.toString().trimmed();
                                    if (!tid.isEmpty()) {
                                        likedIds.insert(tid);
                                    }
                                }
                            }
                            const QVariantList arr = obj.value(QStringLiteral("playlists")).toList();
                            for (const QVariant& v : arr) {
                                QVariantMap m = v.toMap();
                                if (!m.value(QStringLiteral("name")).toString().trimmed().isEmpty()) {
                                    m.insert(QStringLiteral("pluginId"), task.id);
                                    if (m.value(QStringLiteral("source")).toString().trimmed().isEmpty()) {
                                        m.insert(QStringLiteral("source"), task.name);
                                    }
                                    if (!acct.isEmpty() && m.value(QStringLiteral("accountName"))
                                                               .toString()
                                                               .trimmed()
                                                               .isEmpty()) {
                                        m.insert(QStringLiteral("accountName"), acct);
                                    }
                                    playlists.append(m);
                                }
                            }
                        }
                    }
                }
            }
            if (!self) {
                return;
            }
            QMetaObject::invokeMethod(
                self.data(),
                [self, gen, pluginId = task.id, pluginName = task.name, playlists = std::move(playlists),
                 likedIds = std::move(likedIds), hasLikedIds, err, remaining, firstError, freshPlaylists,
                 pluginErrors]() {
                    if (!self || gen != self->m_accountPlaylistsGen) {
                        return;
                    }
                    if (hasLikedIds) {
                        self->m_cloudLikedIds.insert(pluginId, likedIds);
                        ++self->m_cloudLikesVersion;
                        emit self->cloudLikesChanged();
                    }
                    if (!playlists.isEmpty()) {
                        for (const QVariant& pl : playlists) {
                            freshPlaylists->append(pl);
                        }
                    } else if (!err.isEmpty()) {
                        if (firstError->isEmpty()) {
                            *firstError = err;
                        }
                        pluginErrors->append(QVariantMap{{QStringLiteral("pluginId"), pluginId},
                                                         {QStringLiteral("pluginName"), pluginName},
                                                         {QStringLiteral("error"), err}});
                    }
                    if (remaining->fetch_sub(1) == 1) {
                        self->m_accountPlaylistsLoading = false;
                        self->m_accountPlaylistErrors = *pluginErrors;
                        if (!freshPlaylists->isEmpty()) {
                            self->m_accountPlaylists = *freshPlaylists;
                            self->saveCloudPlaylistsCache();
                        } else if (self->m_accountPlaylists.isEmpty()) {
                            self->m_accountPlaylistsError =
                                !firstError->isEmpty()
                                    ? *firstError
                                    : tr("No cloud playlists found. Configure your streaming account "
                                         "credentials in Settings → Plugins first.");
                        }
                        emit self->accountPlaylistsChanged();
                    }
                },
                Qt::QueuedConnection);
        });
    }
}

void PluginManager::refreshActiveCloudPlaylist() {
    if (!m_activeCloudPlaylistObj.isEmpty()) {
        openAccountPlaylist(m_activeCloudPlaylistObj);
    } else {
        loadAccountPlaylists();
    }
}

void PluginManager::openAccountPlaylist(const QVariantMap& playlist) {
    if (playlist.isEmpty()) {
        return;
    }
    m_activeCloudPlaylistObj = playlist;
    const QString pluginId = playlist.value(QStringLiteral("pluginId")).toString().trimmed();
    const QString plId = playlist.value(QStringLiteral("id")).toString().trimmed();
    const QString plName = playlist.value(QStringLiteral("name")).toString().trimmed();
    const QString plSource = playlist.value(QStringLiteral("source")).toString().trimmed();
    const QString plCover = playlist.value(QStringLiteral("coverUrl")).toString().trimmed();

    const LoadedRuntime* targetRt = nullptr;
    for (const LoadedRuntime& rt : m_runtimes) {
        if (rt.id == pluginId && rt.hasAccountPlaylistTracksFn && !rt.scriptSource.isEmpty()) {
            targetRt = &rt;
            break;
        }
    }
    if (targetRt == nullptr) {
        m_accountPlaylistTracksLoading = false;
        m_accountPlaylistTracks.clear();
        m_activeCloudPlaylistId = plId;
        m_activeCloudPlaylistName = plName;
        m_activeCloudPlaylistSource = plSource;
        m_activeCloudPlaylistCover = plCover;
        m_accountPlaylistsError = tr("This plugin cannot load cloud playlist tracks.");
        emit accountPlaylistsChanged();
        emit accountPlaylistTracksChanged();
        return;
    }

    ++m_accountPlaylistTracksGen;
    const std::uint64_t gen = m_accountPlaylistTracksGen;
    const QVariantList cachedTracks = loadCloudPlaylistTracksCache(pluginId, plId);
    m_accountPlaylistTracksLoading = cachedTracks.isEmpty();
    m_accountPlaylistTracks.clear();
    if (!cachedTracks.isEmpty()) {
        m_accountPlaylistTracks.reserve(cachedTracks.size());
        for (const QVariant& tv : cachedTracks) {
            QVariantMap tm = tv.toMap();
            const QString localMatch = findLocalLibraryTrackPathFast(
                tm.value(QStringLiteral("title")).toString(), tm.value(QStringLiteral("artist")).toString(),
                tm.value(QStringLiteral("duration"), 0.0).toDouble());
            if (!localMatch.isEmpty()) {
                tm.insert(QStringLiteral("localPath"), localMatch);
            } else {
                tm.remove(QStringLiteral("localPath"));
            }
            m_accountPlaylistTracks.append(tm);
        }
    }
    m_activeCloudPlaylistId = plId;
    m_activeCloudPlaylistName = plName;
    m_activeCloudPlaylistSource = plSource.isEmpty() ? targetRt->name : plSource;
    m_activeCloudPlaylistCover = plCover;
    m_activeCloudPlaylistPluginId = pluginId;
    m_activeCloudPlaylistEditable =
        playlist.value(QStringLiteral("canEdit")).toBool() && targetRt->hasAccountPlaylistEditFn;
    m_accountPlaylistsError.clear();
    emit accountPlaylistsChanged();
    emit accountPlaylistTracksChanged();

    const QString id = targetRt->id;
    const QString name = targetRt->name;
    const QString scriptPath = targetRt->scriptPath;
    const QString scriptSource = targetRt->scriptSource;
    const QSet<QString> perms = targetRt->permissions;
    const QString storagePath = targetRt->storagePath;
    const QString effProxy = m_settings ? m_settings->networkProxyUrl() : QString();
    const QPointer<PluginManager> self(this);

    QThreadPool::globalInstance()->start(
        [self, gen, id, plId, name, scriptPath, scriptSource, perms, storagePath, effProxy, playlist] {
            QVariantList tracks;
            QString err;
            {
                QJSEngine engine;
                auto* bridge = new PluginHostBridge(id, perms, storagePath, nullptr, nullptr, nullptr,
                                                    &engine, effProxy, 12000);
                engine.globalObject().setProperty(QStringLiteral("opus"), engine.newQObject(bridge));
                const QJSValue evalRes = engine.evaluate(scriptSource, scriptPath);
                if (evalRes.isError()) {
                    err = evalRes.toString();
                } else {
                    QJSValue fn = engine.globalObject().property(QStringLiteral("loadAccountPlaylistTracks"));
                    if (fn.isCallable()) {
                        const QJSValue res = fn.call({engine.toScriptValue(playlist)});
                        if (res.isError()) {
                            err = res.toString();
                        } else {
                            QVariantList rawList;
                            if (res.isArray()) {
                                rawList = res.toVariant().toList();
                            } else if (res.isObject()) {
                                const QVariantMap obj = res.toVariant().toMap();
                                err = obj.value(QStringLiteral("error")).toString().trimmed();
                                rawList = obj.value(QStringLiteral("tracks")).toList();
                            }
                            for (const QVariant& item : rawList) {
                                QVariantMap tm = item.toMap();
                                if (tm.value(QStringLiteral("title")).toString().trimmed().isEmpty()) {
                                    continue;
                                }
                                tm.insert(QStringLiteral("pluginId"), id);
                                if (tm.value(QStringLiteral("source")).toString().trimmed().isEmpty()) {
                                    tm.insert(QStringLiteral("source"), name);
                                }
                                tracks.append(tm);
                            }
                        }
                    }
                }
            }
            if (!self) {
                return;
            }
            QMetaObject::invokeMethod(
                self.data(),
                [self, gen, id, plId, tracks = std::move(tracks), err]() {
                    if (!self || gen != self->m_accountPlaylistTracksGen) {
                        return;
                    }
                    self->m_accountPlaylistTracksLoading = false;
                    if (!tracks.isEmpty()) {
                        self->saveCloudPlaylistTracksCache(id, plId, tracks);
                        QVariantList enriched;
                        enriched.reserve(tracks.size());
                        for (const QVariant& tv : tracks) {
                            QVariantMap tm = tv.toMap();
                            const QString localMatch = self->findLocalLibraryTrackPathFast(
                                tm.value(QStringLiteral("title")).toString(),
                                tm.value(QStringLiteral("artist")).toString(),
                                tm.value(QStringLiteral("duration"), 0.0).toDouble());
                            if (!localMatch.isEmpty()) {
                                tm.insert(QStringLiteral("localPath"), localMatch);
                            }
                            enriched.append(tm);
                        }
                        self->m_accountPlaylistTracks = std::move(enriched);
                    } else if (err.isEmpty()) {
                        self->m_accountPlaylistTracks.clear();
                        self->saveCloudPlaylistTracksCache(id, plId, QVariantList{});
                    } else if (self->m_accountPlaylistTracks.isEmpty()) {
                        self->m_accountPlaylistsError = err;
                        emit self->accountPlaylistsChanged();
                    }
                    emit self->accountPlaylistTracksChanged();
                },
                Qt::QueuedConnection);
        });
}

void PluginManager::closeAccountPlaylist() {
    ++m_accountPlaylistTracksGen;
    m_activeCloudPlaylistObj.clear();
    if (!m_accountPlaylistTracksLoading && m_accountPlaylistTracks.isEmpty() &&
        m_activeCloudPlaylistId.isEmpty() && m_activeCloudPlaylistName.isEmpty()) {
        return;
    }
    m_accountPlaylistTracksLoading = false;
    m_accountPlaylistTracks.clear();
    m_activeCloudPlaylistId.clear();
    m_activeCloudPlaylistName.clear();
    m_activeCloudPlaylistSource.clear();
    m_activeCloudPlaylistCover.clear();
    m_activeCloudPlaylistPluginId.clear();
    m_activeCloudPlaylistEditable = false;
    emit accountPlaylistTracksChanged();
}

bool PluginManager::pluginSupportsCloudLike(const QString& pluginId) const {
    const QString trimmed = pluginId.trimmed();
    for (const LoadedRuntime& rt : m_runtimes) {
        if (rt.id == trimmed && rt.hasAccountLikeFn && !rt.scriptSource.isEmpty()) {
            return true;
        }
    }
    return false;
}

bool PluginManager::pluginSupportsCloudPlaylistEdit(const QString& pluginId) const {
    const QString trimmed = pluginId.trimmed();
    for (const LoadedRuntime& rt : m_runtimes) {
        if (rt.id == trimmed && rt.hasAccountPlaylistEditFn && !rt.scriptSource.isEmpty()) {
            return true;
        }
    }
    return false;
}

bool PluginManager::isCloudTrackLiked(const QString& pluginId, const QString& trackId) const {
    const QString pid = pluginId.trimmed();
    const QString tid = trackId.trimmed();
    if (pid.isEmpty() || tid.isEmpty()) {
        return false;
    }
    const auto it = m_cloudLikedIds.constFind(pid);
    return it != m_cloudLikedIds.constEnd() && it->contains(tid);
}

QVariantList PluginManager::editableAccountPlaylists(const QString& pluginId) const {
    const QString pid = pluginId.trimmed();
    QVariantList favorites;
    QVariantList others;
    for (const QVariant& item : m_accountPlaylists) {
        const QVariantMap m = item.toMap();
        if (m.value(QStringLiteral("pluginId")).toString().trimmed() != pid) {
            continue;
        }
        if (!m.value(QStringLiteral("canEdit")).toBool()) {
            continue;
        }
        if (m.value(QStringLiteral("isFavorite")).toBool()) {
            favorites.append(m);
        } else {
            others.append(m);
        }
    }
    for (const QVariant& m : others) {
        favorites.append(m);
    }
    return favorites;
}

void PluginManager::toggleCloudTrackLike(const QVariantMap& track) {
    const QString pluginId = track.value(QStringLiteral("pluginId")).toString().trimmed();
    const QString trackId = track.value(QStringLiteral("id")).toString().trimmed();
    const QString title = track.value(QStringLiteral("title")).toString().trimmed();
    const QString artist = track.value(QStringLiteral("artist")).toString().trimmed();
    if (pluginId.isEmpty() || trackId.isEmpty()) {
        return;
    }
    const LoadedRuntime* targetRt = nullptr;
    for (const LoadedRuntime& rt : m_runtimes) {
        if (rt.id == pluginId && rt.hasAccountLikeFn && !rt.scriptSource.isEmpty()) {
            targetRt = &rt;
            break;
        }
    }
    if (targetRt == nullptr) {
        return;
    }

    const bool currentlyLiked = isCloudTrackLiked(pluginId, trackId);
    const bool wantLike = !currentlyLiked;

    // Optimistic heart update for snappy UX; rolled back on error.
    if (wantLike) {
        m_cloudLikedIds[pluginId].insert(trackId);
    } else {
        m_cloudLikedIds[pluginId].remove(trackId);
    }
    ++m_cloudLikesVersion;
    emit cloudLikesChanged();

    ++m_cloudActionGen;
    const std::uint64_t gen = m_cloudActionGen;
    const QString likeOpKey = pluginId + QLatin1Char(':') + trackId;
    m_cloudLikeOpGen.insert(likeOpKey, gen);
    m_cloudActionRunning = true;
    m_cloudActionOk = true;
    m_cloudActionMessage =
        wantLike ? tr("Liking \"%1\"…").arg(title) : tr("Removing like for \"%1\"…").arg(title);
    emit cloudActionChanged();

    const QString scriptPath = targetRt->scriptPath;
    const QString scriptSource = targetRt->scriptSource;
    const QSet<QString> perms = targetRt->permissions;
    const QString storagePath = targetRt->storagePath;
    const QString effProxy = m_settings ? m_settings->networkProxyUrl() : QString();
    const QPointer<PluginManager> self(this);

    QVariantMap req = track;
    req.insert(QStringLiteral("trackId"), trackId);
    req.insert(QStringLiteral("like"), wantLike);
    req.insert(QStringLiteral("title"), title);
    req.insert(QStringLiteral("artist"), artist);

    QThreadPool::globalInstance()->start([self, gen, likeOpKey, pluginId, trackId, title, wantLike,
                                          scriptPath, scriptSource, perms, storagePath, effProxy, req,
                                          track] {
        bool ok = false;
        QString msg;
        {
            QJSEngine engine;
            auto* bridge = new PluginHostBridge(pluginId, perms, storagePath, nullptr, nullptr, nullptr,
                                                &engine, effProxy, 9000);
            engine.globalObject().setProperty(QStringLiteral("opus"), engine.newQObject(bridge));
            const QJSValue evalRes = engine.evaluate(scriptSource, scriptPath);
            if (evalRes.isError()) {
                msg = evalRes.toString();
            } else {
                QJSValue fn = engine.globalObject().property(QStringLiteral("toggleAccountLike"));
                if (fn.isCallable()) {
                    const QJSValue res = fn.call({engine.toScriptValue(req)});
                    if (res.isError()) {
                        msg = res.toString();
                    } else if (res.isObject()) {
                        const QVariantMap obj = res.toVariant().toMap();
                        ok = obj.value(QStringLiteral("ok")).toBool();
                        msg = obj.value(QStringLiteral("message")).toString().trimmed();
                        if (msg.isEmpty()) {
                            msg = obj.value(QStringLiteral("error")).toString().trimmed();
                        }
                    } else {
                        ok = res.toBool();
                    }
                }
            }
        }
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self.data(),
            [self, gen, likeOpKey, pluginId, trackId, title, wantLike, ok, msg, track]() {
                if (!self) {
                    return;
                }
                const bool isLatestForTrack = self->m_cloudLikeOpGen.value(likeOpKey, 0) == gen;
                if (!ok) {
                    if (isLatestForTrack) {
                        // Roll back optimistic state on failure only if no newer toggle superseded it.
                        if (wantLike) {
                            self->m_cloudLikedIds[pluginId].remove(trackId);
                        } else {
                            self->m_cloudLikedIds[pluginId].insert(trackId);
                        }
                        ++self->m_cloudLikesVersion;
                        emit self->cloudLikesChanged();
                    }
                } else {
                    // Keep favorite playlist track count and open tracklist in sync locally.
                    QString favPlaylistId;
                    for (int i = 0; i < self->m_accountPlaylists.size(); ++i) {
                        QVariantMap pl = self->m_accountPlaylists.at(i).toMap();
                        if (pl.value(QStringLiteral("pluginId")).toString() == pluginId &&
                            pl.value(QStringLiteral("isFavorite")).toBool()) {
                            favPlaylistId = pl.value(QStringLiteral("id")).toString();
                            const int cur = pl.value(QStringLiteral("trackCount")).toInt();
                            pl.insert(QStringLiteral("trackCount"), std::max(0, cur + (wantLike ? 1 : -1)));
                            self->m_accountPlaylists[i] = pl;
                            emit self->accountPlaylistsChanged();
                            break;
                        }
                    }
                    self->saveCloudPlaylistsCache();
                    if (!favPlaylistId.isEmpty() && self->m_activeCloudPlaylistPluginId == pluginId &&
                        self->m_activeCloudPlaylistId == favPlaylistId) {
                        if (wantLike) {
                            bool exists = false;
                            for (const QVariant& tv : self->m_accountPlaylistTracks) {
                                if (tv.toMap().value(QStringLiteral("id")).toString() == trackId) {
                                    exists = true;
                                    break;
                                }
                            }
                            if (!exists) {
                                self->m_accountPlaylistTracks.prepend(track);
                                self->saveCloudPlaylistTracksCache(pluginId, favPlaylistId,
                                                                   self->m_accountPlaylistTracks);
                                emit self->accountPlaylistTracksChanged();
                            }
                        } else {
                            bool removed = false;
                            for (int ti = self->m_accountPlaylistTracks.size() - 1; ti >= 0; --ti) {
                                if (self->m_accountPlaylistTracks.at(ti)
                                        .toMap()
                                        .value(QStringLiteral("id"))
                                        .toString() == trackId) {
                                    self->m_accountPlaylistTracks.removeAt(ti);
                                    removed = true;
                                }
                            }
                            if (removed) {
                                self->saveCloudPlaylistTracksCache(pluginId, favPlaylistId,
                                                                   self->m_accountPlaylistTracks);
                                emit self->accountPlaylistTracksChanged();
                            }
                        }
                    }
                }
                if (gen == self->m_cloudActionGen) {
                    self->m_cloudActionRunning = false;
                    self->m_cloudActionOk = ok;
                    self->m_cloudActionMessage =
                        !msg.isEmpty() ? msg
                                       : (ok ? (wantLike ? tr("Liked \"%1\" on cloud account.").arg(title)
                                                         : tr("Removed like for \"%1\".").arg(title))
                                             : tr("Failed to update cloud like."));
                    emit self->cloudActionChanged();
                }
            },
            Qt::QueuedConnection);
    });
}

void PluginManager::addTrackToCloudPlaylist(const QVariantMap& track, const QVariantMap& playlist) {
    const QString pluginId = track.value(QStringLiteral("pluginId")).toString().trimmed();
    const QString trackId = track.value(QStringLiteral("id")).toString().trimmed();
    const QString title = track.value(QStringLiteral("title")).toString().trimmed();
    const QString artist = track.value(QStringLiteral("artist")).toString().trimmed();
    const QString playlistId = playlist.value(QStringLiteral("id")).toString().trimmed();
    const QString playlistName = playlist.value(QStringLiteral("name")).toString().trimmed();
    const bool isFavorite = playlist.value(QStringLiteral("isFavorite")).toBool();
    if (pluginId.isEmpty() || trackId.isEmpty() || playlistId.isEmpty()) {
        return;
    }
    const LoadedRuntime* targetRt = nullptr;
    for (const LoadedRuntime& rt : m_runtimes) {
        if (rt.id == pluginId && rt.hasAccountPlaylistEditFn && !rt.scriptSource.isEmpty()) {
            targetRt = &rt;
            break;
        }
    }
    if (targetRt == nullptr) {
        return;
    }

    ++m_cloudActionGen;
    const std::uint64_t gen = m_cloudActionGen;
    m_cloudActionRunning = true;
    m_cloudActionOk = true;
    m_cloudActionMessage = tr("Adding \"%1\" to \"%2\"…").arg(title, playlistName);
    emit cloudActionChanged();

    const QString scriptPath = targetRt->scriptPath;
    const QString scriptSource = targetRt->scriptSource;
    const QSet<QString> perms = targetRt->permissions;
    const QString storagePath = targetRt->storagePath;
    const QString effProxy = m_settings ? m_settings->networkProxyUrl() : QString();
    const QPointer<PluginManager> self(this);

    QVariantMap req = track;
    req.insert(QStringLiteral("playlistId"), playlistId);
    req.insert(QStringLiteral("playlistName"), playlistName);
    req.insert(QStringLiteral("playlist"), playlist);
    req.insert(QStringLiteral("trackId"), trackId);
    req.insert(QStringLiteral("op"), QStringLiteral("add"));
    req.insert(QStringLiteral("title"), title);
    req.insert(QStringLiteral("artist"), artist);

    QThreadPool::globalInstance()->start([self, gen, pluginId, trackId, title, playlistId, playlistName,
                                          isFavorite, track, scriptPath, scriptSource, perms, storagePath,
                                          effProxy, req] {
        bool ok = false;
        bool alreadyExists = false;
        QString msg;
        {
            QJSEngine engine;
            auto* bridge = new PluginHostBridge(pluginId, perms, storagePath, nullptr, nullptr, nullptr,
                                                &engine, effProxy, 9000);
            engine.globalObject().setProperty(QStringLiteral("opus"), engine.newQObject(bridge));
            const QJSValue evalRes = engine.evaluate(scriptSource, scriptPath);
            if (evalRes.isError()) {
                msg = evalRes.toString();
            } else {
                QJSValue fn = engine.globalObject().property(QStringLiteral("modifyAccountPlaylistTrack"));
                if (fn.isCallable()) {
                    const QJSValue res = fn.call({engine.toScriptValue(req)});
                    if (res.isError()) {
                        msg = res.toString();
                    } else if (res.isObject()) {
                        const QVariantMap obj = res.toVariant().toMap();
                        ok = obj.value(QStringLiteral("ok")).toBool();
                        alreadyExists = obj.value(QStringLiteral("alreadyExists")).toBool();
                        msg = obj.value(QStringLiteral("message")).toString().trimmed();
                        if (msg.isEmpty()) {
                            msg = obj.value(QStringLiteral("error")).toString().trimmed();
                        }
                    } else {
                        ok = res.toBool();
                    }
                }
            }
        }
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self.data(),
            [self, gen, pluginId, trackId, title, playlistId, playlistName, isFavorite, track, ok,
             alreadyExists, msg]() {
                if (!self) {
                    return;
                }
                if (ok && !alreadyExists) {
                    if (isFavorite) {
                        self->m_cloudLikedIds[pluginId].insert(trackId);
                        ++self->m_cloudLikesVersion;
                        emit self->cloudLikesChanged();
                    }
                    for (int i = 0; i < self->m_accountPlaylists.size(); ++i) {
                        QVariantMap pl = self->m_accountPlaylists.at(i).toMap();
                        if (pl.value(QStringLiteral("pluginId")).toString() == pluginId &&
                            pl.value(QStringLiteral("id")).toString() == playlistId) {
                            pl.insert(QStringLiteral("trackCount"),
                                      pl.value(QStringLiteral("trackCount")).toInt() + 1);
                            self->m_accountPlaylists[i] = pl;
                            emit self->accountPlaylistsChanged();
                            break;
                        }
                    }
                    if (self->m_activeCloudPlaylistPluginId == pluginId &&
                        self->m_activeCloudPlaylistId == playlistId) {
                        self->m_accountPlaylistTracks.prepend(track);
                        self->saveCloudPlaylistTracksCache(pluginId, playlistId,
                                                           self->m_accountPlaylistTracks);
                        emit self->accountPlaylistTracksChanged();
                    }
                    self->saveCloudPlaylistsCache();
                }
                if (gen == self->m_cloudActionGen) {
                    self->m_cloudActionRunning = false;
                    self->m_cloudActionOk = ok;
                    self->m_cloudActionMessage =
                        !msg.isEmpty()
                            ? msg
                            : (ok ? (alreadyExists
                                         ? tr("\"%1\" is already in \"%2\".").arg(title, playlistName)
                                         : tr("Added \"%1\" to \"%2\".").arg(title, playlistName))
                                  : tr("Failed to add track to cloud playlist."));
                    emit self->cloudActionChanged();
                }
            },
            Qt::QueuedConnection);
    });
}

void PluginManager::removeTrackFromCloudPlaylist(const QVariantMap& track, const QString& playlistId) {
    const QString pluginId = track.value(QStringLiteral("pluginId")).toString().trimmed();
    const QString trackId = track.value(QStringLiteral("id")).toString().trimmed();
    const QString title = track.value(QStringLiteral("title")).toString().trimmed();
    const QString pid = playlistId.trimmed();
    if (pluginId.isEmpty() || trackId.isEmpty() || pid.isEmpty()) {
        return;
    }
    const LoadedRuntime* targetRt = nullptr;
    for (const LoadedRuntime& rt : m_runtimes) {
        if (rt.id == pluginId && rt.hasAccountPlaylistEditFn && !rt.scriptSource.isEmpty()) {
            targetRt = &rt;
            break;
        }
    }
    if (targetRt == nullptr) {
        return;
    }

    ++m_cloudActionGen;
    const std::uint64_t gen = m_cloudActionGen;
    m_cloudActionRunning = true;
    m_cloudActionOk = true;
    m_cloudActionMessage = tr("Removing \"%1\" from playlist…").arg(title);
    emit cloudActionChanged();

    const QString scriptPath = targetRt->scriptPath;
    const QString scriptSource = targetRt->scriptSource;
    const QSet<QString> perms = targetRt->permissions;
    const QString storagePath = targetRt->storagePath;
    const QString effProxy = m_settings ? m_settings->networkProxyUrl() : QString();
    const QPointer<PluginManager> self(this);

    QVariantMap activePl;
    for (const QVariant& item : m_accountPlaylists) {
        const QVariantMap pm = item.toMap();
        if (pm.value(QStringLiteral("pluginId")).toString().trimmed() == pluginId &&
            pm.value(QStringLiteral("id")).toString().trimmed() == pid) {
            activePl = pm;
            break;
        }
    }
    QVariantMap req = track;
    req.insert(QStringLiteral("playlistId"), pid);
    req.insert(QStringLiteral("playlist"), activePl);
    req.insert(QStringLiteral("trackId"), trackId);
    req.insert(QStringLiteral("op"), QStringLiteral("remove"));
    req.insert(QStringLiteral("title"), title);

    QThreadPool::globalInstance()->start([self, gen, pluginId, trackId, title, pid, scriptPath, scriptSource,
                                          perms, storagePath, effProxy, req] {
        bool ok = false;
        QString msg;
        {
            QJSEngine engine;
            auto* bridge = new PluginHostBridge(pluginId, perms, storagePath, nullptr, nullptr, nullptr,
                                                &engine, effProxy, 9000);
            engine.globalObject().setProperty(QStringLiteral("opus"), engine.newQObject(bridge));
            const QJSValue evalRes = engine.evaluate(scriptSource, scriptPath);
            if (evalRes.isError()) {
                msg = evalRes.toString();
            } else {
                QJSValue fn = engine.globalObject().property(QStringLiteral("modifyAccountPlaylistTrack"));
                if (fn.isCallable()) {
                    const QJSValue res = fn.call({engine.toScriptValue(req)});
                    if (res.isError()) {
                        msg = res.toString();
                    } else if (res.isObject()) {
                        const QVariantMap obj = res.toVariant().toMap();
                        ok = obj.value(QStringLiteral("ok")).toBool();
                        msg = obj.value(QStringLiteral("message")).toString().trimmed();
                        if (msg.isEmpty()) {
                            msg = obj.value(QStringLiteral("error")).toString().trimmed();
                        }
                    } else {
                        ok = res.toBool();
                    }
                }
            }
        }
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self.data(),
            [self, gen, pluginId, trackId, title, pid, ok, msg]() {
                if (!self) {
                    return;
                }
                if (ok) {
                    for (int i = 0; i < self->m_accountPlaylists.size(); ++i) {
                        QVariantMap pl = self->m_accountPlaylists.at(i).toMap();
                        if (pl.value(QStringLiteral("pluginId")).toString() == pluginId &&
                            pl.value(QStringLiteral("id")).toString() == pid) {
                            const int cur = pl.value(QStringLiteral("trackCount")).toInt();
                            pl.insert(QStringLiteral("trackCount"), std::max(0, cur - 1));
                            self->m_accountPlaylists[i] = pl;
                            if (pl.value(QStringLiteral("isFavorite")).toBool()) {
                                self->m_cloudLikedIds[pluginId].remove(trackId);
                                ++self->m_cloudLikesVersion;
                                emit self->cloudLikesChanged();
                            }
                            emit self->accountPlaylistsChanged();
                            break;
                        }
                    }
                    if (self->m_activeCloudPlaylistPluginId == pluginId &&
                        self->m_activeCloudPlaylistId == pid) {
                        for (int i = 0; i < self->m_accountPlaylistTracks.size(); ++i) {
                            if (self->m_accountPlaylistTracks.at(i)
                                    .toMap()
                                    .value(QStringLiteral("id"))
                                    .toString() == trackId) {
                                self->m_accountPlaylistTracks.removeAt(i);
                                self->saveCloudPlaylistTracksCache(pluginId, pid,
                                                                   self->m_accountPlaylistTracks);
                                emit self->accountPlaylistTracksChanged();
                                break;
                            }
                        }
                    }
                    self->saveCloudPlaylistsCache();
                }
                if (gen == self->m_cloudActionGen) {
                    self->m_cloudActionRunning = false;
                    self->m_cloudActionOk = ok;
                    self->m_cloudActionMessage =
                        !msg.isEmpty() ? msg
                                       : (ok ? tr("Removed \"%1\" from cloud playlist.").arg(title)
                                             : tr("Failed to remove track from cloud playlist."));
                    emit self->cloudActionChanged();
                }
            },
            Qt::QueuedConnection);
    });
}

void PluginManager::clearCloudActionStatus() {
    if (!m_cloudActionRunning && m_cloudActionMessage.isEmpty()) {
        return;
    }
    m_cloudActionRunning = false;
    m_cloudActionMessage.clear();
    emit cloudActionChanged();
}

namespace {

QString cloudCacheDirPath() {
    if (!testDirOverride().isEmpty()) {
        return QDir(testDirOverride()).filePath(QStringLiteral("_cloud_cache"));
    }
    return QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation))
        .filePath(QStringLiteral("cloud"));
}

QString streamCacheDirPath() {
    if (!testDirOverride().isEmpty()) {
        return QDir(testDirOverride()).filePath(QStringLiteral("_stream_cache"));
    }
    return QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation))
        .filePath(QStringLiteral("streams"));
}

QString streamCacheKey(const QString& pluginId, const QString& trackId, const QString& qualityTag = {}) {
    const QString composed = qualityTag.trimmed().isEmpty()
                                 ? (pluginId.trimmed() + QLatin1Char(':') + trackId.trimmed())
                                 : (pluginId.trimmed() + QLatin1Char(':') + trackId.trimmed() +
                                    QLatin1Char(':') + qualityTag.trimmed().toLower());
    return QString::fromLatin1(
        QCryptographicHash::hash(composed.toUtf8(), QCryptographicHash::Sha256).toHex().left(24));
}

QString remoteCoversCacheDirPath() {
    if (!testDirOverride().isEmpty()) {
        return QDir(testDirOverride()).filePath(QStringLiteral("_remote_covers"));
    }
    return QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation))
        .filePath(QStringLiteral("remote_covers"));
}

QString thumbsCacheDirPath() {
    if (!testDirOverride().isEmpty()) {
        return QDir(testDirOverride()).filePath(QStringLiteral("_thumbs"));
    }
    return QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation))
        .filePath(QStringLiteral("thumbs"));
}

QString mvCacheDirPath() {
    if (!testDirOverride().isEmpty()) {
        return QDir(testDirOverride()).filePath(QStringLiteral("_mv_cache"));
    }
    return QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation))
        .filePath(QStringLiteral("mv"));
}

void measureDirRecursive(const QString& dirPath, qint64& outBytes, int& outFiles) {
    outBytes = 0;
    outFiles = 0;
    if (dirPath.isEmpty() || !QDir(dirPath).exists()) {
        return;
    }
    QDirIterator it(dirPath, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        outBytes += it.fileInfo().size();
        ++outFiles;
    }
}

void pruneStreamCacheIfNeeded(const QString& dirPath, qint64 maxBytes, const QString& protectedPath = {}) {
    QDir dir(dirPath);
    if (!dir.exists() || maxBytes <= 0) {
        return;
    }
    const QString normProtected =
        protectedPath.isEmpty() ? QString() : QDir::fromNativeSeparators(protectedPath).toCaseFolded();
    const QFileInfoList allFiles = dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
    QFileInfoList audioFiles;
    qint64 total = 0;
    for (const QFileInfo& fi : allFiles) {
        const QString ext = fi.suffix().toLower();
        if (ext == QLatin1String("tmp") || ext == QLatin1String("part")) {
            continue;
        }
        total += fi.size();
        if (ext != QLatin1String("lrc")) {
            audioFiles.append(fi);
        }
    }
    if (total <= maxBytes) {
        return;
    }
    std::sort(audioFiles.begin(), audioFiles.end(),
              [](const QFileInfo& a, const QFileInfo& b) { return a.lastModified() < b.lastModified(); });
    for (const QFileInfo& fi : audioFiles) {
        if (total <= maxBytes * 8 / 10) {
            break;
        }
        const QString absPath = fi.absoluteFilePath();
        if (!normProtected.isEmpty() && QDir::fromNativeSeparators(absPath).toCaseFolded() == normProtected) {
            continue;
        }
        const qint64 sz = fi.size();
        if (QFile::remove(absPath)) {
            total -= sz;
            const QString lrc = fi.dir().filePath(fi.completeBaseName() + QStringLiteral(".lrc"));
            const QFileInfo lrcInfo(lrc);
            if (lrcInfo.exists()) {
                const qint64 lrcSz = lrcInfo.size();
                if (QFile::remove(lrc)) {
                    total -= lrcSz;
                }
            }
        }
    }
}

} // namespace

void PluginManager::loadCloudPlaylistsCache() {
    const QString filePath = QDir(cloudCacheDirPath()).filePath(QStringLiteral("playlists.json"));
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly)) {
        return;
    }
    const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
    if (root.isEmpty()) {
        return;
    }
    QSet<QString> enabledPlaylistPlugins;
    for (const LoadedRuntime& rt : m_runtimes) {
        if (rt.hasAccountPlaylistsFn) {
            enabledPlaylistPlugins.insert(rt.id);
        }
    }
    if (enabledPlaylistPlugins.isEmpty()) {
        return;
    }
    QVariantList restored;
    const QJsonArray plArr = root.value(QStringLiteral("playlists")).toArray();
    for (const QJsonValue& v : plArr) {
        const QVariantMap m = v.toObject().toVariantMap();
        if (enabledPlaylistPlugins.contains(m.value(QStringLiteral("pluginId")).toString())) {
            restored.append(m);
        }
    }
    const QJsonObject likesObj = root.value(QStringLiteral("likedByPlugin")).toObject();
    bool likesUpdated = false;
    for (auto it = likesObj.constBegin(); it != likesObj.constEnd(); ++it) {
        if (!enabledPlaylistPlugins.contains(it.key())) {
            continue;
        }
        QSet<QString> set;
        for (const QJsonValue& lv : it.value().toArray()) {
            const QString tid = lv.toString().trimmed();
            if (!tid.isEmpty()) {
                set.insert(tid);
            }
        }
        m_cloudLikedIds.insert(it.key(), std::move(set));
        likesUpdated = true;
    }
    if (!restored.isEmpty() && m_accountPlaylists.isEmpty()) {
        m_accountPlaylists = std::move(restored);
        emit accountPlaylistsChanged();
    }
    if (likesUpdated) {
        ++m_cloudLikesVersion;
        emit cloudLikesChanged();
    }
}

void PluginManager::saveCloudPlaylistsCache() const {
    const QString dirPath = cloudCacheDirPath();
    if (!QDir().mkpath(dirPath)) {
        return;
    }
    QJsonArray plArr;
    for (const QVariant& v : m_accountPlaylists) {
        plArr.append(QJsonObject::fromVariantMap(v.toMap()));
    }
    QJsonObject likesObj;
    for (auto it = m_cloudLikedIds.constBegin(); it != m_cloudLikedIds.constEnd(); ++it) {
        QJsonArray arr;
        for (const QString& tid : it.value()) {
            arr.append(tid);
        }
        likesObj.insert(it.key(), arr);
    }
    QJsonObject root;
    root.insert(QStringLiteral("playlists"), plArr);
    root.insert(QStringLiteral("likedByPlugin"), likesObj);

    QSaveFile out(QDir(dirPath).filePath(QStringLiteral("playlists.json")));
    if (out.open(QIODevice::WriteOnly)) {
        out.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
        out.commit();
    }
}

QVariantList PluginManager::loadCloudPlaylistTracksCache(const QString& pluginId,
                                                         const QString& playlistId) const {
    if (pluginId.isEmpty() || playlistId.isEmpty()) {
        return {};
    }
    const QString key = streamCacheKey(pluginId, playlistId);
    QFile f(QDir(cloudCacheDirPath()).filePath(QStringLiteral("pl_") + key + QStringLiteral(".json")));
    if (!f.open(QIODevice::ReadOnly)) {
        return {};
    }
    const QJsonArray arr = QJsonDocument::fromJson(f.readAll()).array();
    QVariantList out;
    out.reserve(arr.size());
    for (const QJsonValue& v : arr) {
        out.append(v.toObject().toVariantMap());
    }
    return out;
}

void PluginManager::saveCloudPlaylistTracksCache(const QString& pluginId, const QString& playlistId,
                                                 const QVariantList& tracks) const {
    if (pluginId.isEmpty() || playlistId.isEmpty()) {
        return;
    }
    const QString dirPath = cloudCacheDirPath();
    const QString key = streamCacheKey(pluginId, playlistId);
    // Write large playlist JSON (1,000+ songs) off the UI thread so opening a playlist never stalls.
    QThreadPool::globalInstance()->start([dirPath, key, tracks]() {
        if (!QDir().mkpath(dirPath)) {
            return;
        }
        QJsonArray arr;
        for (const QVariant& v : tracks) {
            QVariantMap m = v.toMap();
            m.remove(QStringLiteral("localPath")); // Re-evaluated dynamically against current local library.
            arr.append(QJsonObject::fromVariantMap(m));
        }
        QSaveFile out(QDir(dirPath).filePath(QStringLiteral("pl_") + key + QStringLiteral(".json")));
        if (out.open(QIODevice::WriteOnly)) {
            out.write(QJsonDocument(arr).toJson(QJsonDocument::Compact));
            out.commit();
        }
    });
}

QString PluginManager::pluginQualityTag(const QString& pluginId) const {
    if (pluginId.isEmpty()) {
        return {};
    }
    const QVariantMap vals = pluginStorageValues(pluginId);
    const QString q = vals.value(QStringLiteral("quality")).toString().trimmed().toLower();
    return q.isEmpty() ? QStringLiteral("default") : q;
}

QString PluginManager::findCachedStreamPath(const QString& pluginId, const QString& trackId) const {
    if (pluginId.isEmpty() || trackId.isEmpty()) {
        return {};
    }
    if (m_settings && m_settings->streamCacheMaxMb() <= 0) {
        return {};
    }
    const QDir dir(streamCacheDirPath());
    if (!dir.exists()) {
        return {};
    }
    const QString key = streamCacheKey(pluginId, trackId, pluginQualityTag(pluginId));
    static const QStringList kExts = {
        QStringLiteral("flac"), QStringLiteral("mp3"),  QStringLiteral("m4a"),
        QStringLiteral("ogg"),  QStringLiteral("opus"), QStringLiteral("wav"),
        QStringLiteral("aac"),  QStringLiteral("webm"), QStringLiteral("m4s"),
    };
    for (const QString& ext : kExts) {
        const QString p = dir.filePath(key + QLatin1Char('.') + ext);
        const QFileInfo fi(p);
        if (fi.exists() && fi.size() >= 16384) {
            // True LRU: refresh mtime on cache hit so favorite replays stay pinned on SSD.
            QFile touchFile(p);
            if (touchFile.open(QIODevice::ReadWrite | QIODevice::ExistingOnly)) {
                touchFile.setFileTime(QDateTime::currentDateTimeUtc(), QFileDevice::FileModificationTime);
            }
            return p;
        }
    }
    return {};
}

void PluginManager::cacheOnlineStreamInBackground(const QString& pluginId, const QString& trackId,
                                                  const QString& streamUrl, const QString& lyricsText,
                                                  const QString& proxyUrl, const QVariantMap& streamHeaders,
                                                  const QString& formatHint, double expectedDurationSec,
                                                  bool isTrial) {
    if (pluginId.isEmpty() || trackId.isEmpty() || streamUrl.isEmpty() || isTrial ||
        !testDirOverride().isEmpty()) {
        return;
    }
    const int maxMb = m_settings ? m_settings->streamCacheMaxMb() : 512;
    if (maxMb <= 0) {
        return;
    }
    if (!findCachedStreamPath(pluginId, trackId).isEmpty()) {
        return;
    }
    const QString key = streamCacheKey(pluginId, trackId, pluginQualityTag(pluginId));
    if (m_cachingStreamKeys.contains(key)) {
        return;
    }
    m_cachingStreamKeys.insert(key);

    const QString dirPath = streamCacheDirPath();
    const QString effProxy = !proxyUrl.trimmed().isEmpty()
                                 ? proxyUrl.trimmed()
                                 : (m_settings ? m_settings->networkProxyUrl() : QString());
    const qint64 maxCacheBytes = static_cast<qint64>(maxMb) * 1024LL * 1024LL;
    const QString protectedPath = m_playback ? m_playback->currentPath() : QString();
    const QPointer<PluginManager> self(this);
    const std::shared_ptr<std::atomic_bool> cancelFlag = m_cacheCancel;

    m_cachePool.start([self, cancelFlag, key, dirPath, streamUrl, lyricsText, effProxy, streamHeaders,
                       formatHint, expectedDurationSec, maxCacheBytes, protectedPath]() {
        if (cancelFlag && cancelFlag->load(std::memory_order_acquire)) {
            return;
        }
        const QUrl url(streamUrl);
        QNetworkAccessManager nam;
        if (!effProxy.isEmpty()) {
            nam.setProxy(AppSettings::parseNetworkProxy(effProxy));
        }
        QNetworkRequest req(url);
        req.setTransferTimeout(30000);
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
        for (auto it = streamHeaders.constBegin(); it != streamHeaders.constEnd(); ++it) {
            const QByteArray hk = it.key().trimmed().toUtf8();
            const QByteArray hv = it.value().toString().trimmed().toUtf8();
            if (!hk.isEmpty() && !hv.isEmpty()) {
                req.setRawHeader(hk, hv);
            }
        }
        applyHostDefaultHeaders(req, url);

        QString committedPath;
        if (QDir().mkpath(dirPath)) {
            const QString tmpPath = QDir(dirPath).filePath(key + QStringLiteral(".part"));
            QFile out(tmpPath);
            if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                QNetworkReply* reply = nam.get(req);
                QEventLoop loop;
                qint64 written = 0;
                static constexpr qint64 kMaxSingleStreamBytes = 140LL * 1024 * 1024;
                bool abortedBad = false;
                QString contentType;
                QTimer cancelPoll;
                cancelPoll.setInterval(80);
                QObject::connect(&cancelPoll, &QTimer::timeout, reply, [&cancelFlag, reply, &abortedBad]() {
                    if (cancelFlag && cancelFlag->load(std::memory_order_acquire)) {
                        abortedBad = true;
                        reply->abort();
                    }
                });
                QObject::connect(
                    reply, &QNetworkReply::metaDataChanged, &loop, [reply, &contentType, &abortedBad]() {
                        contentType = reply->header(QNetworkRequest::ContentTypeHeader).toString().toLower();
                        if (contentType.startsWith(QLatin1String("text/")) ||
                            contentType.contains(QLatin1String("application/json")) ||
                            contentType.contains(QLatin1String("application/xml"))) {
                            abortedBad = true;
                            reply->abort();
                        }
                    });
                QObject::connect(reply, &QNetworkReply::readyRead, &loop, [&]() {
                    const QByteArray chunk = reply->readAll();
                    if (!chunk.isEmpty()) {
                        if (written + chunk.size() > kMaxSingleStreamBytes) {
                            abortedBad = true;
                            reply->abort();
                            return;
                        }
                        const qint64 n = out.write(chunk);
                        if (n != chunk.size()) {
                            abortedBad = true;
                            reply->abort();
                            return;
                        }
                        written += n;
                    }
                });
                QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
                cancelPoll.start();
                if (!reply->isFinished()) {
                    loop.exec();
                }
                cancelPoll.stop();
                // Drain any final bytes queued when finished fired so cached audio is never truncated.
                if (!abortedBad) {
                    const QByteArray tail = reply->readAll();
                    if (!tail.isEmpty()) {
                        if (written + tail.size() > kMaxSingleStreamBytes || out.write(tail) != tail.size()) {
                            abortedBad = true;
                        } else {
                            written += tail.size();
                        }
                    }
                }
                const QString finalUrl = reply->url().toString();
                if (contentType.isEmpty()) {
                    contentType = reply->header(QNetworkRequest::ContentTypeHeader).toString().toLower();
                }
                const QVariant clHeader = reply->header(QNetworkRequest::ContentLengthHeader);
                const qint64 expectedLen = clHeader.isValid() ? clHeader.toLongLong() : -1;
                const bool lengthMatches = expectedLen <= 0 || written == expectedLen;
                const bool flushed = out.flush();
                const bool ok = !abortedBad && flushed && lengthMatches &&
                                reply->error() == QNetworkReply::NoError && written >= 16384 &&
                                !contentType.startsWith(QLatin1String("text/")) &&
                                !contentType.contains(QLatin1String("application/json"));
                reply->deleteLater();
                out.close();

                bool validAudio = false;
                if (ok) {
                    const QString ext = inferAudioExtension(formatHint, finalUrl, contentType);
                    const QString finalPath = QDir(dirPath).filePath(key + QLatin1Char('.') + ext);
                    // Probe container with FFmpeg tags reader to reject corrupt error pages and
                    // VIP 30-second trial clips masquerading as full tracks.
                    const auto probed = audio::readTags(std::filesystem::path(tmpPath.toStdWString()));
                    if (probed && probed->durationSeconds > 1.0) {
                        const bool looksLikeTrialClip = expectedDurationSec >= 60.0 &&
                                                        probed->durationSeconds < expectedDurationSec * 0.55;
                        if (!looksLikeTrialClip) {
                            QFile::remove(finalPath);
                            if (QFile::rename(tmpPath, finalPath)) {
                                committedPath = finalPath;
                                validAudio = true;
                                if (!lyricsText.trimmed().isEmpty()) {
                                    QSaveFile lrcOut(QDir(dirPath).filePath(key + QStringLiteral(".lrc")));
                                    if (lrcOut.open(QIODevice::WriteOnly)) {
                                        lrcOut.write(lyricsText.toUtf8());
                                        lrcOut.commit();
                                    }
                                }
                                pruneStreamCacheIfNeeded(dirPath, maxCacheBytes, protectedPath);
                            }
                        }
                    }
                }
                if (!validAudio) {
                    QFile::remove(tmpPath);
                }
            }
        }
        if (self) {
            QMetaObject::invokeMethod(
                self.data(),
                [self, key, streamUrl, committedPath]() {
                    if (!self) {
                        return;
                    }
                    self->m_cachingStreamKeys.remove(key);
                    if (!committedPath.isEmpty() && self->m_playback &&
                        self->m_playback->currentPath().trimmed() == streamUrl.trimmed()) {
                        self->m_playback->onOnlineStreamCached(committedPath);
                    }
                },
                Qt::QueuedConnection);
        }
    });
}

void PluginManager::refreshCacheStats() {
    const QString thumbsDir = thumbsCacheDirPath();
    const QString remoteDir = remoteCoversCacheDirPath();
    const QString streamsDir = streamCacheDirPath();
    const QString cloudDir = cloudCacheDirPath();
    const QString mvDir = mvCacheDirPath();
    const QPointer<PluginManager> self(this);
    QThreadPool::globalInstance()->start([self, thumbsDir, remoteDir, streamsDir, cloudDir, mvDir] {
        qint64 thumbsBytes = 0, remoteBytes = 0, streamsBytes = 0, cloudBytes = 0, mvBytes = 0;
        int thumbsCount = 0, remoteCount = 0, streamsCount = 0, cloudCount = 0, mvCount = 0;
        measureDirRecursive(thumbsDir, thumbsBytes, thumbsCount);
        measureDirRecursive(remoteDir, remoteBytes, remoteCount);
        measureDirRecursive(streamsDir, streamsBytes, streamsCount);
        measureDirRecursive(cloudDir, cloudBytes, cloudCount);
        measureDirRecursive(mvDir, mvBytes, mvCount);
        const QVariantMap stats{
            {QStringLiteral("thumbsBytes"), thumbsBytes},
            {QStringLiteral("thumbsCount"), thumbsCount},
            {QStringLiteral("remoteCoversBytes"), remoteBytes},
            {QStringLiteral("remoteCoversCount"), remoteCount},
            {QStringLiteral("streamsBytes"), streamsBytes},
            {QStringLiteral("streamsCount"), streamsCount},
            {QStringLiteral("cloudBytes"), cloudBytes},
            {QStringLiteral("cloudCount"), cloudCount},
            {QStringLiteral("mvBytes"), mvBytes},
            {QStringLiteral("mvCount"), mvCount},
            {QStringLiteral("totalBytes"), thumbsBytes + remoteBytes + streamsBytes + cloudBytes + mvBytes},
        };
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self.data(),
            [self, stats]() {
                if (!self) {
                    return;
                }
                self->m_cacheStats = stats;
                emit self->cacheStatsChanged();
            },
            Qt::QueuedConnection);
    });
}

void PluginManager::clearStreamCache() {
    const QString dirPath = streamCacheDirPath();
    const QString activePath =
        m_playback ? QDir::fromNativeSeparators(m_playback->currentPath()).toCaseFolded() : QString();
    const QDir dir(dirPath);
    if (dir.exists()) {
        for (const QFileInfo& fi : dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot)) {
            if (!activePath.isEmpty() &&
                QDir::fromNativeSeparators(fi.absoluteFilePath()).toCaseFolded() == activePath) {
                continue;
            }
            QFile::remove(fi.absoluteFilePath());
        }
    }
    m_cloudActionOk = true;
    m_cloudActionMessage = tr("Cleared online audio stream cache.");
    emit cloudActionChanged();
    refreshCacheStats();
}

void PluginManager::clearRemoteCoverCache() {
    QDir dir(remoteCoversCacheDirPath());
    if (dir.exists()) {
        dir.removeRecursively();
    }
    m_cloudActionOk = true;
    m_cloudActionMessage = tr("Cleared remote cover art cache.");
    emit cloudActionChanged();
    refreshCacheStats();
}

void PluginManager::clearCloudCache() {
    QDir dir(cloudCacheDirPath());
    if (dir.exists()) {
        dir.removeRecursively();
    }
    m_cloudActionOk = true;
    m_cloudActionMessage = tr("Cleared cloud playlist metadata cache.");
    emit cloudActionChanged();
    refreshCacheStats();
}

void PluginManager::clearMvCache() {
    const QString dirPath = mvCacheDirPath();
    const QString activeVideo =
        m_playback ? QDir::fromNativeSeparators(m_playback->videoPath()).toCaseFolded() : QString();
    const QDir dir(dirPath);
    if (dir.exists()) {
        for (const QFileInfo& fi : dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot)) {
            if (!activeVideo.isEmpty() &&
                QDir::fromNativeSeparators(fi.absoluteFilePath()).toCaseFolded() == activeVideo) {
                continue;
            }
            QFile::remove(fi.absoluteFilePath());
        }
    }
    m_cloudActionOk = true;
    m_cloudActionMessage = tr("Cleared online MV backdrop cache.");
    emit cloudActionChanged();
    refreshCacheStats();
}

void PluginManager::clearAllOnlineCaches() {
    const QString activePath =
        m_playback ? QDir::fromNativeSeparators(m_playback->currentPath()).toCaseFolded() : QString();
    const QString activeVideo =
        m_playback ? QDir::fromNativeSeparators(m_playback->videoPath()).toCaseFolded() : QString();
    QDir streamsDir(streamCacheDirPath());
    if (streamsDir.exists()) {
        for (const QFileInfo& fi : streamsDir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot)) {
            if (!activePath.isEmpty() &&
                QDir::fromNativeSeparators(fi.absoluteFilePath()).toCaseFolded() == activePath) {
                continue;
            }
            QFile::remove(fi.absoluteFilePath());
        }
    }
    QDir mvDir(mvCacheDirPath());
    if (mvDir.exists()) {
        for (const QFileInfo& fi : mvDir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot)) {
            if (!activeVideo.isEmpty() &&
                QDir::fromNativeSeparators(fi.absoluteFilePath()).toCaseFolded() == activeVideo) {
                continue;
            }
            QFile::remove(fi.absoluteFilePath());
        }
    }
    QDir(remoteCoversCacheDirPath()).removeRecursively();
    QDir(cloudCacheDirPath()).removeRecursively();
    m_cloudActionOk = true;
    m_cloudActionMessage = tr("Cleared all online caches.");
    emit cloudActionChanged();
    refreshCacheStats();
}

void PluginManager::cancelOnlineMvLoad() {
    ++m_onlineMvGen;
    if (m_onlineMvCancel) {
        m_onlineMvCancel->store(true, std::memory_order_release);
        m_onlineMvCancel.reset();
    }
    if (m_onlineMvLoading) {
        m_onlineMvLoading = false;
        m_onlineMvProgress = 0.0;
        m_onlineMvStatus.clear();
        emit onlineMvChanged();
    }
}

void PluginManager::loadOnlineMvForCurrentTrack() {
    if (!m_playback || !m_playback->hasTrack()) {
        return;
    }
    if (m_onlineMvLoading) {
        cancelOnlineMvLoad();
        return;
    }

    const QString trackPath = m_playback->currentPath();
    const QString title = !m_activeOnlineTrack.isEmpty()
                              ? m_activeOnlineTrack.value(QStringLiteral("title")).toString().trimmed()
                              : m_playback->title().trimmed();
    const QString artist = !m_activeOnlineTrack.isEmpty()
                               ? m_activeOnlineTrack.value(QStringLiteral("artist")).toString().trimmed()
                               : m_playback->artist().trimmed();
    const QString primaryPluginId =
        m_activeOnlineTrack.value(QStringLiteral("pluginId")).toString().trimmed();
    const QString primaryTrackId = m_activeOnlineTrack.value(QStringLiteral("id")).toString().trimmed();
    const QString primaryMvId = m_activeOnlineTrack.value(QStringLiteral("mvId")).toString().trimmed();

    if (title.isEmpty()) {
        m_onlineMvError = tr("No track metadata available to search for an MV.");
        emit onlineMvChanged();
        return;
    }

    struct MvCandidateRt {
        QString id;
        QString scriptPath;
        QString scriptSource;
        QSet<QString> perms;
        QString storagePath;
        bool isPrimary = false;
    };
    std::vector<MvCandidateRt> candidates;
    for (const LoadedRuntime& rt : m_runtimes) {
        if (rt.hasResolveMvFn && !rt.scriptSource.isEmpty()) {
            const bool primary = !primaryPluginId.isEmpty() && rt.id == primaryPluginId;
            MvCandidateRt item{rt.id,          rt.scriptPath,  rt.scriptSource,
                               rt.permissions, rt.storagePath, primary};
            if (primary) {
                candidates.insert(candidates.begin(), std::move(item));
            } else {
                candidates.push_back(std::move(item));
            }
        }
    }
    if (candidates.empty()) {
        m_onlineMvError = tr("Enable a music provider plugin to fetch online MVs.");
        emit onlineMvChanged();
        return;
    }

    const QString cacheKeyRaw = !primaryMvId.isEmpty()
                                    ? (primaryPluginId + QLatin1Char(':') + primaryMvId)
                                    : (title.toLower() + QLatin1Char('|') + artist.toLower());
    const QString cacheKey = QString::fromLatin1(
        QCryptographicHash::hash(cacheKeyRaw.toUtf8(), QCryptographicHash::Sha256).toHex().left(24));
    const QString mvDir = mvCacheDirPath();
    const QString cachedFile = QDir(mvDir).filePath(cacheKey + QStringLiteral(".mp4"));
    if (QFileInfo::exists(cachedFile) && QFileInfo(cachedFile).size() >= 65536) {
        m_onlineMvForTrackPath = trackPath;
        m_onlineMvLoading = false;
        m_onlineMvProgress = 1.0;
        m_onlineMvError.clear();
        m_onlineMvStatus = tr("MV Ready");
        m_onlineMvActive = true;
        m_playback->setOnlineMvVideoPath(trackPath, cachedFile);
        emit onlineMvChanged();
        return;
    }

    cancelOnlineMvLoad();
    const std::uint64_t gen = ++m_onlineMvGen;
    auto cancelFlag = std::make_shared<std::atomic_bool>(false);
    m_onlineMvCancel = cancelFlag;
    m_onlineMvForTrackPath = trackPath;
    m_onlineMvLoading = true;
    m_onlineMvProgress = 0.0;
    m_onlineMvError.clear();
    m_onlineMvStatus = tr("Finding MV…");
    m_onlineMvActive = false;
    emit onlineMvChanged();

    const QString effProxy = m_settings ? m_settings->networkProxyUrl() : QString();
    const QPointer<PluginManager> self(this);

    m_cachePool.start([self, gen, cancelFlag, candidates = std::move(candidates), trackPath, title, artist,
                       primaryTrackId, primaryMvId, mvDir, cacheKey, effProxy]() {
        if (cancelFlag->load(std::memory_order_acquire)) {
            return;
        }
        QString mvUrl;
        QString mvQuality;
        QVariantMap mvHeaders;
        for (const MvCandidateRt& rt : candidates) {
            if (cancelFlag->load(std::memory_order_acquire)) {
                return;
            }
            QJSEngine engine;
            auto* bridge = new PluginHostBridge(rt.id, rt.perms, rt.storagePath, nullptr, nullptr, nullptr,
                                                &engine, effProxy, kWorkerHttpTimeoutMs, cancelFlag);
            engine.globalObject().setProperty(QStringLiteral("opus"), engine.newQObject(bridge));
            const QJSValue evalRes = engine.evaluate(rt.scriptSource, rt.scriptPath);
            if (evalRes.isError() || cancelFlag->load(std::memory_order_acquire)) {
                continue;
            }
            QJSValue fn = engine.globalObject().property(QStringLiteral("resolveTrackMv"));
            if (!fn.isCallable()) {
                continue;
            }
            QVariantMap q{
                {QStringLiteral("title"), title},
                {QStringLiteral("artist"), artist},
            };
            if (rt.isPrimary) {
                if (!primaryTrackId.isEmpty()) {
                    q.insert(QStringLiteral("id"), primaryTrackId);
                }
                if (!primaryMvId.isEmpty()) {
                    q.insert(QStringLiteral("mvId"), primaryMvId);
                }
            }
            const QJSValue res = fn.call({engine.toScriptValue(q)});
            if (res.isError() || !res.isObject()) {
                continue;
            }
            const QVariantMap m = res.toVariant().toMap();
            const QString u = m.value(QStringLiteral("url")).toString().trimmed();
            if (m.value(QStringLiteral("ok")).toBool() &&
                (u.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) ||
                 u.startsWith(QLatin1String("https://"), Qt::CaseInsensitive))) {
                mvUrl = u;
                mvQuality = m.value(QStringLiteral("quality")).toString().trimmed();
                mvHeaders = m.value(QStringLiteral("headers")).toMap();
                break;
            }
        }

        if (cancelFlag->load(std::memory_order_acquire) || !self) {
            return;
        }
        if (mvUrl.isEmpty()) {
            QMetaObject::invokeMethod(
                self.data(),
                [self, gen]() {
                    if (!self || gen != self->m_onlineMvGen) {
                        return;
                    }
                    self->m_onlineMvLoading = false;
                    self->m_onlineMvProgress = 0.0;
                    self->m_onlineMvStatus.clear();
                    self->m_onlineMvError = tr("No online MV found for this track.");
                    emit self->onlineMvChanged();
                },
                Qt::QueuedConnection);
            return;
        }

        if (!QDir().mkpath(mvDir)) {
            return;
        }
        const QString tmpPath = QDir(mvDir).filePath(cacheKey + QStringLiteral(".part"));
        const QString finalPath = QDir(mvDir).filePath(cacheKey + QStringLiteral(".mp4"));
        QFile out(tmpPath);
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            return;
        }

        const QUrl url(mvUrl);
        QNetworkAccessManager nam;
        if (!effProxy.isEmpty()) {
            nam.setProxy(AppSettings::parseNetworkProxy(effProxy));
        }
        QNetworkRequest req(url);
        req.setTransferTimeout(60000);
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
        for (auto it = mvHeaders.constBegin(); it != mvHeaders.constEnd(); ++it) {
            const QByteArray hk = it.key().trimmed().toUtf8();
            const QByteArray hv = it.value().toString().trimmed().toUtf8();
            if (!hk.isEmpty() && !hv.isEmpty()) {
                req.setRawHeader(hk, hv);
            }
        }
        applyHostDefaultHeaders(req, url);

        QNetworkReply* reply = nam.get(req);
        QEventLoop loop;
        qint64 written = 0;
        static constexpr qint64 kMaxMvBytes = 180LL * 1024 * 1024;
        bool abortedBad = false;
        double lastPct = -1.0;
        QTimer cancelPoll;
        cancelPoll.setInterval(80);
        QObject::connect(&cancelPoll, &QTimer::timeout, reply, [&cancelFlag, reply, &abortedBad]() {
            if (cancelFlag->load(std::memory_order_acquire)) {
                abortedBad = true;
                reply->abort();
            }
        });
        QObject::connect(reply, &QNetworkReply::downloadProgress, &loop,
                         [self, gen, &lastPct, mvQuality](qint64 rec, qint64 tot) {
                             if (!self || tot <= 0) {
                                 return;
                             }
                             const double frac =
                                 std::clamp(static_cast<double>(rec) / static_cast<double>(tot), 0.0, 1.0);
                             if (frac - lastPct >= 0.02 || frac >= 1.0) {
                                 lastPct = frac;
                                 QMetaObject::invokeMethod(
                                     self.data(),
                                     [self, gen, frac, mvQuality]() {
                                         if (!self || gen != self->m_onlineMvGen) {
                                             return;
                                         }
                                         self->m_onlineMvProgress = frac;
                                         const int pct = static_cast<int>(std::llround(frac * 100.0));
                                         self->m_onlineMvStatus =
                                             mvQuality.isEmpty()
                                                 ? tr("Loading MV %1%").arg(pct)
                                                 : tr("Loading MV (%1) %2%").arg(mvQuality).arg(pct);
                                         emit self->onlineMvChanged();
                                     },
                                     Qt::QueuedConnection);
                             }
                         });
        QObject::connect(reply, &QNetworkReply::readyRead, &loop, [&]() {
            const QByteArray chunk = reply->readAll();
            if (!chunk.isEmpty()) {
                if (written + chunk.size() > kMaxMvBytes || out.write(chunk) != chunk.size()) {
                    abortedBad = true;
                    reply->abort();
                    return;
                }
                written += chunk.size();
            }
        });
        QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        cancelPoll.start();
        if (!reply->isFinished()) {
            loop.exec();
        }
        cancelPoll.stop();
        if (!abortedBad) {
            const QByteArray tail = reply->readAll();
            if (!tail.isEmpty()) {
                if (written + tail.size() > kMaxMvBytes || out.write(tail) != tail.size()) {
                    abortedBad = true;
                } else {
                    written += tail.size();
                }
            }
        }
        const QString ct = reply->header(QNetworkRequest::ContentTypeHeader).toString().toLower();
        const QVariant clHeader = reply->header(QNetworkRequest::ContentLengthHeader);
        const qint64 expectedLen = clHeader.isValid() ? clHeader.toLongLong() : -1;
        const bool lengthOk = expectedLen <= 0 || written == expectedLen;
        const bool ok = !abortedBad && out.flush() && lengthOk && reply->error() == QNetworkReply::NoError &&
                        written >= 65536 && !ct.startsWith(QLatin1String("text/")) &&
                        !ct.contains(QLatin1String("application/json"));
        const QString netErr = reply->errorString();
        reply->deleteLater();
        out.close();

        QString committed;
        if (ok) {
            QFile::remove(finalPath);
            if (QFile::rename(tmpPath, finalPath)) {
                committed = finalPath;
                static constexpr qint64 kMaxMvCacheBytes = 512LL * 1024 * 1024;
                pruneStreamCacheIfNeeded(mvDir, kMaxMvCacheBytes, finalPath);
            }
        }
        if (committed.isEmpty()) {
            QFile::remove(tmpPath);
        }
        if (!self || cancelFlag->load(std::memory_order_acquire)) {
            return;
        }
        QMetaObject::invokeMethod(
            self.data(),
            [self, gen, trackPath, committed, netErr]() {
                if (!self || gen != self->m_onlineMvGen) {
                    return;
                }
                self->m_onlineMvLoading = false;
                if (!committed.isEmpty() && self->m_playback &&
                    self->m_playback->currentPath() == trackPath) {
                    self->m_onlineMvProgress = 1.0;
                    self->m_onlineMvError.clear();
                    self->m_onlineMvStatus = tr("MV Ready");
                    self->m_onlineMvActive = true;
                    self->m_playback->setOnlineMvVideoPath(trackPath, committed);
                    self->refreshCacheStats();
                } else {
                    self->m_onlineMvProgress = 0.0;
                    self->m_onlineMvStatus.clear();
                    self->m_onlineMvActive = false;
                    self->m_onlineMvError = !netErr.isEmpty() ? tr("MV download failed: %1").arg(netErr)
                                                              : tr("Failed to download MV video.");
                }
                emit self->onlineMvChanged();
            },
            Qt::QueuedConnection);
    });
}

QVariantMap PluginManager::pluginStorageValues(const QString& pluginId) const {
    QVariantMap out;
    const QString trimmedId = pluginId.trimmed();
    for (const PluginInfo& info : m_plugins) {
        if (info.id != trimmedId) {
            continue;
        }
        const QString storagePath = QDir(info.dirPath).filePath(QStringLiteral("storage.json"));
        QMutexLocker storageLock(&pluginStorageMutex());
        QFile f(storagePath);
        if (!f.open(QIODevice::ReadOnly)) {
            return out;
        }
        const QJsonObject obj = QJsonDocument::fromJson(f.readAll()).object();
        for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
            out.insert(it.key(), it.value().toVariant().toString());
        }
        return out;
    }
    return out;
}

bool PluginManager::savePluginStorageValues(const QString& pluginId, const QVariantMap& values) {
    const QString trimmedId = pluginId.trimmed();
    for (const PluginInfo& info : m_plugins) {
        if (info.id != trimmedId) {
            continue;
        }
        const QString storagePath = QDir(info.dirPath).filePath(QStringLiteral("storage.json"));
        bool ok = false;
        {
            QMutexLocker storageLock(&pluginStorageMutex());
            QJsonObject obj;
            {
                QFile f(storagePath);
                if (f.open(QIODevice::ReadOnly)) {
                    obj = QJsonDocument::fromJson(f.readAll()).object();
                }
            }
            for (auto it = values.constBegin(); it != values.constEnd(); ++it) {
                const QString k = it.key().trimmed();
                if (!k.isEmpty()) {
                    obj.insert(k, it.value().toString());
                }
            }
            QSaveFile out(storagePath);
            if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                return false;
            }
            out.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
            ok = out.commit();
        }
        if (ok) {
            for (const LoadedRuntime& rt : m_runtimes) {
                if (rt.id == trimmedId && rt.hasAccountPlaylistsFn) {
                    loadAccountPlaylists();
                    break;
                }
            }
        }
        return ok;
    }
    return false;
}

void PluginManager::clearPluginActionStatus() {
    ++m_pluginActionGen;
    m_pluginActionRunning = false;
    m_pluginActionPluginId.clear();
    m_pluginActionOk = false;
    m_pluginActionMessage.clear();
    emit pluginActionChanged();
}

void PluginManager::runPluginAction(const QString& pluginId, const QString& actionId) {
    const QString trimmedId = pluginId.trimmed();
    const QString trimmedAction = actionId.trimmed();
    if (trimmedId.isEmpty() || trimmedAction.isEmpty()) {
        return;
    }
    const PluginInfo* target = nullptr;
    for (const PluginInfo& info : m_plugins) {
        if (info.id == trimmedId) {
            target = &info;
            break;
        }
    }
    if (target == nullptr) {
        return;
    }
    if (!target->enabled) {
        m_pluginActionRunning = false;
        m_pluginActionPluginId = trimmedId;
        m_pluginActionOk = false;
        m_pluginActionMessage = tr("Please enable this plugin before running actions.");
        emit pluginActionChanged();
        return;
    }
    const QString scriptPath =
        target->entryFile.isEmpty() ? QString() : QDir(target->dirPath).filePath(target->entryFile);
    QFile sf(scriptPath);
    if (scriptPath.isEmpty() || !sf.open(QIODevice::ReadOnly)) {
        m_pluginActionRunning = false;
        m_pluginActionPluginId = trimmedId;
        m_pluginActionOk = false;
        m_pluginActionMessage = tr("Cannot open plugin script.");
        emit pluginActionChanged();
        return;
    }
    const QString scriptSource = QString::fromUtf8(sf.readAll());
    const QSet<QString> perms(target->permissions.begin(), target->permissions.end());
    const QString storagePath = QDir(target->dirPath).filePath(QStringLiteral("storage.json"));
    const QString effProxy = m_settings ? m_settings->networkProxyUrl() : QString();

    ++m_pluginActionGen;
    const std::uint64_t gen = m_pluginActionGen;
    m_pluginActionRunning = true;
    m_pluginActionPluginId = trimmedId;
    m_pluginActionOk = false;
    m_pluginActionMessage.clear();
    emit pluginActionChanged();

    const QPointer<PluginManager> self(this);
    QThreadPool::globalInstance()->start(
        [self, gen, trimmedId, trimmedAction, scriptPath, scriptSource, perms, storagePath, effProxy] {
            bool ok = false;
            QString msg;
            {
                QJSEngine engine;
                auto* bridge = new PluginHostBridge(trimmedId, perms, storagePath, nullptr, nullptr, nullptr,
                                                    &engine, effProxy, kWorkerHttpTimeoutMs);
                engine.globalObject().setProperty(QStringLiteral("opus"), engine.newQObject(bridge));
                const QJSValue evalRes = engine.evaluate(scriptSource, scriptPath);
                if (evalRes.isError()) {
                    msg = evalRes.toString();
                } else {
                    QJSValue fn = engine.globalObject().property(QStringLiteral("onConfigAction"));
                    if (!fn.isCallable()) {
                        msg = QStringLiteral("Plugin does not implement onConfigAction().");
                    } else {
                        const QJSValue res = fn.call({QJSValue(trimmedAction)});
                        if (res.isError()) {
                            msg = res.toString();
                        } else if (res.isObject()) {
                            const QVariantMap m = res.toVariant().toMap();
                            ok = m.value(QStringLiteral("ok"), false).toBool();
                            msg = m.value(QStringLiteral("message")).toString().trimmed();
                        } else {
                            ok = true;
                            msg = res.toString().trimmed();
                        }
                    }
                }
            }
            if (!self) {
                return;
            }
            QMetaObject::invokeMethod(
                self.data(),
                [self, gen, trimmedId, ok, msg]() {
                    if (!self || gen != self->m_pluginActionGen) {
                        return;
                    }
                    self->m_pluginActionRunning = false;
                    self->m_pluginActionPluginId = trimmedId;
                    self->m_pluginActionOk = ok;
                    self->m_pluginActionMessage =
                        !msg.isEmpty() ? msg : (ok ? tr("Done.") : tr("Action failed."));
                    emit self->pluginActionChanged();
                },
                Qt::QueuedConnection);
        });
}

QVariantMap PluginManager::importPlaylistFromInput(const QString& input, const QString& fallbackName) {
    const QString trimmed = input.trimmed();
    if (trimmed.isEmpty()) {
        return {{QStringLiteral("ok"), false},
                {QStringLiteral("error"), tr("Please paste a link or tracklist.")}};
    }
    if (!m_library || !m_userLibrary) {
        return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), tr("Library is not ready yet.")}};
    }

    QString playlistName = fallbackName.trimmed();
    QString pluginName;
    std::vector<library::ImportedTrackHint> hints;

    // 1. If input is a single line (URL / playlist ID / share link), query enabled JS plugins first.
    const bool singleLine = !trimmed.contains(u'\n');
    if (singleLine) {
        for (LoadedRuntime& rt : m_runtimes) {
            if (!rt.engine) {
                continue;
            }
            QJSValue fn = rt.engine->globalObject().property(QStringLiteral("importPlaylist"));
            if (!fn.isCallable()) {
                continue;
            }
            const QJSValue res = fn.call({QJSValue(trimmed)});
            if (res.isError()) {
                continue;
            }
            const QVariantMap map = res.toVariant().toMap();
            const QVariantList tracksVar = map.value(QStringLiteral("tracks")).toList();
            if (tracksVar.isEmpty()) {
                if (const QString pErr = map.value(QStringLiteral("error")).toString().trimmed();
                    !pErr.isEmpty()) {
                    return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), pErr}};
                }
                continue;
            }
            for (const PluginInfo& info : m_plugins) {
                if (info.id == rt.id) {
                    pluginName = info.name;
                    break;
                }
            }
            if (pluginName.isEmpty()) {
                pluginName = rt.id;
            }
            const QString remoteName = map.value(QStringLiteral("name")).toString().trimmed();
            if (!remoteName.isEmpty()) {
                playlistName = remoteName;
            }
            hints.reserve(static_cast<std::size_t>(tracksVar.size()));
            for (const QVariant& item : tracksVar) {
                const QVariantMap tm = item.toMap();
                library::ImportedTrackHint h;
                h.title = tm.value(QStringLiteral("title")).toString().trimmed().toStdString();
                h.artist = tm.value(QStringLiteral("artist")).toString().trimmed().toStdString();
                h.album = tm.value(QStringLiteral("album")).toString().trimmed().toStdString();
                h.durationSeconds = tm.value(QStringLiteral("duration")).toDouble();
                h.rawLine = h.artist.empty() ? h.title : (h.title + " — " + h.artist);
                if (!h.title.empty()) {
                    hints.push_back(std::move(h));
                }
            }
            break;
        }
    }

    // 2. Fall back to plain-text tracklist parsing when no plugin claimed the input.
    if (hints.empty()) {
        if (singleLine && (trimmed.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) ||
                           trimmed.startsWith(QLatin1String("https://"), Qt::CaseInsensitive))) {
            return {{QStringLiteral("ok"), false},
                    {QStringLiteral("error"),
                     tr("No enabled playlist plugin recognized this link. Enable a playlist plugin in "
                        "Settings -> Plugins or paste a plain-text tracklist.")}};
        }
        const QByteArray utf8 = trimmed.toUtf8();
        const auto parsed = library::parsePlainTextTracklist(
            std::string_view(utf8.constData(), static_cast<std::size_t>(utf8.size())),
            playlistName.isEmpty() ? "Imported Playlist" : playlistName.toStdString());
        if (playlistName.isEmpty()) {
            playlistName = QString::fromStdString(parsed.name);
        }
        hints = parsed.tracks;
    }

    if (hints.empty()) {
        return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), tr("No tracks found in input.")}};
    }
    if (playlistName.isEmpty()) {
        playlistName = tr("Imported Playlist");
    }

    QStringList matchedPaths;
    QSet<QString> seenPaths;
    QStringList unmatched;
    matchedPaths.reserve(static_cast<qsizetype>(hints.size()));
    for (const library::ImportedTrackHint& h : hints) {
        const QString title = QString::fromUtf8(h.title.data(), static_cast<qsizetype>(h.title.size()));
        const QString artist = QString::fromUtf8(h.artist.data(), static_cast<qsizetype>(h.artist.size()));
        const QString match = m_library->matchTrackHint(title, artist, h.durationSeconds, h.ambiguousOrder);
        if (!match.isEmpty()) {
            const QString key = QDir::fromNativeSeparators(match).toLower();
            if (!seenPaths.contains(key)) {
                seenPaths.insert(key);
                matchedPaths.append(match);
            }
        } else {
            unmatched.append(
                h.rawLine.empty()
                    ? (artist.isEmpty() ? title : (title + QStringLiteral(" — ") + artist))
                    : QString::fromUtf8(h.rawLine.data(), static_cast<qsizetype>(h.rawLine.size())));
        }
    }

    QString playlistId;
    if (!matchedPaths.isEmpty()) {
        playlistId = m_userLibrary->createPlaylist(playlistName, matchedPaths);
        if (!playlistId.isEmpty()) {
            emit m_userLibrary->playlistImported(playlistId, playlistName);
        }
    }

    return {{QStringLiteral("ok"), !matchedPaths.isEmpty()},
            {QStringLiteral("playlistId"), playlistId},
            {QStringLiteral("name"), playlistName},
            {QStringLiteral("pluginName"), pluginName},
            {QStringLiteral("totalCount"), static_cast<int>(hints.size())},
            {QStringLiteral("matchedCount"), matchedPaths.size()},
            {QStringLiteral("unmatchedCount"), unmatched.size()},
            {QStringLiteral("unmatched"), unmatched},
            {QStringLiteral("error"),
             matchedPaths.isEmpty()
                 ? tr("None of the %1 track(s) matched songs in your local library.").arg(hints.size())
                 : QString()}};
}

QVariantMap PluginManager::importPlaylistFile(const QUrl& fileUrl) {
    const QString localPath = fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString();
    if (localPath.isEmpty()) {
        return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), tr("Invalid file path.")}};
    }
    const QFileInfo fi(localPath);
    const QString ext = fi.suffix().toLower();
    if (ext == QLatin1String("kgl") || ext == QLatin1String("txt")) {
        if (!m_library || !m_userLibrary) {
            return {{QStringLiteral("ok"), false},
                    {QStringLiteral("error"), tr("Library is not ready yet.")}};
        }
        QFile f(localPath);
        if (!f.open(QIODevice::ReadOnly)) {
            return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), tr("Cannot open file.")}};
        }
        const QByteArray raw = f.readAll();
        const std::string fallback = fi.completeBaseName().toStdString();
        const library::ParsedTracklist parsed =
            (ext == QLatin1String("kgl"))
                ? library::parseKglPlaylist(
                      std::string_view(raw.constData(), static_cast<std::size_t>(raw.size())), fallback)
                : library::parsePlainTextTracklist(
                      std::string_view(raw.constData(), static_cast<std::size_t>(raw.size())), fallback);
        if (parsed.tracks.empty()) {
            return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), tr("No tracks found in file.")}};
        }
        const QString playlistName = QString::fromStdString(parsed.name);
        QStringList matchedPaths;
        QSet<QString> seenPaths;
        QStringList unmatched;
        for (const library::ImportedTrackHint& h : parsed.tracks) {
            const QString title = QString::fromUtf8(h.title.data(), static_cast<qsizetype>(h.title.size()));
            const QString artist =
                QString::fromUtf8(h.artist.data(), static_cast<qsizetype>(h.artist.size()));
            const QString match =
                m_library->matchTrackHint(title, artist, h.durationSeconds, h.ambiguousOrder);
            if (!match.isEmpty()) {
                const QString key = QDir::fromNativeSeparators(match).toLower();
                if (!seenPaths.contains(key)) {
                    seenPaths.insert(key);
                    matchedPaths.append(match);
                }
            } else {
                unmatched.append(
                    QString::fromUtf8(h.rawLine.data(), static_cast<qsizetype>(h.rawLine.size())));
            }
        }
        QString playlistId;
        if (!matchedPaths.isEmpty()) {
            playlistId = m_userLibrary->createPlaylist(playlistName, matchedPaths);
            if (!playlistId.isEmpty()) {
                emit m_userLibrary->playlistImported(playlistId, playlistName);
            }
        }
        return {{QStringLiteral("ok"), !matchedPaths.isEmpty()},
                {QStringLiteral("playlistId"), playlistId},
                {QStringLiteral("name"), playlistName},
                {QStringLiteral("totalCount"), static_cast<int>(parsed.tracks.size())},
                {QStringLiteral("matchedCount"), matchedPaths.size()},
                {QStringLiteral("unmatchedCount"), unmatched.size()},
                {QStringLiteral("unmatched"), unmatched},
                {QStringLiteral("error"),
                 matchedPaths.isEmpty() ? tr("None of the %1 track(s) matched songs in your local library.")
                                              .arg(parsed.tracks.size())
                                        : QString()}};
    }
    if (!m_userLibrary) {
        return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), tr("Library is not ready yet.")}};
    }
    if (ext == QLatin1String("xspf") || ext == QLatin1String("pls") || ext == QLatin1String("xml")) {
        return m_userLibrary->importThirdPartyLibrary(fileUrl);
    }
    const QVariantMap m3uRes = m_userLibrary->importPlaylistM3u8(fileUrl);
    if (m3uRes.isEmpty()) {
        return {{QStringLiteral("ok"), false},
                {QStringLiteral("error"), tr("No valid tracks found in playlist file.")}};
    }
    return {{QStringLiteral("ok"), true},
            {QStringLiteral("playlistId"), m3uRes.value(QStringLiteral("id"))},
            {QStringLiteral("name"), m3uRes.value(QStringLiteral("name"))},
            {QStringLiteral("totalCount"), m3uRes.value(QStringLiteral("count"))},
            {QStringLiteral("matchedCount"), m3uRes.value(QStringLiteral("count"))},
            {QStringLiteral("unmatchedCount"), 0},
            {QStringLiteral("unmatched"), QStringList{}}};
}

} // namespace opus::ui

#include "PluginManager.moc"
