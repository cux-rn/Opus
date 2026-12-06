// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtCore/QThreadPool>
#include <QtQuick/QQuickAsyncImageProvider>

#include <atomic>
#include <memory>

namespace opus::ui {

struct CoverCache;

/// "image://cover/<id>": artwork for lists and the player bar, decoded off the UI thread and
/// scaled at decode time (an osu! background is often 1920 × 1080; a list row needs 72 × 72).
///
/// Designed for instant scrubbing across 10,000+ songs:
/// - Implements QQuickImageResponse::cancel() + tryTake() so scrolled-past rows never stall the pool.
/// - Schedules requests LIFO (newest visible rows preempt stale queued ones).
/// - Two-tier thumbnail cache: 24 MB in-memory LRU (instant hits) + sharded disk thumbnail cache.
class CoverImageProvider : public QQuickAsyncImageProvider {
public:
    CoverImageProvider();
    ~CoverImageProvider() override;

    QQuickImageResponse* requestImageResponse(const QString& id, const QSize& requestedSize) override;

    /// Decodes a cover the same way, outside QML (e.g. for the system media controls).
    /// [thread: worker] — reads the disk.
    [[nodiscard]] static QImage load(const QString& path, bool embedded, QSize size, int radius = 0);

    /// Redirects disk thumbnail cache for unit tests (pass empty to restore default).
    static void setDiskCacheDirForTests(const QString& dir);

    /// Sets the global HTTP/SOCKS5 proxy URL used for remote cover downloads (thread-safe).
    static void setNetworkProxyUrl(const QString& proxyUrl);

private:
    std::shared_ptr<CoverCache> m_cache;
    QThreadPool m_pool;
    std::atomic<int> m_nextPriority{1};
};

} // namespace opus::ui
