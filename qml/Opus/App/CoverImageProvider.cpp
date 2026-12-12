// SPDX-License-Identifier: GPL-3.0-or-later
#include "CoverImageProvider.h"

#include "AppSettings.h"
#include "opus/audio/Tags.h"

#include <QtCore/QBuffer>
#include <QtCore/QCache>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QEventLoop>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QMetaObject>
#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>
#include <QtCore/QRunnable>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtGui/QImageReader>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkProxy>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <vector>

namespace opus::ui {

namespace {

constexpr qsizetype kMemoryCacheBytes = 24 * 1024 * 1024; // ~2,000 list thumbnails in RAM
constexpr int kDiskThumbMaxEdge = 256;                    // shared by list rows and album/artist cards
constexpr int kDiskThumbJpegQuality = 85;

QMutex& testDirMutex() {
    static QMutex m;
    return m;
}

QString& testDiskCacheDir() {
    static QString dir;
    return dir;
}

QMutex& proxyUrlMutex() {
    static QMutex m;
    return m;
}

QString& sharedProxyUrl() {
    static QString url;
    return url;
}

QString currentProxyUrl() {
    const QMutexLocker lock(&proxyUrlMutex());
    return sharedProxyUrl();
}

void pruneRemoteCoversIfNeeded(const QString& remoteDir, qint64 maxBytes) {
    if (remoteDir.isEmpty() || maxBytes <= 0) {
        return;
    }
    const QDir dir(remoteDir);
    const QFileInfoList entries = dir.entryInfoList({QStringLiteral("*.img")}, QDir::Files);
    qint64 totalBytes = 0;
    for (const QFileInfo& fi : entries) {
        totalBytes += fi.size();
    }
    if (totalBytes <= maxBytes) {
        return;
    }
    std::vector<QFileInfo> sorted(entries.begin(), entries.end());
    std::sort(sorted.begin(), sorted.end(),
              [](const QFileInfo& a, const QFileInfo& b) { return a.lastModified() < b.lastModified(); });
    const qint64 targetBytes = (maxBytes * 85) / 100;
    for (const QFileInfo& fi : sorted) {
        if (totalBytes <= targetBytes) {
            break;
        }
        const qint64 sz = fi.size();
        if (QFile::remove(fi.absoluteFilePath())) {
            totalBytes -= sz;
        }
    }
}

QString resolveDiskCacheDir() {
    {
        const QMutexLocker lock(&testDirMutex());
        if (!testDiskCacheDir().isEmpty()) {
            return testDiskCacheDir();
        }
    }
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/thumbs");
}

/// Decodes `reader` scaled so it covers `wanted`, cropped to it in the middle.
/// Guards against corrupt huge-header image bombs so a malformed file can never OOM the app.
QImage decodeCropped(QImageReader& reader, const QSize& wanted) {
    constexpr int kMaxHeaderEdge = 16384;
    constexpr int kMaxUnboundedEdge = 2048;
    reader.setDecideFormatFromContent(true);
    reader.setAutoTransform(true);
    const QSize full = reader.size();
    if (full.isValid() && (full.width() > kMaxHeaderEdge || full.height() > kMaxHeaderEdge)) {
        return {};
    }
    if (wanted.isValid() && !wanted.isEmpty() && full.isValid() && !full.isEmpty()) {
        const QSize clampedWanted(std::min(wanted.width(), kMaxUnboundedEdge),
                                  std::min(wanted.height(), kMaxUnboundedEdge));
        const QSize scaled = full.scaled(clampedWanted, Qt::KeepAspectRatioByExpanding);
        reader.setScaledSize(scaled);
        reader.setScaledClipRect(QRect(QPoint((scaled.width() - clampedWanted.width()) / 2,
                                              (scaled.height() - clampedWanted.height()) / 2),
                                       clampedWanted));
    } else if (full.isValid() && (full.width() > kMaxUnboundedEdge || full.height() > kMaxUnboundedEdge)) {
        reader.setScaledSize(full.scaled(QSize(kMaxUnboundedEdge, kMaxUnboundedEdge), Qt::KeepAspectRatio));
    }
    return reader.read();
}

/// Corners cut here, once, on the worker: a list of rounded covers then costs the renderer
/// nothing beyond plain images (no mask layer or effect per row).
/// `radius < 0` requests an exact full circle (`addEllipse`) invariant to HiDPI / resize.
QImage rounded(const QImage& image, int radius) {
    if (radius == 0 || image.isNull()) {
        return image;
    }
    QImage out(image.size(), QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    QPainter painter(&out);
    painter.setRenderHint(QPainter::Antialiasing);
    QPainterPath clip;
    if (radius < 0) {
        clip.addEllipse(QRectF(out.rect()));
    } else {
        const qreal maxR = std::min(out.width(), out.height()) * 0.5;
        const qreal r = std::min(static_cast<qreal>(radius), maxR);
        clip.addRoundedRect(QRectF(out.rect()), r, r);
    }
    painter.setClipPath(clip);
    painter.drawImage(0, 0, image);
    return out;
}

QString memoryKey(const QString& id, const QSize& size) {
    return id + QStringLiteral("|") + QString::number(size.width()) + QStringLiteral("x") +
           QString::number(size.height());
}

QString diskThumbPath(const QString& cacheDir, const QString& path, bool embedded) {
    const QByteArray raw = (embedded ? QByteArrayLiteral("e:") : QByteArrayLiteral("f:")) + path.toUtf8();
    const QString hex = QString::fromLatin1(QCryptographicHash::hash(raw, QCryptographicHash::Sha1).toHex());
    return cacheDir + u'/' + hex.left(2) + u'/' + hex + QStringLiteral(".jpg");
}

QImage decodeSource(const QString& path, bool embedded, const QSize& wanted) {
    if (embedded) {
        if (auto bytes = audio::readEmbeddedPicture(std::filesystem::path(path.toStdWString()))) {
            QByteArray data(reinterpret_cast<const char*>(bytes->data()),
                            static_cast<qsizetype>(bytes->size()));
            QBuffer buffer(&data);
            buffer.open(QIODevice::ReadOnly);
            QImageReader reader(&buffer);
            return decodeCropped(reader, wanted);
        }
        return {};
    }
    QImageReader reader(path);
    return decodeCropped(reader, wanted);
}

} // namespace

struct CoverCache {
    QMutex mutex;
    QCache<QString, QImage> memory{kMemoryCacheBytes};
    QString diskDir;

    explicit CoverCache(QString dir)
        : diskDir(std::move(dir)) {}

    bool lookup(const QString& key, QImage& out) {
        const QMutexLocker lock(&mutex);
        if (const QImage* hit = memory.object(key)) {
            out = *hit;
            return true;
        }
        return false;
    }

    void insert(const QString& key, const QImage& image) {
        if (image.isNull()) {
            return;
        }
        const qsizetype cost = std::max<qsizetype>(1, image.sizeInBytes());
        if (cost > kMemoryCacheBytes / 4) {
            return; // don't evict hundreds of thumbnails for one giant Now Playing cover
        }
        const QMutexLocker lock(&mutex);
        memory.insert(key, new QImage(image), cost);
    }
};

namespace {

QImage loadWithDiskCache(const QString& path, bool embedded, const QSize& wanted, int radius,
                         const QString& diskDir) {
    const bool useDiskThumb = !diskDir.isEmpty() && wanted.isValid() && !wanted.isEmpty() &&
                              wanted.width() <= kDiskThumbMaxEdge && wanted.height() <= kDiskThumbMaxEdge &&
                              wanted.width() == wanted.height();

    if (!useDiskThumb) {
        return rounded(decodeSource(path, embedded, wanted), radius);
    }

    const QString thumbFile = diskThumbPath(diskDir, path, embedded);
    if (QFile::exists(thumbFile)) {
        QImageReader reader(thumbFile, "jpeg");
        QImage cached = decodeCropped(reader, wanted);
        if (!cached.isNull()) {
            return rounded(cached, radius);
        }
    }

    // Decode at up to kDiskThumbMaxEdge so one cached thumbnail serves both list rows (54-72 px)
    // and album/artist grid cards (160-240 px) cleanly.
    const int edge = std::max(wanted.width(), kDiskThumbMaxEdge);
    QImage master = decodeSource(path, embedded, QSize(edge, edge));
    if (master.isNull()) {
        return {};
    }

    if (!master.hasAlphaChannel()) {
        QDir().mkpath(QFileInfo(thumbFile).absolutePath());
        QSaveFile out(thumbFile);
        if (out.open(QIODevice::WriteOnly)) {
            if (master.save(&out, "JPG", kDiskThumbJpegQuality)) {
                out.commit();
            }
        }
    }

    QImage scaled = master.size() == wanted
                        ? master
                        : master.scaled(wanted, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    return rounded(scaled, radius);
}

bool isNeteaseMirrorHost(const QString& hostLower) {
    return hostLower.size() == 16 && hostLower.startsWith(QLatin1String("p")) && hostLower.at(1) >= u'1' &&
           hostLower.at(1) <= u'8' && hostLower.endsWith(QLatin1String(".music.126.net"));
}

QString canonicalRemoteCoverKey(const QUrl& url) {
    QUrl norm = url;
    const QString host = norm.host().toLower();
    if (isNeteaseMirrorHost(host)) {
        norm.setScheme(QStringLiteral("https"));
        norm.setHost(QStringLiteral("p1.music.126.net"));
    }
    return norm.toString();
}

QString remoteCoverFileForUrl(const QString& remoteDir, const QString& urlStr) {
    const QByteArray hash =
        QCryptographicHash::hash(urlStr.toUtf8(), QCryptographicHash::Sha256).toHex().left(24);
    return QDir(remoteDir).filePath(QString::fromLatin1(hash) + QStringLiteral(".img"));
}

QImage loadRemoteWithDiskCache(const QString& remoteUrl, const QSize& wanted, int radius,
                               const QString& diskDir, const std::atomic_bool& cancelled) {
    if (cancelled.load(std::memory_order_acquire)) {
        return {};
    }
    const QUrl url(remoteUrl.trimmed());
    if (!url.isValid() || (url.scheme() != QLatin1String("http") && url.scheme() != QLatin1String("https"))) {
        return {};
    }

    const QString hostLower = url.host().toLower();
    const bool neteaseMirror = isNeteaseMirrorHost(hostLower);
    QString cacheFile;
    QString remoteDir;
    if (!diskDir.isEmpty()) {
        remoteDir = QDir(QFileInfo(diskDir).dir()).filePath(QStringLiteral("remote_covers"));
        const QString canonicalKey = canonicalRemoteCoverKey(url);
        cacheFile = remoteCoverFileForUrl(remoteDir, canonicalKey);

        // Probe canonical cache file first, then legacy exact/mirror hashes so existing cached
        // NetEase covers survive p1..p4 CDN host rotation with 0 network latency.
        QStringList probeFiles{cacheFile};
        const QString exactFile = remoteCoverFileForUrl(remoteDir, url.toString());
        if (exactFile != cacheFile) {
            probeFiles.append(exactFile);
        }
        if (neteaseMirror) {
            for (int m = 1; m <= 4; ++m) {
                QUrl mirrorUrl = url;
                mirrorUrl.setScheme(QStringLiteral("https"));
                mirrorUrl.setHost(QStringLiteral("p%1.music.126.net").arg(m));
                const QString mf = remoteCoverFileForUrl(remoteDir, mirrorUrl.toString());
                if (!probeFiles.contains(mf)) {
                    probeFiles.append(mf);
                }
            }
        }
        for (const QString& candidate : probeFiles) {
            if (!QFile::exists(candidate)) {
                continue;
            }
            QImageReader reader(candidate);
            QImage cached = decodeCropped(reader, wanted);
            if (!cached.isNull()) {
                QFile touchFile(candidate);
                if (touchFile.open(QIODevice::ReadWrite | QIODevice::ExistingOnly)) {
                    touchFile.setFileTime(QDateTime::currentDateTimeUtc(), QFileDevice::FileModificationTime);
                }
                return rounded(cached, radius);
            }
            QFile::remove(candidate);
        }
    }

    auto fetchOnce = [&](const QUrl& fetchUrl, int timeoutMs) -> QByteArray {
        if (cancelled.load(std::memory_order_acquire)) {
            return {};
        }
        QNetworkAccessManager nam;
        const QString proxyStr = currentProxyUrl();
        if (!proxyStr.isEmpty()) {
            nam.setProxy(AppSettings::parseNetworkProxy(proxyStr));
        }
        QNetworkRequest req(fetchUrl);
        req.setTransferTimeout(timeoutMs);
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
        req.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
                                     "(KHTML, like Gecko) Chrome/126.0.0.0 Safari/537.36"));
        const QString host = fetchUrl.host().toLower();
        if (host.endsWith(QLatin1String("126.net")) || host.endsWith(QLatin1String("163.com"))) {
            req.setRawHeader("Referer", "https://music.163.com/");
        } else if (host.endsWith(QLatin1String("gtimg.cn")) || host.endsWith(QLatin1String("qq.com"))) {
            req.setRawHeader("Referer", "https://y.qq.com/");
        } else if (host.endsWith(QLatin1String("kugou.com"))) {
            req.setRawHeader("Referer", "https://www.kugou.com/");
        } else if (host.endsWith(QLatin1String("hdslb.com")) ||
                   host.endsWith(QLatin1String("bilibili.com"))) {
            req.setRawHeader("Referer", "https://www.bilibili.com/");
        } else if (host.endsWith(QLatin1String("kuwo.cn"))) {
            req.setRawHeader("Referer", "https://www.kuwo.cn/");
        }

        QNetworkReply* reply = nam.get(req);
        QEventLoop loop;
        QTimer cancelPoll;
        cancelPoll.setInterval(50);
        QObject::connect(&cancelPoll, &QTimer::timeout, reply, [&cancelled, reply] {
            if (cancelled.load(std::memory_order_acquire)) {
                reply->abort();
            }
        });
        QTimer hardTimeout;
        hardTimeout.setSingleShot(true);
        QObject::connect(&hardTimeout, &QTimer::timeout, reply, &QNetworkReply::abort);
        QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        cancelPoll.start();
        hardTimeout.start(timeoutMs + 500);
        if (!reply->isFinished()) {
            loop.exec();
        }
        cancelPoll.stop();

        const bool ok =
            reply->error() == QNetworkReply::NoError && !cancelled.load(std::memory_order_acquire);
        static constexpr qint64 kMaxCoverBytes = 8 * 1024 * 1024;
        const QByteArray bytes = ok ? reply->read(kMaxCoverBytes) : QByteArray();
        const bool truncated = ok && !reply->atEnd();
        reply->deleteLater();
        if (bytes.isEmpty() || truncated) {
            return {};
        }
        return bytes;
    };

    QByteArray bytes = fetchOnce(url, 8000);
    if (bytes.isEmpty() && !cancelled.load(std::memory_order_acquire)) {
        // Automatic 1-shot retry for transient CDN resets / bursts; rotate NetEase mirror if applicable.
        QUrl retryUrl = url;
        if (neteaseMirror) {
            retryUrl.setScheme(QStringLiteral("https"));
            retryUrl.setHost(hostLower == QLatin1String("p1.music.126.net")
                                 ? QStringLiteral("p2.music.126.net")
                                 : QStringLiteral("p1.music.126.net"));
        }
        QEventLoop pauseLoop;
        QTimer::singleShot(150, &pauseLoop, &QEventLoop::quit);
        pauseLoop.exec();
        bytes = fetchOnce(retryUrl, 12000);
    }
    if (bytes.isEmpty()) {
        return {};
    }

    // Validate & decode BEFORE persisting to disk so HTML/JSON error pages can never poison cache.
    QBuffer buf;
    buf.setData(bytes);
    buf.open(QIODevice::ReadOnly);
    QImageReader reader(&buf);
    const QImage decoded = decodeCropped(reader, wanted);
    if (decoded.isNull()) {
        return {};
    }

    if (!cacheFile.isEmpty()) {
        static QMutex s_coverWriteMutex;
        static std::atomic<int> s_coverWriteCount{0};
        QMutexLocker writeLock(&s_coverWriteMutex);
        if (!QFile::exists(cacheFile)) {
            QDir().mkpath(QFileInfo(cacheFile).absolutePath());
            QSaveFile out(cacheFile);
            if (out.open(QIODevice::WriteOnly)) {
                if (out.write(bytes) == bytes.size() && out.commit()) {
                    if ((s_coverWriteCount.fetch_add(1, std::memory_order_relaxed) & 31) == 0) {
                        static constexpr qint64 kMaxRemoteCoverCacheBytes = 256LL * 1024 * 1024;
                        pruneRemoteCoversIfNeeded(remoteDir, kMaxRemoteCoverCacheBytes);
                    }
                }
            }
        }
    }

    return rounded(decoded, radius);
}

class CoverResponse
    : public QQuickImageResponse
    , public QRunnable {
public:
    /// Immediate memory-cache hit constructor (no worker thread needed).
    explicit CoverResponse(QImage readyImage)
        : m_image(std::move(readyImage)) {
        setAutoDelete(false);
        QMetaObject::invokeMethod(this, [this] { finishOnce(); }, Qt::QueuedConnection);
    }

    /// Async worker constructor.
    CoverResponse(QString id, QSize requestedSize, QThreadPool* pool, std::shared_ptr<CoverCache> cache)
        : m_id(std::move(id))
        , m_size(requestedSize)
        , m_pool(pool)
        , m_cache(std::move(cache)) {
        setAutoDelete(false);
    }

    [[nodiscard]] QQuickTextureFactory* textureFactory() const override {
        return m_image.isNull() ? nullptr : QQuickTextureFactory::textureFactoryForImage(m_image);
    }

    [[nodiscard]] QString errorString() const override {
        if (!m_image.isNull()) {
            return {};
        }
        return m_error.isEmpty() ? QStringLiteral("Cover unavailable") : m_error;
    }

    void cancel() override {
        m_cancelled.store(true, std::memory_order_release);
        m_error = QStringLiteral("Cover request cancelled");
        if (m_pool != nullptr && m_pool->tryTake(this)) {
            // Pulled out of the queue before any worker ran it: complete right away so Qt frees it.
            QMetaObject::invokeMethod(this, [this] { finishOnce(); }, Qt::QueuedConnection);
        }
    }

    void run() override {
        if (m_cancelled.load(std::memory_order_acquire)) {
            finishOnce();
            return;
        }
        // "<kind>:<payload>[/r<radius in pixels> | /rc]"
        // Kinds: "e:" (embedded audio tag), "f:" (local image file),
        // "u:" (Base64Url(encodeURIComponent(url)) or raw/percent-encoded remote HTTP/HTTPS URL).
        QString id = m_id;
        int radius = 0;
        if (const qsizetype slash = id.lastIndexOf(u'/');
            slash >= 0 && slash + 2 <= id.size() && id.at(slash + 1) == u'r') {
            const QString tail = id.mid(slash + 2);
            if (tail == QLatin1String("c")) {
                radius = -1; // exact circle
                id.truncate(slash);
            } else {
                bool ok = false;
                const int parsed = tail.toInt(&ok);
                if (ok) {
                    radius = parsed;
                    id.truncate(slash);
                }
            }
        }
        QImage result;
        if (id.startsWith(QStringLiteral("u:"))) {
            const QString payload = id.mid(2);
            QString remoteUrl;
            if (payload.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) ||
                payload.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
                remoteUrl = payload;
            } else if (payload.startsWith(QLatin1String("http%3A"), Qt::CaseInsensitive) ||
                       payload.startsWith(QLatin1String("https%3A"), Qt::CaseInsensitive)) {
                remoteUrl = QUrl::fromPercentEncoding(payload.toUtf8());
            } else {
                const QByteArray decoded = QByteArray::fromBase64(
                    payload.toLatin1(), QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
                const QString decodedStr = QString::fromUtf8(decoded);
                if (decodedStr.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) ||
                    decodedStr.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
                    remoteUrl = decodedStr;
                } else {
                    remoteUrl = QUrl::fromPercentEncoding(decoded);
                }
            }
            result = loadRemoteWithDiskCache(remoteUrl, m_size, radius,
                                             m_cache ? m_cache->diskDir : QString(), m_cancelled);
        } else {
            const bool embedded = id.startsWith(QStringLiteral("e:"));
            const QString path = QString::fromUtf8(QByteArray::fromBase64(
                id.mid(2).toLatin1(), QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
            result =
                loadWithDiskCache(path, embedded, m_size, radius, m_cache ? m_cache->diskDir : QString());
        }
        if (!m_cancelled.load(std::memory_order_acquire)) {
            if (m_cache && !result.isNull()) {
                m_cache->insert(memoryKey(m_id, m_size), result);
            } else if (result.isNull()) {
                m_error = QStringLiteral("Cover load failed");
            }
            m_image = std::move(result);
        }
        finishOnce();
    }

private:
    void finishOnce() {
        if (!m_finished.exchange(true, std::memory_order_acq_rel)) {
            emit finished();
        }
    }

    QString m_id;
    QSize m_size;
    QThreadPool* m_pool = nullptr;
    std::shared_ptr<CoverCache> m_cache;
    QImage m_image;
    QString m_error;
    std::atomic_bool m_cancelled{false};
    std::atomic_bool m_finished{false};
};

} // namespace

QImage CoverImageProvider::load(const QString& path, bool embedded, QSize size, int radius) {
    return rounded(decodeSource(path, embedded, size), radius);
}

void CoverImageProvider::setDiskCacheDirForTests(const QString& dir) {
    const QMutexLocker lock(&testDirMutex());
    testDiskCacheDir() = dir;
}

void CoverImageProvider::setNetworkProxyUrl(const QString& proxyUrl) {
    const QMutexLocker lock(&proxyUrlMutex());
    sharedProxyUrl() = proxyUrl.trimmed();
}

CoverImageProvider::CoverImageProvider()
    : m_cache(std::make_shared<CoverCache>(resolveDiskCacheDir())) {
    const int threads = std::clamp(QThread::idealThreadCount() / 2, 2, 4);
    m_pool.setMaxThreadCount(threads);
    m_pool.setThreadPriority(QThread::LowPriority); // never compete with HighPriority audio threads
}

CoverImageProvider::~CoverImageProvider() {
    m_pool.clear();
    m_pool.waitForDone();
}

QQuickImageResponse* CoverImageProvider::requestImageResponse(const QString& id, const QSize& requestedSize) {
    QImage hit;
    if (m_cache && m_cache->lookup(memoryKey(id, requestedSize), hit)) {
        return new CoverResponse(std::move(hit));
    }
    auto* response = new CoverResponse(id, requestedSize, &m_pool, m_cache);
    // LIFO scheduling: higher priority runs first, so the rows currently on screen preempt stale
    // rows that scrolled past milliseconds ago.
    const int priority = m_nextPriority.fetch_add(1, std::memory_order_relaxed) & 0x3fffffff;
    m_pool.start(response, priority);
    return response;
}

} // namespace opus::ui
