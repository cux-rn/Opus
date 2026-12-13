// SPDX-License-Identifier: GPL-3.0-or-later
#include "Diagnostics.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QMutex>

namespace opus::app {

namespace {

constexpr qint64 kMaxLogBytes = 4 * 1024 * 1024;

struct LogState {
    QMutex mutex;
    QFile file;
    qint64 written = 0;
    QtMessageHandler previous = nullptr;
};

LogState& logState() {
    static LogState s;
    return s;
}

const char* levelName(QtMsgType type) {
    switch (type) {
    case QtDebugMsg:
        return "debug";
    case QtInfoMsg:
        return "info";
    case QtWarningMsg:
        return "warning";
    case QtCriticalMsg:
        return "critical";
    case QtFatalMsg:
        return "fatal";
    }
    return "?";
}

void writeMessage(QtMsgType type, const QMessageLogContext& context, const QString& message) {
    LogState& s = logState();
    // Debug output is development chatter; it stays on the console.
    if (type != QtDebugMsg) {
        QByteArray line = QDateTime::currentDateTime().toString(Qt::ISODateWithMs).toUtf8();
        line += ' ';
        line += levelName(type);
        line += ' ';
        if (context.category != nullptr && qstrcmp(context.category, "default") != 0) {
            line += context.category;
            line += ": ";
        }
        line += message.toUtf8();
        line += '\n';
        const QMutexLocker lock(&s.mutex);
        if (s.file.isOpen() && s.written + line.size() <= kMaxLogBytes) {
            s.written += s.file.write(line);
            // Warnings and errors reach the disk at once, in case a crash follows.
            if (type != QtInfoMsg) {
                s.file.flush();
            }
        }
    }
    // After the file: for QtFatalMsg the previous handler aborts the process.
    if (s.previous != nullptr) {
        s.previous(type, context, message);
    }
}

} // namespace

void installLogFile(const QString& directory) {
    LogState& s = logState();
    if (!QDir().mkpath(directory)) {
        return;
    }
    const QDir dir(directory);
    const QString current = dir.filePath(QStringLiteral("opus.log"));
    const QString previous = dir.filePath(QStringLiteral("opus.prev.log"));
    QFile::remove(previous);
    QFile::rename(current, previous);
    {
        const QMutexLocker lock(&s.mutex);
        s.file.setFileName(current);
        if (!s.file.open(QIODevice::WriteOnly | QIODevice::Text)) {
            return;
        }
    }
    s.previous = qInstallMessageHandler(writeMessage);
}

} // namespace opus::app
