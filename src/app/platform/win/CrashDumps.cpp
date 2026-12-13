// SPDX-License-Identifier: GPL-3.0-or-later
#include "../CrashDumps.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>

#include <cwchar>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// dbghelp.h needs windows.h first.
#include <dbghelp.h>

namespace opus::app::platform {

namespace {

constexpr int kDumpsKept = 5;

// Fixed storage: the filter runs in a process that has just crashed, so it must not allocate.
wchar_t g_directory[MAX_PATH] = {};

LONG WINAPI writeDump(EXCEPTION_POINTERS* exception) {
    SYSTEMTIME t{};
    GetLocalTime(&t);
    wchar_t path[MAX_PATH + 64] = {};
    swprintf_s(path, L"%ls\\opus-%04u%02u%02u-%02u%02u%02u.dmp", g_directory, t.wYear, t.wMonth, t.wDay,
               t.wHour, t.wMinute, t.wSecond);
    const HANDLE file =
        CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION info{GetCurrentThreadId(), exception, FALSE};
        // Stacks of every thread plus the memory they point at: enough to read a crash, a few MB.
        const auto type =
            static_cast<MINIDUMP_TYPE>(MiniDumpWithIndirectlyReferencedMemory | MiniDumpScanMemory);
        MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file, type, &info, nullptr, nullptr);
        CloseHandle(file);
    }
    return EXCEPTION_CONTINUE_SEARCH; // the system's error reporting still runs
}

} // namespace

void installCrashDumps(const QString& directory) {
    if (!QDir().mkpath(directory)) {
        return;
    }
    const QDir dir(directory);
    const QFileInfoList dumps =
        dir.entryInfoList({QStringLiteral("opus-*.dmp")}, QDir::Files, QDir::Time); // newest first
    for (qsizetype i = kDumpsKept; i < dumps.size(); ++i) {
        QFile::remove(dumps[i].absoluteFilePath());
    }
    const std::wstring native = QDir::toNativeSeparators(dir.absolutePath()).toStdWString();
    if (native.size() + 32 >= MAX_PATH) {
        return; // too long for the fixed buffer: no dumps rather than a truncated path
    }
    wcsncpy_s(g_directory, native.c_str(), _TRUNCATE);
    SetUnhandledExceptionFilter(writeDump);
}

} // namespace opus::app::platform
