// SPDX-License-Identifier: GPL-3.0-or-later
#include "CoverImageProvider.h"

#include "opus/audio/Tags.h"

#include <QtCore/QBuffer>
#include <QtCore/QCache>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QMetaObject>
#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>
#include <QtCore/QRunnable>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>
#include <QtCore/QThread>
#include <QtGui/QImageReader>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>

#include <algorithm>
#include <atomic>
#include <filesystem>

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
QImage rounded(const QImage& image, int radius) {
    if (radius <= 0 || image.isNull()) {
        return image;
    }
    QImage out(image.size(), QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    QPainter painter(&out);
    painter.setRenderHint(QPainter::Antialiasing);
    QPainterPath clip;
    clip.addRoundedRect(QRectF(out.rect()), radius, radius);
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

    void cancel() override {
        m_cancelled.store(true, std::memory_order_release);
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
        // "<kind>:<base64url path>[/r<radius in pixels>]"
        QString id = m_id;
        int radius = 0;
        if (const qsizetype slash = id.indexOf(u'/'); slash >= 0) {
            radius = id.mid(slash + 2).toInt();
            id.truncate(slash);
        }
        const bool embedded = id.startsWith(QStringLiteral("e:"));
        const QString path = QString::fromUtf8(QByteArray::fromBase64(
            id.mid(2).toLatin1(), QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));

        QImage result =
            loadWithDiskCache(path, embedded, m_size, radius, m_cache ? m_cache->diskDir : QString());
        if (!m_cancelled.load(std::memory_order_acquire)) {
            if (m_cache && !result.isNull()) {
                m_cache->insert(memoryKey(m_id, m_size), result);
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
