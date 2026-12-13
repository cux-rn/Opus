// SPDX-License-Identifier: GPL-3.0-or-later
#include "AppSettings.h"
#include "CoverImageProvider.h"
#include "Diagnostics.h"
#include "GamepadController.h"
#include "GlobalHotkeyBinder.h"
#include "LanguageManager.h"
#include "LibraryModel.h"
#include "ListenBrainzScrobbler.h"
#include "MediaControlsBinder.h"
#include "OverlayServer.h"
#include "PlaybackController.h"
#include "PluginManager.h"
#include "StartupProbe.h"
#include "TrayBinder.h"
#include "UserLibrary.h"
#include "WindowChromeBinder.h"
#include "platform/CrashDumps.h"
#include "platform/ProcessTime.h"

#include <QtCore/QCommandLineParser>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QStandardPaths>
#include <QtCore/QSysInfo>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtGui/QFontDatabase>
#include <QtGui/QGuiApplication>
#include <QtNetwork/QLocalServer>
#include <QtNetwork/QLocalSocket>
#include <QtQml/QQmlApplicationEngine>
#include <QtQml/QQmlExtensionPlugin>
#include <QtQuick/QQuickGraphicsConfiguration>
#include <QtQuick/QQuickWindow>

#include <memory>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

Q_IMPORT_QML_PLUGIN(Opus_DesignPlugin)
Q_IMPORT_QML_PLUGIN(Opus_AppPlugin)

namespace {

const QString kSingleInstanceServerName = QStringLiteral("OpusSingleInstance_v1");

void bringWindowToForeground(QQuickWindow* window) {
    if (window == nullptr) {
        return;
    }
    if ((window->windowStates() & Qt::WindowMinimized) != 0) {
        window->setWindowStates(window->windowStates() & ~Qt::WindowMinimized);
    }
    if (!window->isVisible()) {
        window->show();
    }
    window->raise();
    window->requestActivate();
#ifdef _WIN32
    if (const auto hwnd = reinterpret_cast<HWND>(window->winId()); hwnd != nullptr) {
        if (IsIconic(hwnd)) {
            ShowWindow(hwnd, SW_RESTORE);
        } else {
            ShowWindow(hwnd, SW_SHOW);
        }
        BringWindowToTop(hwnd);
        SetForegroundWindow(hwnd);
    }
#endif
}

/// The files and folders named on the command line ("Open with Opus", drag onto the icon), as
/// absolute paths; arguments that do not exist are dropped.
QStringList filesFromArguments(const QStringList& arguments) {
    QStringList files;
    for (const QString& argument : arguments) {
        if (const QFileInfo info(argument); info.exists()) {
            files.append(info.absoluteFilePath());
        }
    }
    return files;
}

/// Single-instance message: "ACTIVATE", then one "OPEN\t<path>" line per file to play.
QStringList filesFromMessage(const QByteArray& message) {
    QStringList files;
    for (const QByteArray& line : message.split('\n')) {
        if (line.startsWith("OPEN\t")) {
            files.append(QString::fromUtf8(line.mid(5)));
        }
    }
    return files;
}

/// Plays `files` (audio files and folders) as a new queue, like a drop onto the window.
void playOpenedFiles(QQmlApplicationEngine& engine, const QStringList& files) {
    if (files.isEmpty()) {
        return;
    }
    qInfo("Opening %lld file(s) from the command line", static_cast<long long>(files.size()));
    auto* playback =
        engine.singletonInstance<opus::ui::PlaybackController*>("Opus.App", "PlaybackController");
    if (playback == nullptr) {
        return;
    }
    QList<QUrl> urls;
    for (const QString& file : files) {
        urls.append(QUrl::fromLocalFile(file));
    }
    (void)playback->playDroppedUrls(
        urls, engine.singletonInstance<opus::ui::LibraryModel*>("Opus.App", "LibraryModel"), false);
}

/// Asks the running instance to come to the front and to play `files`, if any. `attempts` > 1
/// retries every ~80 ms, for an instance that holds the mutex but may still be starting its server.
bool notifyRunningInstance(const QStringList& files, int attempts) {
    QLocalSocket sock;
    for (int attempt = 0; attempt < attempts; ++attempt) {
        sock.connectToServer(kSingleInstanceServerName, QIODevice::WriteOnly);
        if (sock.waitForConnected(250)) {
#ifdef _WIN32
            // Grant the existing Opus process permission to bring itself to the foreground.
            AllowSetForegroundWindow(ASFW_ANY);
#endif
            QByteArray message("ACTIVATE\n");
            for (const QString& file : files) {
                message += "OPEN\t" + file.toUtf8() + '\n';
            }
            sock.write(message);
            sock.flush();
            sock.waitForBytesWritten(300);
            sock.disconnectFromServer();
            return true;
        }
        if (attempt + 1 < attempts) {
            QThread::msleep(80);
        }
    }
    return false;
}

void loadBundledFonts() {
    const QDir fonts(QStringLiteral(":/fonts"));
    const QStringList files =
        fonts.entryList({QStringLiteral("*.ttf"), QStringLiteral("*.otf")}, QDir::Files);
    for (const QString& file : files) {
        QFontDatabase::addApplicationFont(fonts.filePath(file));
    }
}

} // namespace

int main(int argc, char* argv[]) {
    const double mainEnteredMs = opus::app::platform::millisecondsSinceProcessStart();
    QGuiApplication app(argc, argv);
    const double appCreatedMs = opus::app::platform::millisecondsSinceProcessStart();
    // No organization name: data lives directly in %APPDATA%\Opus and %LOCALAPPDATA%\Opus (ARCHITECTURE §6).
    QGuiApplication::setApplicationName(QStringLiteral("Opus"));
    QGuiApplication::setApplicationVersion(QStringLiteral(OPUS_VERSION));
    // For bug reports: a minidump in %LOCALAPPDATA%/Opus/logs if Opus crashes (opus.log: below).
    opus::app::platform::installCrashDumps(opus::ui::AppSettings::logDirectory());

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Opus music player"));
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption langOption(QStringLiteral("lang"),
                                        QStringLiteral("Interface language: system, en, zh_CN or ja."),
                                        QStringLiteral("code"), QStringLiteral("system"));
    const QCommandLineOption themeOption(QStringLiteral("theme"),
                                         QStringLiteral("Appearance: system, light or dark."),
                                         QStringLiteral("mode"), QStringLiteral("system"));
    const QCommandLineOption galleryOption(QStringLiteral("gallery"),
                                           QStringLiteral("Open the design gallery on start."));
    const QCommandLineOption settingsOption(QStringLiteral("settings"),
                                            QStringLiteral("Open the settings page on start."));
    const QCommandLineOption captureOption(QStringLiteral("capture"),
                                           QStringLiteral("Save a screenshot to <png> and quit."),
                                           QStringLiteral("png"));
    const QCommandLineOption captureDelayOption(
        QStringLiteral("capture-delay"),
        QStringLiteral("Milliseconds after the first frame before capturing."), QStringLiteral("ms"),
        QStringLiteral("1200"));
    const QCommandLineOption reportOption(
        QStringLiteral("report"), QStringLiteral("Write startup timings to <json>."), QStringLiteral("json"));
    const QCommandLineOption qmlOption(
        QStringLiteral("qml"),
        QStringLiteral("Developer: load <file> (a QML Window) instead of the main window."),
        QStringLiteral("file"));
    const QCommandLineOption silentOption(
        QStringLiteral("silent"),
        QStringLiteral("Developer: run the audio pipeline but send silence to the device."));
    const QCommandLineOption headlessOption(
        QStringLiteral("headless"),
        QStringLiteral("Run Opus as a headless playback core with the HTTP remote/library/room server."));
    parser.addOptions({langOption, themeOption, galleryOption, settingsOption, captureOption,
                       captureDelayOption, reportOption, qmlOption, silentOption, headlessOption});
    parser.addPositionalArgument(QStringLiteral("files"), QStringLiteral("Audio files or folders to play."),
                                 QStringLiteral("[files...]"));
    parser.process(app);
    opus::ui::PlaybackController::setSilentOutput(parser.isSet(silentOption));
    const QStringList openedFiles = filesFromArguments(parser.positionalArguments());

    if (parser.isSet(headlessOption)) {
        (void)opus::ui::AppSettings::initStartup({}, {});
        opus::ui::PluginManager::preloadEnabledContainerPlugins();
        opus::ui::AppSettings appSettings;
        opus::ui::LibraryModel libraryModel;
        libraryModel.notifyFirstFrameRendered();
        opus::ui::PlaybackController playback;
        opus::ui::OverlayServer server(&playback, nullptr, &appSettings);
        server.setLibraryModel(&libraryModel);
        if (!server.isRunning()) {
            server.start(static_cast<std::uint16_t>(appSettings.obsOverlayPort()),
                         appSettings.obsOverlayLan(), appSettings.remotePin());
        }
        qInfo("Opus headless core listening at %s (remote: /remote, room: /room)", qPrintable(server.url()));
        return QGuiApplication::exec();
    }

    // Single-instance guard for normal desktop launches: if Opus is already running in this user
    // session, raise and focus the existing window instead of opening a second copy.
    const bool enforceSingleInstance =
        !parser.isSet(captureOption) && !parser.isSet(qmlOption) && !parser.isSet(galleryOption);
    std::unique_ptr<QLocalServer> singleInstanceServer;
#ifdef _WIN32
    HANDLE singleInstanceMutex = nullptr;
    struct MutexGuard {
        HANDLE* handle = nullptr;
        ~MutexGuard() {
            if (handle != nullptr && *handle != nullptr) {
                CloseHandle(*handle);
                *handle = nullptr;
            }
        }
    } mutexGuard{&singleInstanceMutex};
#endif
    if (enforceSingleInstance) {
        bool alreadyRunning = false;
#ifdef _WIN32
        singleInstanceMutex = CreateMutexW(nullptr, FALSE, L"Local\\OpusMusicPlayerSingleInstance_v1");
        if (singleInstanceMutex != nullptr && GetLastError() == ERROR_ALREADY_EXISTS) {
            alreadyRunning = true;
        }
#endif
        if (alreadyRunning) {
            (void)notifyRunningInstance(openedFiles, 4);
            return 0;
        }
        // Fallback probe in case a previous instance created the IPC socket without holding our mutex.
        // One attempt: with no server it fails at once, and retrying (with its 80 ms sleeps) cost
        // every normal start ~0.24 s.
        if (notifyRunningInstance(openedFiles, 1)) {
            return 0;
        }
        QLocalServer::removeServer(kSingleInstanceServerName);
        singleInstanceServer = std::make_unique<QLocalServer>();
        singleInstanceServer->setSocketOptions(QLocalServer::UserAccessOption);
        (void)singleInstanceServer->listen(kSingleInstanceServerName);

        // %LOCALAPPDATA%/Opus/logs/opus.log, for bug reports. Only the one running instance writes
        // it (a second launch must not rotate the file under it), and developer runs (--capture,
        // --qml, --gallery) leave the user's log alone.
        opus::app::installLogFile(opus::ui::AppSettings::logDirectory());
        qInfo("Opus %s (Qt %s, %s)", OPUS_VERSION, qVersion(), qPrintable(QSysInfo::prettyProductName()));
    }

    loadBundledFonts();
    const double fontsLoadedMs = opus::app::platform::millisecondsSinceProcessStart();
    const QString startupLanguage =
        opus::ui::AppSettings::initStartup(parser.isSet(themeOption) ? parser.value(themeOption) : QString(),
                                           parser.isSet(langOption) ? parser.value(langOption) : QString());
    opus::ui::LanguageManager::applyStartupLanguage(startupLanguage);
    const double languageReadyMs = opus::app::platform::millisecondsSinceProcessStart();

    QQmlApplicationEngine engine;
    engine.addImageProvider(QStringLiteral("cover"), new opus::ui::CoverImageProvider); // engine owns it
    QObject::connect(&engine, &QQmlEngine::quit, &app, &QCoreApplication::quit);
    QObject::connect(&engine, &QQmlEngine::exit, &app, &QCoreApplication::exit);
    QObject::connect(
        &engine, &QQmlApplicationEngine::objectCreationFailed, &app, [] { QCoreApplication::exit(1); },
        Qt::QueuedConnection);
    if (parser.isSet(qmlOption)) {
        engine.load(QUrl::fromLocalFile(parser.value(qmlOption)));
    } else {
        QVariantMap properties{{QStringLiteral("showGallery"), parser.isSet(galleryOption)}};
        if (parser.isSet(settingsOption)) {
            properties.insert(QStringLiteral("page"), QStringLiteral("settings"));
        }
        engine.setInitialProperties(properties);
        engine.loadFromModule("Opus.App", "Main");
    }
    const double qmlLoadedMs = opus::app::platform::millisecondsSinceProcessStart();

    auto* window = engine.rootObjects().isEmpty()
                       ? nullptr
                       : qobject_cast<QQuickWindow*>(engine.rootObjects().constFirst());
    if (window == nullptr) {
        return 1;
    }

    if (singleInstanceServer) {
        QObject::connect(singleInstanceServer.get(), &QLocalServer::newConnection, window,
                         [server = singleInstanceServer.get(), window, &engine] {
                             while (QLocalSocket* client = server->nextPendingConnection()) {
                                 // The sender writes its whole message and then disconnects: read
                                 // it once the connection has closed, not as soon as it opens.
                                 const auto handle = [client, window, &engine] {
                                     const QStringList files = filesFromMessage(client->readAll());
                                     client->deleteLater();
                                     bringWindowToForeground(window);
                                     playOpenedFiles(engine, files);
                                 };
                                 if (client->state() == QLocalSocket::UnconnectedState) {
                                     handle();
                                 } else {
                                     QObject::connect(client, &QLocalSocket::disconnected, window, handle);
                                 }
                             }
                         });
    }

    // Persist compiled graphics pipelines so later starts skip shader compilation.
    const QString cacheDir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (QDir().mkpath(cacheDir)) {
        const QString pipelineCache = cacheDir + QStringLiteral("/pipeline.cache");
        QQuickGraphicsConfiguration graphics = window->graphicsConfiguration();
        if (QFile::exists(pipelineCache)) {
            graphics.setPipelineCacheLoadFile(pipelineCache);
        }
        graphics.setPipelineCacheSaveFile(pipelineCache);
        window->setGraphicsConfiguration(graphics);
    }

    opus::app::WindowChromeBinder chrome(window);
    if (auto* appSettings = engine.singletonInstance<opus::ui::AppSettings*>("Opus.App", "AppSettings");
        appSettings != nullptr) {
        appSettings->registerWindowFramePacer(window);
    }
    auto* playback =
        engine.singletonInstance<opus::ui::PlaybackController*>("Opus.App", "PlaybackController");
    if (!parser.isSet(qmlOption)) {
        auto* libraryModel = engine.singletonInstance<opus::ui::LibraryModel*>("Opus.App", "LibraryModel");
        if (playback != nullptr && libraryModel != nullptr) {
            playback->setCompanionLibrary(libraryModel);
        }
        if (libraryModel != nullptr) {
            QObject::connect(
                window, &QQuickWindow::frameSwapped, window,
                [window, libraryModel, &engine, openedFiles] {
                    QTimer::singleShot(0, window, [libraryModel, &engine, openedFiles] {
                        opus::ui::PluginManager::preloadEnabledContainerPlugins();
                        libraryModel->notifyFirstFrameRendered();
                        // Files from "Open with Opus": played after the first frame, so opening
                        // one costs no startup time (container plugins are loaded just above).
                        playOpenedFiles(engine, openedFiles);
                    });
                },
                Qt::SingleShotConnection);
        }
    }
    opus::app::MediaControlsBinder mediaControls(window, playback);
    std::unique_ptr<opus::app::TrayBinder> trayBinder;
    std::unique_ptr<opus::app::GlobalHotkeyBinder> hotkeyBinder;
    std::unique_ptr<opus::ui::GamepadController> gamepadController;
    std::unique_ptr<opus::ui::OverlayServer> overlayServer;
    std::unique_ptr<opus::ui::ListenBrainzScrobbler> scrobbler;
    if (!parser.isSet(captureOption)) {
        // Defer non-visual host integrations until right after the first frame is presented so
        // system tray, global hotkeys, XInput, HTTP overlay, and LyricsModel never delay Frame 1.
        QObject::connect(
            window, &QQuickWindow::frameSwapped, window,
            [window, &engine, playback, &trayBinder, &hotkeyBinder, &gamepadController, &overlayServer,
             &scrobbler] {
                QTimer::singleShot(
                    0, window,
                    [window, &engine, playback, &trayBinder, &hotkeyBinder, &gamepadController,
                     &overlayServer, &scrobbler] {
                        auto* appSettings =
                            engine.singletonInstance<opus::ui::AppSettings*>("Opus.App", "AppSettings");
                        trayBinder = std::make_unique<opus::app::TrayBinder>(
                            window, playback, appSettings,
                            engine.singletonInstance<opus::ui::LanguageManager*>("Opus.App",
                                                                                 "LanguageManager"));
                        hotkeyBinder = std::make_unique<opus::app::GlobalHotkeyBinder>(playback, appSettings);
                        gamepadController =
                            std::make_unique<opus::ui::GamepadController>(window, playback, appSettings);
                        overlayServer = std::make_unique<opus::ui::OverlayServer>(
                            playback, engine.singletonInstance<QObject*>("Opus.App", "LyricsModel"),
                            appSettings);
                        overlayServer->setLibraryModel(
                            engine.singletonInstance<opus::ui::LibraryModel*>("Opus.App", "LibraryModel"));
                        if (auto* plugins = engine.singletonInstance<opus::ui::PluginManager*>(
                                "Opus.App", "PluginManager")) {
                            plugins->attachHost(
                                playback,
                                engine.singletonInstance<opus::ui::LibraryModel*>("Opus.App", "LibraryModel"),
                                appSettings,
                                engine.singletonInstance<opus::ui::UserLibrary*>("Opus.App", "UserLibrary"),
                                engine.singletonInstance<QObject*>("Opus.App", "LyricsModel"));
                        }
                        scrobbler = std::make_unique<opus::ui::ListenBrainzScrobbler>(playback, appSettings);
                    });
            },
            Qt::SingleShotConnection);
    }
    opus::app::StartupProbe probe(window, {.capturePath = parser.value(captureOption),
                                           .captureDelayMs = parser.value(captureDelayOption).toInt(),
                                           .reportPath = parser.value(reportOption),
                                           .mainEnteredMs = mainEnteredMs,
                                           .appCreatedMs = appCreatedMs,
                                           .fontsLoadedMs = fontsLoadedMs,
                                           .languageReadyMs = languageReadyMs,
                                           .qmlLoadedMs = qmlLoadedMs});
    window->show();
    return QGuiApplication::exec();
}
