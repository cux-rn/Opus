// SPDX-License-Identifier: GPL-3.0-or-later
#include "StartupProbe.h"

#include "platform/ProcessTime.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QLoggingCategory>
#include <QtCore/QTimer>
#include <QtGui/QImage>
#include <QtQuick/QQuickWindow>

Q_LOGGING_CATEGORY(lcStartup, "opus.app.startup")

namespace opus::app {

namespace {
constexpr double kFirstFrameBudgetMs = 500.0; // ARCHITECTURE §8
}

StartupProbe::StartupProbe(QQuickWindow* window, StartupOptions options, QObject* parent)
    : QObject(parent)
    , m_window(window)
    , m_options(std::move(options)) {
    // frameSwapped fires on the render thread; take the timestamp there, finish on the UI thread.
    connect(
        m_window, &QQuickWindow::frameSwapped, this,
        [this] {
            if (m_seenFirstFrame.exchange(true)) {
                return;
            }
            const double ms = platform::millisecondsSinceProcessStart();
            QMetaObject::invokeMethod(this, [this, ms] { onFirstFrame(ms); }, Qt::QueuedConnection);
        },
        Qt::DirectConnection);

    if (!m_options.capturePath.isEmpty()) {
        // Automated runs must never hang: give up if nothing was captured in time.
        QTimer::singleShot(m_options.captureDelayMs + 15000, this, [] {
            qCWarning(lcStartup) << "capture timed out";
            QCoreApplication::exit(2);
        });
    }
}

void StartupProbe::onFirstFrame(double firstFrameMs) {
    m_firstFrameMs = firstFrameMs;
    qCInfo(lcStartup).noquote() << QStringLiteral("first frame after %1 ms (budget %2 ms)")
                                       .arg(firstFrameMs, 0, 'f', 1)
                                       .arg(kFirstFrameBudgetMs, 0, 'f', 0);
    if (!m_options.reportPath.isEmpty()) {
        writeReport();
    }
    if (!m_options.capturePath.isEmpty()) {
        QTimer::singleShot(m_options.captureDelayMs, this, &StartupProbe::capture);
    }
}

void StartupProbe::writeReport() const {
    QJsonObject report{
        {QStringLiteral("mainEnteredMs"), m_options.mainEnteredMs},
        {QStringLiteral("appCreatedMs"), m_options.appCreatedMs},
        {QStringLiteral("fontsLoadedMs"), m_options.fontsLoadedMs},
        {QStringLiteral("languageReadyMs"), m_options.languageReadyMs},
        {QStringLiteral("qmlLoadedMs"), m_options.qmlLoadedMs},
        {QStringLiteral("firstFrameMs"), m_firstFrameMs},
        {QStringLiteral("renderLoop"), qEnvironmentVariable("QSG_RENDER_LOOP", QStringLiteral("default"))},
        {QStringLiteral("budgetMs"), kFirstFrameBudgetMs},
        {QStringLiteral("withinBudget"), m_firstFrameMs >= 0 && m_firstFrameMs <= kFirstFrameBudgetMs},
        {QStringLiteral("qtVersion"), QString::fromLatin1(qVersion())},
        {QStringLiteral("graphicsApi"), static_cast<int>(m_window->rendererInterface()->graphicsApi())},
    };
    QFile file(m_options.reportPath);
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        file.write(QJsonDocument(report).toJson(QJsonDocument::Indented));
    } else {
        qCWarning(lcStartup) << "cannot write report to" << m_options.reportPath;
    }
}

void StartupProbe::capture() {
    const QImage image = m_window->grabWindow();
    if (!image.save(m_options.capturePath)) {
        qCWarning(lcStartup) << "cannot save capture to" << m_options.capturePath;
    }
    QCoreApplication::quit();
}

} // namespace opus::app
