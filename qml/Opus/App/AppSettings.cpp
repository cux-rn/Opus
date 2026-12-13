// SPDX-License-Identifier: GPL-3.0-or-later
#include "AppSettings.h"

#include "CoverImageProvider.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRandomGenerator>
#include <QtCore/QSet>
#include <QtCore/QSettings>
#include <QtCore/QStandardPaths>
#include <QtCore/QSysInfo>
#include <QtGui/QClipboard>
#include <QtGui/QColor>
#include <QtGui/QDesktopServices>
#include <QtGui/QGuiApplication>
#include <QtGui/QKeySequence>
#include <QtGui/QScreen>
#include <QtGui/QWindow>
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QNetworkInterface>
#include <QtQuick/QQuickWindow>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
#endif

namespace opus::ui {

namespace {

struct SettingsState {
    QString theme = QStringLiteral("system");
    QString accentTheme = QStringLiteral("crimson");
    QString customThemeName;
    QString customAccent;
    QString customBgWindow;
    QString customSurfaceSidebar;
    QString customSurfaceContent;
    QString customBackdropPath;
    double customBackdropOpacity = 0.18;
    QString testFilePath;
    QString testThemesDir;
    bool compactList = false;
    bool showRemainingTime = true;
    bool closeToTray = false;
    bool askOnClose = true;
    int playlistPageSize = 100;
    bool reducedEffects = false;
    int targetFps = 0; // 0 = Native VSync (follow monitor), 120, 60, or 30
    bool showFolderCategories = true;
    QStringList enabledBuiltinCategories = {QStringLiteral("lossless"), QStringLiteral("unheard")};
    QVariantList customSongCategories;
    bool micaBackdrop = true;
    bool globalHotkeys = true;
    bool gamepadControl = true;
    bool obsOverlayEnabled = false;
    bool obsOverlayLan = false;
    int obsOverlayPort = 47290;
    QString remotePin;
    bool listenBrainzEnabled = false;
    QString listenBrainzToken;
    QString listenBrainzServerUrl = QStringLiteral("https://api.listenbrainz.org");
    QString networkProxyUrl;
    int streamCacheMaxMb = 512;
    bool onlineSourceLrclib = true;
    bool onlineSourceMusicBrainz = true;
    bool onlineSourceItunes = true;
    bool onlineSourceWikipedia = true;
    bool onlineSourcePlugins = true;
    bool onlineAutoFetchLyrics = false;
    bool onlineAutoFetchCover = false;
    QHash<QString, QString> customShortcuts;
    QString lyricsStyle = QStringLiteral("immersive");
    double lyricsFontScale = 1.0;
    bool nowPlayingLyricsOpen = true;
    bool showLyricsTranslation = true;
    bool showRomajiLyrics = false;
    bool romajiAligned = true;
    QString coverStyle = QStringLiteral("square");
    QVariantList diskCoverStyles;
    QVariantList extensionCoverStyles;
    double orbStageScale = 1.0;
    double orbSpectrumScale = 1.0;
    double orbBeatIntensity = 1.0;
    bool orbBeatSync = true;
    double orbRotationSpeed = 1.0;
    double orbOuterRingSpeed = 1.0;
    int orbOuterRingDirection = -1;
    double orbInnerRingSpeed = 1.0;
    int orbInnerRingDirection = 1;
    double orbCoverRotationSpeed = 0.0;
    int orbCoverRotationDirection = 1;
    double vinylRotationSpeed = 1.0;
    int vinylRotationDirection = 1;
    double visualSaturation = 1.0;
    int orbBarCount = 64;
    int beatVisualOffsetMs = 0;
    bool orbShowArcs = true;
    bool orbShowPeaks = true;
    bool orbShowParticles = true;
    bool orbShowRipple = true;
    bool orbShowChartNotes = true;
    double orbChartScrollSpeed = 22.0;
    double orbChartOpacity = 0.62;
    bool orbOrbitalLyrics = true;
    int orbLyricsDirection = -1;
    double orbLyricsDriftSpeed = 1.0;
    double orbLyricsRadius = 2.02;
    double orbLyricsFontScale = 1.0;
    double orbLyricsPitch = 8.5;
    double orbLyricsRoll = 0.0;
    double orbLyricsFloat = 1.0;
    double orbLyricsOpacity = 0.78;
    double orbLyricsBackOpacity = 0.34;
    double orbLyricsGlow = 1.0;
    bool orbLyricsShowRails = true;
    QString kiaiLightStyle = QStringLiteral("side");
    double kiaiLightIntensity = 1.0;
    QString kiaiBurstStyle = QStringLiteral("stars");
    bool kiaiBubblesEnabled = true;
    bool crossSourceCompanion = true;
    bool desktopLyricsOpen = false;
    bool desktopLyricsLocked = false;
    int desktopLyricsFontSize = 28;
    int desktopLyricsX = -1;
    int desktopLyricsY = -1;
    bool miniPlayerOpen = false;
    int miniPlayerX = -1;
    int miniPlayerY = -1;
};

SettingsState& state() {
    static SettingsState s;
    return s;
}

QString settingsFile() {
    const SettingsState& s = state();
    if (!s.testFilePath.isEmpty()) {
        return s.testFilePath;
    }
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) +
           QStringLiteral("/settings.ini");
}

QString resolveThemesDir() {
    const SettingsState& s = state();
    if (!s.testThemesDir.isEmpty()) {
        return s.testThemesDir;
    }
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/themes");
}

QVariantList scanDiskCoverStyles() {
    QVariantList out;
    const QString rootPath = resolveThemesDir();
    const QDir rootDir(rootPath);
    if (!rootDir.exists()) {
        return out;
    }
    const QFileInfoList subdirs = rootDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    QSet<QString> seenIds;
    for (const QFileInfo& sub : subdirs) {
        const QDir themeDir(sub.absoluteFilePath());
        const QString canonDir = themeDir.canonicalPath();
        if (canonDir.isEmpty()) {
            continue;
        }
        QFile mf(themeDir.filePath(QStringLiteral("manifest.json")));
        if (!mf.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QJsonDocument doc = QJsonDocument::fromJson(mf.read(128 * 1024));
        if (!doc.isObject()) {
            continue;
        }
        const QJsonObject obj = doc.object();
        const QString id = obj.value(QStringLiteral("id")).toString().trimmed();
        if (id.isEmpty() || id == QLatin1String("square") || id == QLatin1String("orb") ||
            id == QLatin1String("vinyl") || id == QLatin1String("prism") || seenIds.contains(id)) {
            continue;
        }
        const QString entryRel =
            obj.value(QStringLiteral("entry")).toString(QStringLiteral("Theme.qml")).trimmed();
        if (entryRel.isEmpty() || !entryRel.endsWith(QLatin1String(".qml"), Qt::CaseInsensitive)) {
            continue;
        }
        const QFileInfo entryFi(themeDir.filePath(entryRel));
        const QString canonEntry = entryFi.canonicalFilePath();
        // Security: strictly confine entry QML inside the theme's own directory (blocks `../` traversal).
        if (!entryFi.exists() || !entryFi.isFile() || !canonEntry.startsWith(canonDir + QLatin1Char('/'))) {
            continue;
        }
        seenIds.insert(id);
        const QString name = obj.value(QStringLiteral("name")).toString().trimmed();
        const QString desc = obj.value(QStringLiteral("description")).toString().trimmed();
        const QString author = obj.value(QStringLiteral("author")).toString().trimmed();
        const QString version = obj.value(QStringLiteral("version")).toString().trimmed();
        out.append(QVariantMap{{QStringLiteral("id"), id},
                               {QStringLiteral("name"), name.isEmpty() ? id : name},
                               {QStringLiteral("description"), desc},
                               {QStringLiteral("author"), author},
                               {QStringLiteral("version"), version},
                               {QStringLiteral("source"), QStringLiteral("theme-pack")},
                               {QStringLiteral("builtIn"), false},
                               {QStringLiteral("qmlSource"), QUrl::fromLocalFile(canonEntry).toString()}});
    }
    return out;
}

QString normalizeTheme(const QString& mode) {
    if (mode == QLatin1String("light") || mode == QLatin1String("dark")) {
        return mode;
    }
    return QStringLiteral("system");
}

QString normalizeAccentTheme(const QString& accent) {
    if (accent == QLatin1String("ocean") || accent == QLatin1String("violet") ||
        accent == QLatin1String("emerald") || accent == QLatin1String("amber") ||
        accent == QLatin1String("graphite") || accent == QLatin1String("cover")) {
        return accent;
    }
    return QStringLiteral("crimson");
}

QString normalizeLanguage(const QString& code) {
    if (code == QLatin1String("en") || code == QLatin1String("zh_CN") || code == QLatin1String("ja")) {
        return code;
    }
    return QStringLiteral("system");
}

std::atomic<int> g_targetFps{0};

class WindowFramePacer final : public QObject {
public:
    explicit WindowFramePacer(QQuickWindow* window)
        : QObject(window) {
#ifdef _WIN32
        m_wakeEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        m_waitTimer =
            CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
#endif
        QObject::connect(
            window, &QQuickWindow::frameSwapped, this, [this] { onFrameSwapped(); }, Qt::DirectConnection);
        QObject::connect(
            window, &QQuickWindow::sceneGraphInvalidated, this, [this] { stopAndWake(); },
            Qt::DirectConnection);
        QObject::connect(window, &QObject::destroyed, this, [this] { stopAndWake(); }, Qt::DirectConnection);
    }

    ~WindowFramePacer() override {
        stopAndWake();
#ifdef _WIN32
        if (m_waitTimer != nullptr) {
            CloseHandle(m_waitTimer);
            m_waitTimer = nullptr;
        }
        if (m_wakeEvent != nullptr) {
            CloseHandle(m_wakeEvent);
            m_wakeEvent = nullptr;
        }
#endif
    }

    void wake() {
        m_resetTiming.store(true, std::memory_order_release);
#ifdef _WIN32
        if (m_wakeEvent != nullptr) {
            SetEvent(m_wakeEvent);
        }
#endif
        {
            std::lock_guard<std::mutex> lk(m_mutex);
        }
        m_cv.notify_all();
    }

    void stopAndWake() {
        m_stopping.store(true, std::memory_order_release);
        wake();
    }

private:
    void onFrameSwapped() {
        const int fps = g_targetFps.load(std::memory_order_acquire);
        if (fps <= 0 || m_stopping.load(std::memory_order_acquire)) {
            m_hasLastSwap = false;
            return;
        }

        const auto now = std::chrono::steady_clock::now();
        const auto period = std::chrono::microseconds(AppSettings::framePacerIntervalUs(fps));
        if (period.count() <= 0) {
            m_hasLastSwap = false;
            return;
        }

        if (m_resetTiming.exchange(false, std::memory_order_acq_rel) || !m_hasLastSwap ||
            (now - m_lastSwap) >= period * 2) {
            // Isolated UI interaction after idle (or mode change): return immediately with 0 ms delay.
            m_hasLastSwap = true;
            m_lastSwap = now;
            m_nextTarget = now;
            return;
        }

        m_lastSwap = now;
        m_nextTarget += period;
        if (m_nextTarget < now) {
            m_nextTarget = now;
        }

        // Wake ~1.5 ms before the target VSync boundary so sync + render finishes on time.
        constexpr auto kHeadroom = std::chrono::microseconds(1500);
        const auto wakeAt = m_nextTarget - kHeadroom;
        if (wakeAt <= now) {
            return;
        }
        const auto waitUs = std::min(std::chrono::duration_cast<std::chrono::microseconds>(wakeAt - now),
                                     std::chrono::microseconds(35'000));
        if (waitUs.count() <= 200) {
            return;
        }

#ifdef _WIN32
        if (m_waitTimer != nullptr && m_wakeEvent != nullptr) {
            ResetEvent(m_wakeEvent);
            if (m_stopping.load(std::memory_order_acquire) ||
                g_targetFps.load(std::memory_order_acquire) != fps) {
                return;
            }
            LARGE_INTEGER dueTime{};
            // Negative value = relative interval in 100-nanosecond units.
            dueTime.QuadPart = -static_cast<LONGLONG>(waitUs.count()) * 10LL;
            if (SetWaitableTimerEx(m_waitTimer, &dueTime, 0, nullptr, nullptr, nullptr, 0)) {
                HANDLE handles[2] = {m_wakeEvent, m_waitTimer};
                const DWORD timeoutMs = static_cast<DWORD>((waitUs.count() / 1000) + 10);
                WaitForMultipleObjects(2, handles, FALSE, timeoutMs);
                return;
            }
        }
#endif
        std::unique_lock<std::mutex> lk(m_mutex);
        m_cv.wait_for(lk, waitUs, [this, fps] {
            return m_stopping.load(std::memory_order_acquire) ||
                   g_targetFps.load(std::memory_order_acquire) != fps;
        });
    }

    std::atomic<bool> m_stopping{false};
    std::atomic<bool> m_resetTiming{false};
    bool m_hasLastSwap = false;
    std::chrono::steady_clock::time_point m_lastSwap{};
    std::chrono::steady_clock::time_point m_nextTarget{};
    std::mutex m_mutex;
    std::condition_variable m_cv;
#ifdef _WIN32
    HANDLE m_wakeEvent = nullptr;
    HANDLE m_waitTimer = nullptr;
#endif
};

const QHash<QString, QString>& defaultShortcuts() {
    static const QHash<QString, QString> kDefaults = {
        {QStringLiteral("playPause"), QStringLiteral("Space")},
        {QStringLiteral("nextTrack"), QStringLiteral("Ctrl+Right")},
        {QStringLiteral("previousTrack"), QStringLiteral("Ctrl+Left")},
        {QStringLiteral("seekForward"), QStringLiteral("Shift+Right")},
        {QStringLiteral("seekBackward"), QStringLiteral("Shift+Left")},
        {QStringLiteral("volumeUp"), QStringLiteral("Ctrl+Up")},
        {QStringLiteral("volumeDown"), QStringLiteral("Ctrl+Down")},
        {QStringLiteral("toggleMute"), QStringLiteral("Ctrl+M")},
        {QStringLiteral("speedUp"), QStringLiteral("Ctrl+]")},
        {QStringLiteral("speedDown"), QStringLiteral("Ctrl+[")},
        {QStringLiteral("speedReset"), QStringLiteral("Ctrl+0")},
        {QStringLiteral("commandPalette"), QStringLiteral("Ctrl+K")},
        {QStringLiteral("nowPlaying"), QStringLiteral("Ctrl+L")},
        {QStringLiteral("toggleFullScreen"), QStringLiteral("F11")},
        {QStringLiteral("queue"), QStringLiteral("Ctrl+Q")},
        {QStringLiteral("locateTrack"), QStringLiteral("Ctrl+G")},
        {QStringLiteral("focusSearch"), QStringLiteral("Ctrl+F")},
        {QStringLiteral("openSettings"), QStringLiteral("Ctrl+,")},
        {QStringLiteral("desktopLyrics"), QStringLiteral("Ctrl+Shift+L")},
        {QStringLiteral("miniPlayer"), QStringLiteral("Ctrl+Shift+M")},
        {QStringLiteral("shortcuts"), QStringLiteral("Ctrl+/")},
    };
    return kDefaults;
}

} // namespace

AppSettings::AppSettings(QObject* parent)
    : QObject(parent) {}

QString AppSettings::initStartup(const QString& cliTheme, const QString& cliLanguage) {
    QString theme = cliTheme;
    QString language = cliLanguage;
    const QSettings settings(settingsFile(), QSettings::IniFormat);
    if (theme.isEmpty()) {
        theme = settings.value(QStringLiteral("ui/theme"), QStringLiteral("system")).toString();
    }
    if (language.isEmpty()) {
        language = settings.value(QStringLiteral("ui/language"), QStringLiteral("system")).toString();
    }
    SettingsState& s = state();
    s.theme = normalizeTheme(theme);
    s.accentTheme = normalizeAccentTheme(
        settings.value(QStringLiteral("ui/accentTheme"), QStringLiteral("crimson")).toString());
    auto validHex = [](const QString& raw) -> QString {
        const QString t = raw.trimmed();
        const QColor c(t);
        return (!t.isEmpty() && c.isValid()) ? c.name(QColor::HexRgb) : QString();
    };
    s.customThemeName = settings.value(QStringLiteral("ui/customThemeName")).toString().trimmed();
    s.customAccent = validHex(settings.value(QStringLiteral("ui/customThemeAccent")).toString());
    s.customBgWindow = validHex(settings.value(QStringLiteral("ui/customThemeBgWindow")).toString());
    s.customSurfaceSidebar =
        validHex(settings.value(QStringLiteral("ui/customThemeSurfaceSidebar")).toString());
    s.customSurfaceContent =
        validHex(settings.value(QStringLiteral("ui/customThemeSurfaceContent")).toString());
    s.customBackdropPath = settings.value(QStringLiteral("ui/customBackdropPath")).toString().trimmed();
    s.customBackdropOpacity =
        std::clamp(settings.value(QStringLiteral("ui/customBackdropOpacity"), 0.18).toDouble(), 0.05, 0.55);
    s.compactList = settings.value(QStringLiteral("ui/compactList"), false).toBool();
    s.showRemainingTime = settings.value(QStringLiteral("ui/showRemainingTime"), true).toBool();
    s.closeToTray = settings.value(QStringLiteral("ui/closeToTray"), false).toBool();
    s.askOnClose = settings.value(QStringLiteral("ui/askOnClose"), true).toBool();
    s.playlistPageSize =
        normalizePlaylistPageSize(settings.value(QStringLiteral("ui/playlistPageSize"), 100).toInt());
    s.reducedEffects = settings.value(QStringLiteral("ui/reducedEffects"), false).toBool();
    s.targetFps = normalizeTargetFps(settings.value(QStringLiteral("ui/targetFps"), 0).toInt());
    g_targetFps.store(s.targetFps, std::memory_order_release);
    s.showFolderCategories = settings.value(QStringLiteral("library/showFolderCategories"), true).toBool();
    if (settings.contains(QStringLiteral("library/enabledBuiltinCategories"))) {
        const QStringList rawBuiltins =
            settings.value(QStringLiteral("library/enabledBuiltinCategories")).toStringList();
        QStringList cleanBuiltins;
        static const QSet<QString> kValidBuiltins = {
            QStringLiteral("lossless"), QStringLiteral("unheard"), QStringLiteral("topRated"),
            QStringLiteral("highBpm"),  QStringLiteral("visuals"),
        };
        for (const QString& id : rawBuiltins) {
            const QString trimmed = id.trimmed();
            if (kValidBuiltins.contains(trimmed) && !cleanBuiltins.contains(trimmed)) {
                cleanBuiltins.append(trimmed);
            }
        }
        s.enabledBuiltinCategories = cleanBuiltins;
    } else {
        s.enabledBuiltinCategories = {QStringLiteral("lossless"), QStringLiteral("unheard")};
    }
    s.customSongCategories.clear();
    const QByteArray rawCats =
        settings.value(QStringLiteral("library/customSongCategories")).toString().toUtf8();
    if (!rawCats.isEmpty()) {
        const QJsonDocument doc = QJsonDocument::fromJson(rawCats);
        if (doc.isArray()) {
            const QJsonArray arr = doc.array();
            for (const QJsonValue& val : arr) {
                const QJsonObject obj = val.toObject();
                const QString id = obj.value(QStringLiteral("id")).toString().trimmed();
                const QString name = obj.value(QStringLiteral("name")).toString().trimmed();
                const QString query = obj.value(QStringLiteral("query")).toString().trimmed();
                if (!id.isEmpty() && !name.isEmpty() && !query.isEmpty()) {
                    s.customSongCategories.append(QVariantMap{
                        {QStringLiteral("id"), id},
                        {QStringLiteral("name"), name},
                        {QStringLiteral("query"), query},
                    });
                }
            }
        }
    }
    s.micaBackdrop = settings.value(QStringLiteral("ui/micaBackdrop"), true).toBool();
    s.globalHotkeys = settings.value(QStringLiteral("ui/globalHotkeys"), true).toBool();
    s.gamepadControl = settings.value(QStringLiteral("ui/gamepadControl"), true).toBool();
    s.obsOverlayEnabled = settings.value(QStringLiteral("ui/obsOverlayEnabled"), false).toBool();
    s.obsOverlayLan = settings.value(QStringLiteral("ui/obsOverlayLan"), false).toBool();
    s.obsOverlayPort =
        std::clamp(settings.value(QStringLiteral("ui/obsOverlayPort"), 47290).toInt(), 1024, 65535);
    s.listenBrainzEnabled = settings.value(QStringLiteral("net/listenBrainzEnabled"), false).toBool();
    s.listenBrainzToken = settings.value(QStringLiteral("net/listenBrainzToken")).toString().trimmed();
    const QString rawLbUrl = settings
                                 .value(QStringLiteral("net/listenBrainzServerUrl"),
                                        QStringLiteral("https://api.listenbrainz.org"))
                                 .toString()
                                 .trimmed();
    s.listenBrainzServerUrl = rawLbUrl.isEmpty() ? QStringLiteral("https://api.listenbrainz.org") : rawLbUrl;
    s.networkProxyUrl = settings.value(QStringLiteral("net/proxyUrl")).toString().trimmed();
    CoverImageProvider::setNetworkProxyUrl(s.networkProxyUrl);
    s.streamCacheMaxMb =
        std::clamp(settings.value(QStringLiteral("online/streamCacheMaxMb"), 512).toInt(), 0, 4096);
    s.onlineSourceLrclib = settings.value(QStringLiteral("online/sourceLrclib"), true).toBool();
    s.onlineSourceMusicBrainz = settings.value(QStringLiteral("online/sourceMusicBrainz"), true).toBool();
    s.onlineSourceItunes = settings.value(QStringLiteral("online/sourceItunes"), true).toBool();
    s.onlineSourceWikipedia = settings.value(QStringLiteral("online/sourceWikipedia"), true).toBool();
    s.onlineSourcePlugins = settings.value(QStringLiteral("online/sourcePlugins"), true).toBool();
    s.onlineAutoFetchLyrics = settings.value(QStringLiteral("online/autoFetchLyrics"), false).toBool();
    s.onlineAutoFetchCover = settings.value(QStringLiteral("online/autoFetchCover"), false).toBool();
    s.customShortcuts.clear();
    const auto& defs = defaultShortcuts();
    for (auto it = defs.cbegin(); it != defs.cend(); ++it) {
        const QString saved = settings.value(QStringLiteral("shortcuts/") + it.key()).toString().trimmed();
        if (!saved.isEmpty()) {
            const QKeySequence seq = QKeySequence::fromString(saved, QKeySequence::PortableText);
            if (!seq.isEmpty()) {
                s.customShortcuts.insert(it.key(), seq.toString(QKeySequence::PortableText));
            }
        }
    }
    const QString rawStyle =
        settings.value(QStringLiteral("ui/lyricsStyle"), QStringLiteral("immersive")).toString();
    s.lyricsStyle = (rawStyle == QLatin1String("centered") || rawStyle == QLatin1String("compact"))
                        ? rawStyle
                        : QStringLiteral("immersive");
    s.lyricsFontScale =
        std::clamp(settings.value(QStringLiteral("ui/lyricsFontScale"), 1.0).toDouble(), 0.75, 1.50);
    s.nowPlayingLyricsOpen = settings.value(QStringLiteral("ui/nowPlayingLyricsOpen"), true).toBool();
    s.showLyricsTranslation = settings.value(QStringLiteral("ui/showLyricsTranslation"), true).toBool();
    s.showRomajiLyrics = settings.value(QStringLiteral("ui/showRomajiLyrics"), false).toBool();
    s.romajiAligned = settings.value(QStringLiteral("ui/romajiAligned"), true).toBool();
    const QString rawCover =
        settings.value(QStringLiteral("ui/coverStyle"), QStringLiteral("square")).toString().trimmed();
    s.coverStyle = rawCover.isEmpty() ? QStringLiteral("square") : rawCover;
    s.orbStageScale =
        std::clamp(settings.value(QStringLiteral("visuals/orbStageScale"), 1.0).toDouble(), 0.60, 1.40);
    s.orbSpectrumScale =
        std::clamp(settings.value(QStringLiteral("visuals/orbSpectrumScale"), 1.0).toDouble(), 0.50, 1.60);
    s.orbBeatIntensity =
        std::clamp(settings.value(QStringLiteral("visuals/orbBeatIntensity"), 1.0).toDouble(), 0.0, 1.60);
    s.orbBeatSync = settings.value(QStringLiteral("visuals/orbBeatSync"), true).toBool();
    s.orbRotationSpeed =
        std::clamp(settings.value(QStringLiteral("visuals/orbRotationSpeed"), 1.0).toDouble(), 0.0, 2.50);
    s.orbOuterRingSpeed =
        std::clamp(settings.value(QStringLiteral("visuals/orbOuterRingSpeed"), s.orbRotationSpeed).toDouble(),
                   0.0, 2.50);
    s.orbOuterRingDirection =
        settings.value(QStringLiteral("visuals/orbOuterRingDirection"), -1).toInt() >= 0 ? 1 : -1;
    s.orbInnerRingSpeed =
        std::clamp(settings.value(QStringLiteral("visuals/orbInnerRingSpeed"), s.orbRotationSpeed).toDouble(),
                   0.0, 2.50);
    s.orbInnerRingDirection =
        settings.value(QStringLiteral("visuals/orbInnerRingDirection"), 1).toInt() < 0 ? -1 : 1;
    s.orbCoverRotationSpeed = std::clamp(
        settings.value(QStringLiteral("visuals/orbCoverRotationSpeed"), 0.0).toDouble(), 0.0, 2.50);
    s.orbCoverRotationDirection =
        settings.value(QStringLiteral("visuals/orbCoverRotationDirection"), 1).toInt() < 0 ? -1 : 1;
    s.vinylRotationSpeed = std::clamp(
        settings.value(QStringLiteral("visuals/vinylRotationSpeed"), s.orbRotationSpeed).toDouble(), 0.0,
        2.50);
    s.vinylRotationDirection =
        settings.value(QStringLiteral("visuals/vinylRotationDirection"), 1).toInt() < 0 ? -1 : 1;
    s.visualSaturation =
        std::clamp(settings.value(QStringLiteral("visuals/visualSaturation"), 1.0).toDouble(), 0.30, 1.80);
    const int rawBars = settings.value(QStringLiteral("visuals/orbBarCount"), 64).toInt();
    s.orbBarCount = (rawBars == 32 || rawBars == 48 || rawBars == 64 || rawBars == 96) ? rawBars : 64;
    s.beatVisualOffsetMs =
        std::clamp(settings.value(QStringLiteral("visuals/beatVisualOffsetMs"), 0).toInt(), -150, 150);
    s.orbShowArcs = settings.value(QStringLiteral("visuals/orbShowArcs"), true).toBool();
    s.orbShowPeaks = settings.value(QStringLiteral("visuals/orbShowPeaks"), true).toBool();
    s.orbShowParticles = settings.value(QStringLiteral("visuals/orbShowParticles"), true).toBool();
    s.orbShowRipple = settings.value(QStringLiteral("visuals/orbShowRipple"), true).toBool();
    s.orbShowChartNotes = settings.value(QStringLiteral("visuals/orbShowChartNotes"), true).toBool();
    s.orbChartScrollSpeed = std::clamp(
        settings.value(QStringLiteral("visuals/orbChartScrollSpeed"), 22.0).toDouble(), 10.0, 40.0);
    s.orbChartOpacity =
        std::clamp(settings.value(QStringLiteral("visuals/orbChartOpacity"), 0.62).toDouble(), 0.20, 0.95);
    s.orbOrbitalLyrics = settings.value(QStringLiteral("visuals/orbOrbitalLyrics"), true).toBool();
    const int rawLyrDir = settings.value(QStringLiteral("visuals/orbLyricsDirection"), -1).toInt();
    s.orbLyricsDirection = rawLyrDir < 0 ? -1 : (rawLyrDir > 0 ? 1 : 0);
    s.orbLyricsDriftSpeed =
        std::clamp(settings.value(QStringLiteral("visuals/orbLyricsDriftSpeed"), 1.0).toDouble(), 0.0, 2.50);
    s.orbLyricsRadius =
        std::clamp(settings.value(QStringLiteral("visuals/orbLyricsRadius"), 2.02).toDouble(), 1.35, 2.80);
    s.orbLyricsFontScale =
        std::clamp(settings.value(QStringLiteral("visuals/orbLyricsFontScale"), 1.0).toDouble(), 0.65, 1.60);
    s.orbLyricsPitch =
        std::clamp(settings.value(QStringLiteral("visuals/orbLyricsPitch"), 8.5).toDouble(), -35.0, 35.0);
    s.orbLyricsRoll =
        std::clamp(settings.value(QStringLiteral("visuals/orbLyricsRoll"), 0.0).toDouble(), -35.0, 35.0);
    s.orbLyricsFloat =
        std::clamp(settings.value(QStringLiteral("visuals/orbLyricsFloat"), 1.0).toDouble(), 0.0, 2.00);
    s.orbLyricsOpacity =
        std::clamp(settings.value(QStringLiteral("visuals/orbLyricsOpacity"), 0.78).toDouble(), 0.25, 1.00);
    s.orbLyricsBackOpacity = std::clamp(
        settings.value(QStringLiteral("visuals/orbLyricsBackOpacity"), 0.34).toDouble(), 0.0, 1.00);
    s.orbLyricsGlow =
        std::clamp(settings.value(QStringLiteral("visuals/orbLyricsGlow"), 1.0).toDouble(), 0.0, 2.00);
    s.orbLyricsShowRails = settings.value(QStringLiteral("visuals/orbLyricsShowRails"), true).toBool();
    {
        const QString ks = settings.value(QStringLiteral("visuals/kiaiLightStyle"), QStringLiteral("side"))
                               .toString()
                               .trimmed()
                               .toLower();
        s.kiaiLightStyle = (ks == QLatin1String("side") || ks == QLatin1String("aurora") ||
                            ks == QLatin1String("prism") || ks == QLatin1String("beams") ||
                            ks == QLatin1String("both") || ks == QLatin1String("off"))
                               ? ks
                               : QStringLiteral("side");
    }
    s.kiaiLightIntensity =
        std::clamp(settings.value(QStringLiteral("visuals/kiaiLightIntensity"), 1.0).toDouble(), 0.30, 1.60);
    s.kiaiBubblesEnabled = settings.value(QStringLiteral("visuals/kiaiBubblesEnabled"), true).toBool();
    {
        const QString defBurst = s.kiaiBubblesEnabled ? QStringLiteral("stars") : QStringLiteral("off");
        const QString kb = settings.value(QStringLiteral("visuals/kiaiBurstStyle"), defBurst)
                               .toString()
                               .trimmed()
                               .toLower();
        s.kiaiBurstStyle = (kb == QLatin1String("stars") || kb == QLatin1String("nova") ||
                            kb == QLatin1String("motes") || kb == QLatin1String("off"))
                               ? kb
                               : defBurst;
        s.kiaiBubblesEnabled = (s.kiaiBurstStyle != QLatin1String("off"));
    }
    s.crossSourceCompanion = settings.value(QStringLiteral("library/crossSourceCompanion"), true).toBool();
    s.desktopLyricsFontSize =
        std::clamp(settings.value(QStringLiteral("desktopLyrics/fontSize"), 28).toInt(), 18, 48);
    s.desktopLyricsX = settings.value(QStringLiteral("desktopLyrics/x"), -1).toInt();
    s.desktopLyricsY = settings.value(QStringLiteral("desktopLyrics/y"), -1).toInt();
    s.desktopLyricsLocked = false;
    s.desktopLyricsOpen = false;
    s.miniPlayerX = settings.value(QStringLiteral("miniPlayer/x"), -1).toInt();
    s.miniPlayerY = settings.value(QStringLiteral("miniPlayer/y"), -1).toInt();
    s.miniPlayerOpen = false;
    s.diskCoverStyles = scanDiskCoverStyles();
    return normalizeLanguage(language);
}

void AppSettings::saveLanguage(const QString& code) {
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("ui/language"), normalizeLanguage(code));
    settings.sync();
}

QString AppSettings::filePath() {
    return settingsFile();
}

void AppSettings::setFilePathForTests(const QString& path) {
    SettingsState& s = state();
    s.testFilePath = path;
    s.theme = QStringLiteral("system");
    s.accentTheme = QStringLiteral("crimson");
    s.customThemeName.clear();
    s.customAccent.clear();
    s.customBgWindow.clear();
    s.customSurfaceSidebar.clear();
    s.customSurfaceContent.clear();
    s.customBackdropPath.clear();
    s.customBackdropOpacity = 0.18;
    s.compactList = false;
    s.closeToTray = false;
    s.askOnClose = true;
    s.playlistPageSize = 100;
    s.reducedEffects = false;
    s.targetFps = 0;
    g_targetFps.store(0, std::memory_order_release);
    s.showFolderCategories = true;
    s.enabledBuiltinCategories = {QStringLiteral("lossless"), QStringLiteral("unheard")};
    s.customSongCategories.clear();
    s.micaBackdrop = true;
    s.globalHotkeys = true;
    s.gamepadControl = true;
    s.obsOverlayEnabled = false;
    s.obsOverlayLan = false;
    s.obsOverlayPort = 47290;
    s.listenBrainzEnabled = false;
    s.listenBrainzToken.clear();
    s.listenBrainzServerUrl = QStringLiteral("https://api.listenbrainz.org");
    s.networkProxyUrl.clear();
    CoverImageProvider::setNetworkProxyUrl({});
    s.streamCacheMaxMb = 512;
    s.onlineSourceLrclib = true;
    s.onlineSourceMusicBrainz = true;
    s.onlineSourceItunes = true;
    s.onlineSourceWikipedia = true;
    s.onlineSourcePlugins = true;
    s.onlineAutoFetchLyrics = false;
    s.onlineAutoFetchCover = false;
    s.customShortcuts.clear();
    s.lyricsStyle = QStringLiteral("immersive");
    s.lyricsFontScale = 1.0;
    s.nowPlayingLyricsOpen = true;
    s.showLyricsTranslation = true;
    s.showRomajiLyrics = false;
    s.romajiAligned = true;
    s.coverStyle = QStringLiteral("square");
    s.diskCoverStyles.clear();
    s.extensionCoverStyles.clear();
    s.orbStageScale = 1.0;
    s.orbSpectrumScale = 1.0;
    s.orbBeatIntensity = 1.0;
    s.orbBeatSync = true;
    s.orbRotationSpeed = 1.0;
    s.orbOuterRingSpeed = 1.0;
    s.orbOuterRingDirection = -1;
    s.orbInnerRingSpeed = 1.0;
    s.orbInnerRingDirection = 1;
    s.orbCoverRotationSpeed = 0.0;
    s.orbCoverRotationDirection = 1;
    s.vinylRotationSpeed = 1.0;
    s.vinylRotationDirection = 1;
    s.visualSaturation = 1.0;
    s.orbBarCount = 64;
    s.beatVisualOffsetMs = 0;
    s.orbShowArcs = true;
    s.orbShowPeaks = true;
    s.orbShowParticles = true;
    s.orbShowRipple = true;
    s.orbShowChartNotes = true;
    s.orbChartScrollSpeed = 22.0;
    s.orbChartOpacity = 0.62;
    s.orbOrbitalLyrics = true;
    s.orbLyricsDirection = -1;
    s.orbLyricsDriftSpeed = 1.0;
    s.orbLyricsRadius = 2.02;
    s.orbLyricsFontScale = 1.0;
    s.orbLyricsPitch = 8.5;
    s.orbLyricsRoll = 0.0;
    s.orbLyricsFloat = 1.0;
    s.orbLyricsOpacity = 0.78;
    s.orbLyricsBackOpacity = 0.34;
    s.orbLyricsGlow = 1.0;
    s.orbLyricsShowRails = true;
    s.kiaiLightStyle = QStringLiteral("side");
    s.kiaiLightIntensity = 1.0;
    s.kiaiBurstStyle = QStringLiteral("stars");
    s.kiaiBubblesEnabled = true;
    s.crossSourceCompanion = true;
    s.desktopLyricsOpen = false;
    s.desktopLyricsLocked = false;
    s.desktopLyricsFontSize = 28;
    s.desktopLyricsX = -1;
    s.desktopLyricsY = -1;
    s.miniPlayerOpen = false;
    s.miniPlayerX = -1;
    s.miniPlayerY = -1;
}

void AppSettings::setThemesDirForTests(const QString& dirPath) {
    state().testThemesDir = dirPath;
    state().diskCoverStyles = scanDiskCoverStyles();
}

QString AppSettings::theme() const {
    return state().theme;
}

void AppSettings::setTheme(const QString& mode) {
    const QString normalized = normalizeTheme(mode);
    if (normalized == state().theme) {
        return;
    }
    state().theme = normalized;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("ui/theme"), normalized);
    settings.sync();
    emit themeChanged();
}

QString AppSettings::accentTheme() const {
    return state().accentTheme;
}

void AppSettings::setAccentTheme(const QString& accent) {
    const QString normalized = normalizeAccentTheme(accent);
    if (normalized == state().accentTheme) {
        return;
    }
    state().accentTheme = normalized;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("ui/accentTheme"), normalized);
    settings.sync();
    emit accentThemeChanged();
}

QString AppSettings::customBackdropPath() const {
    return state().customBackdropPath;
}

void AppSettings::setCustomBackdropPath(const QString& path) {
    const QString cleaned = path.trimmed().isEmpty() ? QString() : QDir::fromNativeSeparators(path.trimmed());
    if (cleaned == state().customBackdropPath) {
        return;
    }
    state().customBackdropPath = cleaned;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("ui/customBackdropPath"), cleaned);
    settings.sync();
    emit customBackdropChanged();
}

QUrl AppSettings::customBackdropUrl() const {
    const QString& p = state().customBackdropPath;
    if (p.isEmpty() || !QFileInfo::exists(p)) {
        return {};
    }
    return QUrl::fromLocalFile(p);
}

double AppSettings::customBackdropOpacity() const {
    return state().customBackdropOpacity;
}

void AppSettings::setCustomBackdropOpacity(double opacity) {
    const double clamped = std::round(std::clamp(opacity, 0.05, 0.55) * 100.0) / 100.0;
    if (std::abs(clamped - state().customBackdropOpacity) < 1e-4) {
        return;
    }
    state().customBackdropOpacity = clamped;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("ui/customBackdropOpacity"), clamped);
    settings.sync();
    emit customBackdropChanged();
}

void AppSettings::setCustomBackdropUrl(const QUrl& url) {
    const QString local = url.isLocalFile() ? url.toLocalFile() : url.toString();
    if (!local.isEmpty()) {
        setCustomBackdropPath(local);
    }
}

void AppSettings::clearCustomBackdrop() {
    setCustomBackdropPath(QString());
}

QString AppSettings::customThemeName() const {
    return state().customThemeName;
}

QVariantMap AppSettings::customTheme() const {
    const SettingsState& s = state();
    return QVariantMap{{QStringLiteral("name"), s.customThemeName},
                       {QStringLiteral("accent"), s.customAccent},
                       {QStringLiteral("bgWindow"), s.customBgWindow},
                       {QStringLiteral("surfaceSidebar"), s.customSurfaceSidebar},
                       {QStringLiteral("surfaceContent"), s.customSurfaceContent}};
}

bool AppSettings::importCustomThemeJson(const QUrl& fileUrl) {
    const QString local = fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString();
    QFile file(local);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isObject()) {
        return false;
    }
    const QJsonObject obj = doc.object();
    auto parseHex = [&obj](const QString& key) -> QString {
        const QString raw = obj.value(key).toString().trimmed();
        const QColor c(raw);
        return (!raw.isEmpty() && c.isValid()) ? c.name(QColor::HexRgb) : QString();
    };
    const QString accent = parseHex(QStringLiteral("accent"));
    const QString bgWindow = parseHex(QStringLiteral("bgWindow"));
    const QString sidebar = parseHex(QStringLiteral("surfaceSidebar"));
    const QString content = parseHex(QStringLiteral("surfaceContent"));
    if (accent.isEmpty() && bgWindow.isEmpty() && sidebar.isEmpty() && content.isEmpty()) {
        return false;
    }
    QString name = obj.value(QStringLiteral("name")).toString().trimmed();
    if (name.isEmpty()) {
        name = QFileInfo(local).completeBaseName();
    }
    SettingsState& s = state();
    s.customThemeName = name;
    s.customAccent = accent;
    s.customBgWindow = bgWindow;
    s.customSurfaceSidebar = sidebar;
    s.customSurfaceContent = content;

    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("ui/customThemeName"), s.customThemeName);
    settings.setValue(QStringLiteral("ui/customThemeAccent"), s.customAccent);
    settings.setValue(QStringLiteral("ui/customThemeBgWindow"), s.customBgWindow);
    settings.setValue(QStringLiteral("ui/customThemeSurfaceSidebar"), s.customSurfaceSidebar);
    settings.setValue(QStringLiteral("ui/customThemeSurfaceContent"), s.customSurfaceContent);
    settings.sync();

    const QString mode = obj.value(QStringLiteral("mode")).toString().trimmed();
    if (mode == QLatin1String("light") || mode == QLatin1String("dark") || mode == QLatin1String("system")) {
        setTheme(mode);
    }
    emit customThemeChanged();
    return true;
}

bool AppSettings::exportCustomThemeJson(const QUrl& fileUrl, const QVariantMap& palette) const {
    const QString local = fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString();
    if (local.isEmpty()) {
        return false;
    }
    QJsonObject obj;
    obj.insert(QStringLiteral("format"), QStringLiteral("opus-theme"));
    obj.insert(QStringLiteral("version"), 1);
    const QString name =
        state().customThemeName.isEmpty() ? QStringLiteral("Opus Custom Theme") : state().customThemeName;
    obj.insert(QStringLiteral("name"), name);
    obj.insert(QStringLiteral("mode"), state().theme);
    auto writeColor = [&](const QString& key) {
        const QColor c = palette.value(key).value<QColor>();
        if (c.isValid()) {
            obj.insert(key, c.name(QColor::HexRgb));
        }
    };
    writeColor(QStringLiteral("accent"));
    writeColor(QStringLiteral("bgWindow"));
    writeColor(QStringLiteral("surfaceSidebar"));
    writeColor(QStringLiteral("surfaceContent"));

    QFile file(local);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    const QByteArray bytes = QJsonDocument(obj).toJson(QJsonDocument::Indented);
    return file.write(bytes) == bytes.size();
}

void AppSettings::clearCustomTheme() {
    SettingsState& s = state();
    if (s.customThemeName.isEmpty() && s.customAccent.isEmpty() && s.customBgWindow.isEmpty() &&
        s.customSurfaceSidebar.isEmpty() && s.customSurfaceContent.isEmpty()) {
        return;
    }
    s.customThemeName.clear();
    s.customAccent.clear();
    s.customBgWindow.clear();
    s.customSurfaceSidebar.clear();
    s.customSurfaceContent.clear();
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.remove(QStringLiteral("ui/customThemeName"));
    settings.remove(QStringLiteral("ui/customThemeAccent"));
    settings.remove(QStringLiteral("ui/customThemeBgWindow"));
    settings.remove(QStringLiteral("ui/customThemeSurfaceSidebar"));
    settings.remove(QStringLiteral("ui/customThemeSurfaceContent"));
    settings.sync();
    emit customThemeChanged();
}

bool AppSettings::compactList() const {
    return state().compactList;
}

void AppSettings::setCompactList(bool compact) {
    if (compact == state().compactList) {
        return;
    }
    state().compactList = compact;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("ui/compactList"), compact);
    settings.sync();
    emit compactListChanged();
}

bool AppSettings::showRemainingTime() const {
    return state().showRemainingTime;
}

void AppSettings::setShowRemainingTime(bool remaining) {
    if (remaining == state().showRemainingTime) {
        return;
    }
    state().showRemainingTime = remaining;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("ui/showRemainingTime"), remaining);
    settings.sync();
    emit showRemainingTimeChanged();
}

bool AppSettings::closeToTray() const {
    return state().closeToTray;
}

void AppSettings::setCloseToTray(bool enabled) {
    if (enabled == state().closeToTray) {
        return;
    }
    state().closeToTray = enabled;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("ui/closeToTray"), enabled);
    settings.sync();
    emit closeToTrayChanged();
}

bool AppSettings::askOnClose() const {
    return state().askOnClose;
}

void AppSettings::setAskOnClose(bool enabled) {
    if (enabled == state().askOnClose) {
        return;
    }
    state().askOnClose = enabled;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("ui/askOnClose"), enabled);
    settings.sync();
    emit askOnCloseChanged();
}

int AppSettings::normalizePlaylistPageSize(int pageSize) {
    switch (pageSize) {
    case 0:
    case 10:
    case 20:
    case 50:
    case 100:
    case 200:
    case 500:
        return pageSize;
    default:
        return 100;
    }
}

int AppSettings::playlistPageSize() const {
    return state().playlistPageSize;
}

void AppSettings::setPlaylistPageSize(int pageSize) {
    const int normalized = normalizePlaylistPageSize(pageSize);
    if (normalized == state().playlistPageSize) {
        return;
    }
    state().playlistPageSize = normalized;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("ui/playlistPageSize"), normalized);
    settings.sync();
    emit playlistPageSizeChanged();
}

bool AppSettings::reducedEffects() const {
    return state().reducedEffects;
}

void AppSettings::setReducedEffects(bool enabled) {
    if (enabled == state().reducedEffects) {
        return;
    }
    state().reducedEffects = enabled;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("ui/reducedEffects"), enabled);
    settings.sync();
    emit reducedEffectsChanged();
}

int AppSettings::normalizeTargetFps(int fps) {
    if (fps <= 0) {
        return 0;
    }
    if (fps <= 45) {
        return 30;
    }
    if (fps <= 90) {
        return 60;
    }
    return 120;
}

int AppSettings::framePacerIntervalUs(int fps) {
    const int normalized = normalizeTargetFps(fps);
    return normalized > 0 ? (1'000'000 / normalized) : 0;
}

int AppSettings::targetFps() const {
    return state().targetFps;
}

void AppSettings::setTargetFps(int fps) {
    const int normalized = normalizeTargetFps(fps);
    if (normalized == state().targetFps) {
        return;
    }
    state().targetFps = normalized;
    g_targetFps.store(normalized, std::memory_order_release);
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("ui/targetFps"), normalized);
    settings.sync();
    emit targetFpsChanged();
}

bool AppSettings::showFolderCategories() const {
    return state().showFolderCategories;
}

void AppSettings::setShowFolderCategories(bool enabled) {
    if (enabled == state().showFolderCategories) {
        return;
    }
    state().showFolderCategories = enabled;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("library/showFolderCategories"), enabled);
    settings.sync();
    emit songCategoriesChanged();
}

QStringList AppSettings::enabledBuiltinCategories() const {
    return state().enabledBuiltinCategories;
}

void AppSettings::setEnabledBuiltinCategories(const QStringList& ids) {
    static const QSet<QString> kValidBuiltins = {
        QStringLiteral("lossless"), QStringLiteral("unheard"), QStringLiteral("topRated"),
        QStringLiteral("highBpm"),  QStringLiteral("visuals"),
    };
    QStringList cleaned;
    for (const QString& id : ids) {
        const QString trimmed = id.trimmed();
        if (kValidBuiltins.contains(trimmed) && !cleaned.contains(trimmed)) {
            cleaned.append(trimmed);
        }
    }
    if (cleaned == state().enabledBuiltinCategories) {
        return;
    }
    state().enabledBuiltinCategories = cleaned;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("library/enabledBuiltinCategories"), cleaned);
    settings.sync();
    emit songCategoriesChanged();
}

bool AppSettings::toggleBuiltinCategory(const QString& id) {
    QStringList current = state().enabledBuiltinCategories;
    const QString trimmed = id.trimmed();
    const bool nowEnabled = !current.contains(trimmed);
    if (nowEnabled) {
        current.append(trimmed);
    } else {
        current.removeAll(trimmed);
    }
    setEnabledBuiltinCategories(current);
    return state().enabledBuiltinCategories.contains(trimmed);
}

QVariantList AppSettings::customSongCategories() const {
    return state().customSongCategories;
}

QString AppSettings::addCustomSongCategory(const QString& name, const QString& query) {
    const QString cleanName = name.trimmed();
    const QString cleanQuery = query.trimmed();
    if (cleanName.isEmpty() || cleanQuery.isEmpty()) {
        return {};
    }
    const QString id = QString::number(QRandomGenerator::global()->generate64(), 16);
    state().customSongCategories.append(QVariantMap{
        {QStringLiteral("id"), id},
        {QStringLiteral("name"), cleanName},
        {QStringLiteral("query"), cleanQuery},
    });
    QJsonArray arr;
    for (const QVariant& item : state().customSongCategories) {
        arr.append(QJsonObject::fromVariantMap(item.toMap()));
    }
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("library/customSongCategories"),
                      QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact)));
    settings.sync();
    emit songCategoriesChanged();
    return id;
}

bool AppSettings::removeCustomSongCategory(const QString& id) {
    const QString target = id.trimmed();
    if (target.isEmpty()) {
        return false;
    }
    bool removed = false;
    QVariantList next;
    for (const QVariant& item : state().customSongCategories) {
        if (item.toMap().value(QStringLiteral("id")).toString() == target) {
            removed = true;
            continue;
        }
        next.append(item);
    }
    if (!removed) {
        return false;
    }
    state().customSongCategories = next;
    QJsonArray arr;
    for (const QVariant& item : state().customSongCategories) {
        arr.append(QJsonObject::fromVariantMap(item.toMap()));
    }
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("library/customSongCategories"),
                      QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact)));
    settings.sync();
    emit songCategoriesChanged();
    return true;
}

void AppSettings::resetSongCategories() {
    state().showFolderCategories = true;
    state().enabledBuiltinCategories = {QStringLiteral("lossless"), QStringLiteral("unheard")};
    state().customSongCategories.clear();
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("library/showFolderCategories"), true);
    settings.setValue(QStringLiteral("library/enabledBuiltinCategories"), state().enabledBuiltinCategories);
    settings.remove(QStringLiteral("library/customSongCategories"));
    settings.sync();
    emit songCategoriesChanged();
}

QString AppSettings::customSongCategoryQuery(const QString& id) {
    const QString target = id.trimmed();
    for (const QVariant& item : state().customSongCategories) {
        const QVariantMap m = item.toMap();
        if (m.value(QStringLiteral("id")).toString() == target) {
            return m.value(QStringLiteral("query")).toString();
        }
    }
    return {};
}

bool AppSettings::micaBackdrop() const {
    return state().micaBackdrop;
}

void AppSettings::setMicaBackdrop(bool enabled) {
    if (enabled == state().micaBackdrop) {
        return;
    }
    state().micaBackdrop = enabled;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("ui/micaBackdrop"), enabled);
    settings.sync();
    emit micaBackdropChanged();
}

bool AppSettings::globalHotkeys() const {
    return state().globalHotkeys;
}

void AppSettings::setGlobalHotkeys(bool enabled) {
    if (enabled == state().globalHotkeys) {
        return;
    }
    state().globalHotkeys = enabled;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("ui/globalHotkeys"), enabled);
    settings.sync();
    emit globalHotkeysChanged();
}

bool AppSettings::gamepadControl() const {
    return state().gamepadControl;
}

void AppSettings::setGamepadControl(bool enabled) {
    if (enabled == state().gamepadControl) {
        return;
    }
    state().gamepadControl = enabled;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("ui/gamepadControl"), enabled);
    settings.sync();
    emit gamepadControlChanged();
}

bool AppSettings::obsOverlayEnabled() const {
    return state().obsOverlayEnabled;
}

void AppSettings::setObsOverlayEnabled(bool enabled) {
    if (enabled == state().obsOverlayEnabled) {
        return;
    }
    state().obsOverlayEnabled = enabled;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("ui/obsOverlayEnabled"), enabled);
    settings.sync();
    emit obsOverlayChanged();
}

bool AppSettings::obsOverlayLan() const {
    return state().obsOverlayLan;
}

void AppSettings::setObsOverlayLan(bool enabled) {
    if (enabled == state().obsOverlayLan) {
        return;
    }
    state().obsOverlayLan = enabled;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("ui/obsOverlayLan"), enabled);
    settings.sync();
    emit obsOverlayChanged();
}

int AppSettings::obsOverlayPort() const {
    return state().obsOverlayPort;
}

void AppSettings::setObsOverlayPort(int port) {
    const int clamped = std::clamp(port, 1024, 65535);
    if (clamped == state().obsOverlayPort) {
        return;
    }
    state().obsOverlayPort = clamped;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("ui/obsOverlayPort"), clamped);
    settings.sync();
    emit obsOverlayChanged();
}

QString AppSettings::remotePin() const {
    SettingsState& s = state();
    if (s.remotePin.isEmpty()) {
        s.remotePin = QString::number(QRandomGenerator::global()->bounded(100000, 1000000));
    }
    return s.remotePin;
}

QString AppSettings::lanIpAddress() const {
    for (const QNetworkInterface& iface : QNetworkInterface::allInterfaces()) {
        const auto flags = iface.flags();
        if (!flags.testFlag(QNetworkInterface::IsUp) || !flags.testFlag(QNetworkInterface::IsRunning) ||
            flags.testFlag(QNetworkInterface::IsLoopBack)) {
            continue;
        }
        for (const QNetworkAddressEntry& entry : iface.addressEntries()) {
            const QHostAddress addr = entry.ip();
            if (addr.protocol() == QAbstractSocket::IPv4Protocol && !addr.isLoopback()) {
                return addr.toString();
            }
        }
    }
    return QStringLiteral("127.0.0.1");
}

bool AppSettings::listenBrainzEnabled() const {
    return state().listenBrainzEnabled;
}

void AppSettings::setListenBrainzEnabled(bool enabled) {
    if (enabled == state().listenBrainzEnabled) {
        return;
    }
    state().listenBrainzEnabled = enabled;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("net/listenBrainzEnabled"), enabled);
    settings.sync();
    emit listenBrainzChanged();
}

QString AppSettings::listenBrainzToken() const {
    return state().listenBrainzToken;
}

void AppSettings::setListenBrainzToken(const QString& token) {
    const QString cleaned = token.trimmed();
    if (cleaned == state().listenBrainzToken) {
        return;
    }
    state().listenBrainzToken = cleaned;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("net/listenBrainzToken"), cleaned);
    settings.sync();
    emit listenBrainzChanged();
}

QString AppSettings::listenBrainzServerUrl() const {
    return state().listenBrainzServerUrl;
}

void AppSettings::setListenBrainzServerUrl(const QString& url) {
    QString cleaned = url.trimmed();
    while (cleaned.endsWith(QLatin1Char('/'))) {
        cleaned.chop(1);
    }
    if (cleaned.isEmpty()) {
        cleaned = QStringLiteral("https://api.listenbrainz.org");
    }
    if (cleaned == state().listenBrainzServerUrl) {
        return;
    }
    state().listenBrainzServerUrl = cleaned;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("net/listenBrainzServerUrl"), cleaned);
    settings.sync();
    emit listenBrainzChanged();
}

QString AppSettings::networkProxyUrl() const {
    return state().networkProxyUrl;
}

void AppSettings::setNetworkProxyUrl(const QString& url) {
    const QString cleaned = url.trimmed();
    if (cleaned == state().networkProxyUrl) {
        return;
    }
    state().networkProxyUrl = cleaned;
    CoverImageProvider::setNetworkProxyUrl(cleaned);
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("net/proxyUrl"), cleaned);
    settings.sync();
    emit networkProxyChanged();
}

int AppSettings::streamCacheMaxMb() const {
    return state().streamCacheMaxMb;
}

void AppSettings::setStreamCacheMaxMb(int maxMb) {
    const int clamped = std::clamp(maxMb, 0, 4096);
    if (clamped == state().streamCacheMaxMb) {
        return;
    }
    state().streamCacheMaxMb = clamped;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("online/streamCacheMaxMb"), clamped);
    settings.sync();
    emit onlineEnrichmentChanged();
}

bool AppSettings::onlineSourceLrclib() const {
    return state().onlineSourceLrclib;
}

void AppSettings::setOnlineSourceLrclib(bool enabled) {
    if (enabled == state().onlineSourceLrclib) {
        return;
    }
    state().onlineSourceLrclib = enabled;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("online/sourceLrclib"), enabled);
    settings.sync();
    emit onlineEnrichmentChanged();
}

bool AppSettings::onlineSourceMusicBrainz() const {
    return state().onlineSourceMusicBrainz;
}

void AppSettings::setOnlineSourceMusicBrainz(bool enabled) {
    if (enabled == state().onlineSourceMusicBrainz) {
        return;
    }
    state().onlineSourceMusicBrainz = enabled;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("online/sourceMusicBrainz"), enabled);
    settings.sync();
    emit onlineEnrichmentChanged();
}

bool AppSettings::onlineSourceItunes() const {
    return state().onlineSourceItunes;
}

void AppSettings::setOnlineSourceItunes(bool enabled) {
    if (enabled == state().onlineSourceItunes) {
        return;
    }
    state().onlineSourceItunes = enabled;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("online/sourceItunes"), enabled);
    settings.sync();
    emit onlineEnrichmentChanged();
}

bool AppSettings::onlineSourceWikipedia() const {
    return state().onlineSourceWikipedia;
}

void AppSettings::setOnlineSourceWikipedia(bool enabled) {
    if (enabled == state().onlineSourceWikipedia) {
        return;
    }
    state().onlineSourceWikipedia = enabled;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("online/sourceWikipedia"), enabled);
    settings.sync();
    emit onlineEnrichmentChanged();
}

bool AppSettings::onlineSourcePlugins() const {
    return state().onlineSourcePlugins;
}

void AppSettings::setOnlineSourcePlugins(bool enabled) {
    if (enabled == state().onlineSourcePlugins) {
        return;
    }
    state().onlineSourcePlugins = enabled;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("online/sourcePlugins"), enabled);
    settings.sync();
    emit onlineEnrichmentChanged();
}

bool AppSettings::onlineAutoFetchLyrics() const {
    return state().onlineAutoFetchLyrics;
}

void AppSettings::setOnlineAutoFetchLyrics(bool enabled) {
    if (enabled == state().onlineAutoFetchLyrics) {
        return;
    }
    state().onlineAutoFetchLyrics = enabled;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("online/autoFetchLyrics"), enabled);
    settings.sync();
    emit onlineEnrichmentChanged();
}

bool AppSettings::onlineAutoFetchCover() const {
    return state().onlineAutoFetchCover;
}

void AppSettings::setOnlineAutoFetchCover(bool enabled) {
    if (enabled == state().onlineAutoFetchCover) {
        return;
    }
    state().onlineAutoFetchCover = enabled;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("online/autoFetchCover"), enabled);
    settings.sync();
    emit onlineEnrichmentChanged();
}

QNetworkProxy AppSettings::parseNetworkProxy(const QString& proxyUrl) {
    const QString trimmed = proxyUrl.trimmed();
    if (trimmed.isEmpty()) {
        return QNetworkProxy(QNetworkProxy::NoProxy);
    }
    const QUrl parsed = QUrl::fromUserInput(trimmed);
    if (!parsed.isValid() || parsed.host().isEmpty()) {
        return QNetworkProxy(QNetworkProxy::NoProxy);
    }
    const QString scheme = parsed.scheme().toLower();
    QNetworkProxy::ProxyType type = QNetworkProxy::HttpProxy;
    if (scheme == QLatin1String("socks5") || scheme == QLatin1String("socks5h")) {
        type = QNetworkProxy::Socks5Proxy;
    } else if (scheme != QLatin1String("http") && scheme != QLatin1String("https")) {
        return QNetworkProxy(QNetworkProxy::NoProxy);
    }
    const int port = parsed.port(type == QNetworkProxy::Socks5Proxy ? 1080 : 8080);
    if (port <= 0 || port > 65535) {
        return QNetworkProxy(QNetworkProxy::NoProxy);
    }
    QNetworkProxy proxy(type, parsed.host(), static_cast<quint16>(port));
    if (!parsed.userName().isEmpty()) {
        proxy.setUser(parsed.userName());
        proxy.setPassword(parsed.password());
    }
    return proxy;
}

QVariantMap AppSettings::shortcuts() const {
    const auto& defs = defaultShortcuts();
    const auto& custom = state().customShortcuts;
    QVariantMap out;
    for (auto it = defs.cbegin(); it != defs.cend(); ++it) {
        out.insert(it.key(), custom.value(it.key(), it.value()));
    }
    return out;
}

QString AppSettings::shortcutFor(const QString& actionId) const {
    const auto& defs = defaultShortcuts();
    if (!defs.contains(actionId)) {
        return {};
    }
    return state().customShortcuts.value(actionId, defs.value(actionId));
}

bool AppSettings::setShortcut(const QString& actionId, const QString& sequence) {
    const auto& defs = defaultShortcuts();
    if (!defs.contains(actionId)) {
        return false;
    }
    const QKeySequence parsed = QKeySequence::fromString(sequence.trimmed(), QKeySequence::PortableText);
    if (parsed.isEmpty()) {
        return false;
    }
    const QString normalized = parsed.toString(QKeySequence::PortableText);
    if (normalized.isEmpty() || normalized.compare(QLatin1String("Esc"), Qt::CaseInsensitive) == 0 ||
        normalized.compare(QLatin1String("Escape"), Qt::CaseInsensitive) == 0) {
        return false;
    }

    const QString previousSeq = shortcutFor(actionId);
    if (normalized == previousSeq) {
        return true;
    }

    auto& custom = state().customShortcuts;
    QSettings settings(settingsFile(), QSettings::IniFormat);

    // Auto-swap any conflicting action to the previous binding so no action becomes unbound.
    for (auto it = defs.cbegin(); it != defs.cend(); ++it) {
        if (it.key() == actionId) {
            continue;
        }
        const QString currentOther = custom.value(it.key(), it.value());
        if (currentOther.compare(normalized, Qt::CaseInsensitive) == 0) {
            if (previousSeq == it.value()) {
                custom.remove(it.key());
                settings.remove(QStringLiteral("shortcuts/") + it.key());
            } else {
                custom.insert(it.key(), previousSeq);
                settings.setValue(QStringLiteral("shortcuts/") + it.key(), previousSeq);
            }
            break;
        }
    }

    if (normalized == defs.value(actionId)) {
        custom.remove(actionId);
        settings.remove(QStringLiteral("shortcuts/") + actionId);
    } else {
        custom.insert(actionId, normalized);
        settings.setValue(QStringLiteral("shortcuts/") + actionId, normalized);
    }
    settings.sync();
    emit shortcutsChanged();
    return true;
}

void AppSettings::resetShortcuts() {
    auto& custom = state().customShortcuts;
    if (custom.isEmpty()) {
        return;
    }
    custom.clear();
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.remove(QStringLiteral("shortcuts"));
    settings.sync();
    emit shortcutsChanged();
}

QString AppSettings::keyEventToSequence(int key, int modifiers) const {
    if (key == 0 || key == Qt::Key_unknown || key == Qt::Key_Shift || key == Qt::Key_Control ||
        key == Qt::Key_Alt || key == Qt::Key_Meta || key == Qt::Key_AltGr || key == Qt::Key_Escape) {
        return {};
    }
    const Qt::KeyboardModifiers filtered =
        static_cast<Qt::KeyboardModifiers>(modifiers) &
        (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier);
    const QKeySequence seq(QKeyCombination(filtered, static_cast<Qt::Key>(key)));
    return seq.toString(QKeySequence::PortableText);
}

QString AppSettings::lyricsStyle() const {
    return state().lyricsStyle;
}

void AppSettings::setLyricsStyle(const QString& style) {
    const QString norm = (style == QLatin1String("centered") || style == QLatin1String("compact"))
                             ? style
                             : QStringLiteral("immersive");
    if (norm == state().lyricsStyle) {
        return;
    }
    state().lyricsStyle = norm;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("ui/lyricsStyle"), norm);
    settings.sync();
    emit lyricsStyleChanged();
}

double AppSettings::lyricsFontScale() const {
    return state().lyricsFontScale;
}

void AppSettings::setLyricsFontScale(double scale) {
    const double norm = std::round(std::clamp(scale, 0.75, 1.50) * 20.0) / 20.0;
    if (std::abs(norm - state().lyricsFontScale) < 1e-4) {
        return;
    }
    state().lyricsFontScale = norm;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("ui/lyricsFontScale"), norm);
    settings.sync();
    emit lyricsStyleChanged();
}

bool AppSettings::nowPlayingLyricsOpen() const {
    return state().nowPlayingLyricsOpen;
}

void AppSettings::setNowPlayingLyricsOpen(bool open) {
    if (open == state().nowPlayingLyricsOpen) {
        return;
    }
    state().nowPlayingLyricsOpen = open;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("ui/nowPlayingLyricsOpen"), open);
    settings.sync();
    emit nowPlayingLyricsOpenChanged();
}

bool AppSettings::showLyricsTranslation() const {
    return state().showLyricsTranslation;
}

void AppSettings::setShowLyricsTranslation(bool show) {
    if (show == state().showLyricsTranslation) {
        return;
    }
    state().showLyricsTranslation = show;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("ui/showLyricsTranslation"), show);
    settings.sync();
    emit lyricsStyleChanged();
}

bool AppSettings::showRomajiLyrics() const {
    return state().showRomajiLyrics;
}

void AppSettings::setShowRomajiLyrics(bool show) {
    if (show == state().showRomajiLyrics) {
        return;
    }
    state().showRomajiLyrics = show;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("ui/showRomajiLyrics"), show);
    settings.sync();
    emit lyricsStyleChanged();
}

bool AppSettings::romajiAligned() const {
    return state().romajiAligned;
}

void AppSettings::setRomajiAligned(bool aligned) {
    if (aligned == state().romajiAligned) {
        return;
    }
    state().romajiAligned = aligned;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("ui/romajiAligned"), aligned);
    settings.sync();
    emit lyricsStyleChanged();
}

QString AppSettings::coverStyle() const {
    return state().coverStyle;
}

void AppSettings::setCoverStyle(const QString& style) {
    const QString cleaned = style.trimmed();
    const QString norm = cleaned.isEmpty() ? QStringLiteral("square") : cleaned;
    if (norm == state().coverStyle) {
        return;
    }
    state().coverStyle = norm;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("ui/coverStyle"), norm);
    settings.sync();
    emit coverStyleChanged();
}

QVariantList AppSettings::availableCoverStyles() const {
    QVariantList list;
    list.reserve(4 + state().diskCoverStyles.size() + state().extensionCoverStyles.size());
    list.append(QVariantMap{{QStringLiteral("id"), QStringLiteral("square")},
                            {QStringLiteral("name"), QStringLiteral("Rounded Square")},
                            {QStringLiteral("description"),
                             QStringLiteral("Apple-style rounded album sleeve with rhythmic ambient glow")},
                            {QStringLiteral("source"), QStringLiteral("built-in")},
                            {QStringLiteral("builtIn"), true},
                            {QStringLiteral("qmlSource"), QString()}});
    list.append(
        QVariantMap{{QStringLiteral("id"), QStringLiteral("orb")},
                    {QStringLiteral("name"), QStringLiteral("Beat Orb")},
                    {QStringLiteral("description"),
                     QStringLiteral("Nova Core rhythm orb with dual orbital arcs and radial spectrum")},
                    {QStringLiteral("source"), QStringLiteral("built-in")},
                    {QStringLiteral("builtIn"), true},
                    {QStringLiteral("qmlSource"), QString()}});
    list.append(QVariantMap{{QStringLiteral("id"), QStringLiteral("vinyl")},
                            {QStringLiteral("name"), QStringLiteral("Vinyl Turntable")},
                            {QStringLiteral("description"),
                             QStringLiteral("Spinning 180g grooved vinyl platter with articulated tonearm")},
                            {QStringLiteral("source"), QStringLiteral("built-in")},
                            {QStringLiteral("builtIn"), true},
                            {QStringLiteral("qmlSource"), QString()}});
    list.append(QVariantMap{{QStringLiteral("id"), QStringLiteral("prism")},
                            {QStringLiteral("name"), QStringLiteral("Prism Shader")},
                            {QStringLiteral("description"),
                             QStringLiteral("Real-time GPU GLSL iridescent polar-wave plasma shader")},
                            {QStringLiteral("source"), QStringLiteral("built-in")},
                            {QStringLiteral("builtIn"), true},
                            {QStringLiteral("qmlSource"), QString()}});
    QSet<QString> seen{QStringLiteral("square"), QStringLiteral("orb"), QStringLiteral("vinyl"),
                       QStringLiteral("prism")};
    for (const QVariant& item : state().diskCoverStyles) {
        const QString id = item.toMap().value(QStringLiteral("id")).toString();
        if (!id.isEmpty() && !seen.contains(id)) {
            seen.insert(id);
            list.append(item);
        }
    }
    for (const QVariant& item : state().extensionCoverStyles) {
        const QString id = item.toMap().value(QStringLiteral("id")).toString();
        if (!id.isEmpty() && !seen.contains(id)) {
            seen.insert(id);
            list.append(item);
        }
    }
    return list;
}

bool AppSettings::registerCoverStyle(const QVariantMap& entry) {
    const QString id = entry.value(QStringLiteral("id")).toString().trimmed();
    if (id.isEmpty() || id == QLatin1String("square") || id == QLatin1String("orb") ||
        id == QLatin1String("vinyl") || id == QLatin1String("prism")) {
        return false;
    }
    QVariantMap clean;
    clean.insert(QStringLiteral("id"), id);
    const QString name = entry.value(QStringLiteral("name")).toString().trimmed();
    clean.insert(QStringLiteral("name"), name.isEmpty() ? id : name);
    clean.insert(QStringLiteral("description"),
                 entry.value(QStringLiteral("description")).toString().trimmed());
    const QString source = entry.value(QStringLiteral("source")).toString().trimmed();
    clean.insert(QStringLiteral("source"), source.isEmpty() ? QStringLiteral("extension") : source);
    clean.insert(QStringLiteral("builtIn"), false);
    clean.insert(QStringLiteral("qmlSource"), entry.value(QStringLiteral("qmlSource")).toString().trimmed());

    auto& ext = state().extensionCoverStyles;
    for (int i = 0; i < ext.size(); ++i) {
        if (ext[i].toMap().value(QStringLiteral("id")).toString() == id) {
            ext[i] = clean;
            emit coverStylesChanged();
            return true;
        }
    }
    ext.append(clean);
    emit coverStylesChanged();
    return true;
}

bool AppSettings::unregisterCoverStyle(const QString& id) {
    const QString cleaned = id.trimmed();
    auto& ext = state().extensionCoverStyles;
    for (int i = 0; i < ext.size(); ++i) {
        if (ext[i].toMap().value(QStringLiteral("id")).toString() == cleaned) {
            ext.removeAt(i);
            emit coverStylesChanged();
            if (state().coverStyle == cleaned) {
                setCoverStyle(QStringLiteral("square"));
            }
            return true;
        }
    }
    return false;
}

QVariantMap AppSettings::coverStyleEntry(const QString& id) const {
    const QVariantList all = availableCoverStyles();
    for (const QVariant& v : all) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("id")).toString() == id) {
            return m;
        }
    }
    return {};
}

QString AppSettings::themesDirectory() const {
    return resolveThemesDir();
}

void AppSettings::reloadExtensionThemes() {
    state().diskCoverStyles = scanDiskCoverStyles();
    emit coverStylesChanged();
}

void AppSettings::openThemesDirectory() const {
    const QString path = resolveThemesDir();
    QDir().mkpath(path);
    QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}

bool AppSettings::installSampleVisualTheme() {
    const QString themeDir = QDir(resolveThemesDir()).filePath(QStringLiteral("retro-cassette"));
    if (!QDir().mkpath(themeDir)) {
        return false;
    }
    const QByteArray manifest = R"({
  "id": "ext.retro-cassette",
  "name": "Retro Cassette Deck",
  "version": "1.0.0",
  "author": "Opus Community",
  "description": "Translucent smoked-acrylic Hi-Fi cassette deck with dual spinning tape reels and beat VU LEDs.",
  "entry": "Theme.qml"
}
)";
    const QByteArray qml = R"(import QtQuick
import Opus.Design

Item {
    id: deck

    property url source
    property color accentColor: Theme.darkPalette.accent
    property bool playing: false
    property bool active: true
    property real playbackRate: 1.0
    property var bands: []
    property real rmsLevel: 0.0
    property real peakLevel: 0.0
    property real beatPulse: 0.0
    property real beatIntensity: 1.0
    property real colorSaturation: 1.0
    property real coverRotationSpeed: 0.0
    property int coverRotationDirection: 1
    property string title: ""
    property string artist: ""

    readonly property real shellW: Math.round(Math.min(width, height) * 0.96)
    readonly property real shellH: Math.round(shellW * 0.68)
    readonly property real effectiveSpeed: coverRotationSpeed > 0.01 ? coverRotationSpeed : 1.0
    property real reelAngle: 0.0
    property real reelVel: 0.0

    FrameAnimation {
        running: deck.active && deck.visible && !Motion.reduceMotion
            && (deck.playing || Math.abs(deck.reelVel) > 0.2)
        onTriggered: {
            const dt = Math.min(0.05, Math.max(0.001, frameTime));
            const dir = deck.coverRotationDirection < 0 ? -1.0 : 1.0;
            const target = deck.playing ? (46.0 * Math.max(0.25, deck.playbackRate) * deck.effectiveSpeed * dir) : 0.0;
            deck.reelVel += (target - deck.reelVel) * (1.0 - Math.exp(-dt * 4.2));
            if (!deck.playing && Math.abs(deck.reelVel) < 0.2)
                deck.reelVel = 0.0;
            let a = (deck.reelAngle + deck.reelVel * dt) % 360.0;
            if (a < 0)
                a += 360.0;
            deck.reelAngle = a;
        }
    }

    // Smoked acrylic Hi-Fi cassette shell
    Rectangle {
        id: shell
        anchors.centerIn: parent
        width: deck.shellW
        height: deck.shellH
        radius: Theme.radius.r16
        color: Qt.rgba(0.09, 0.09, 0.12, 0.92)
        border.width: 2
        border.color: Qt.rgba(deck.accentColor.r, deck.accentColor.g, deck.accentColor.b,
            0.28 + (Motion.reduceMotion ? 0.0 : deck.beatPulse * 0.35 * Math.min(1.5, deck.beatIntensity)))
        scale: Motion.reduceMotion ? 1.0 : (1.0 + deck.beatPulse * 0.012 * Math.min(1.5, deck.beatIntensity))

        // Corner chassis screws
        Repeater {
            model: [
                { lx: 10, ly: 10 },
                { lx: shell.width - 18, ly: 10 },
                { lx: 10, ly: shell.height - 18 },
                { lx: shell.width - 18, ly: shell.height - 18 }
            ]
            delegate: Rectangle {
                required property var modelData
                x: modelData.lx
                y: modelData.ly
                width: 8
                height: 8
                radius: 4
                color: Qt.rgba(1, 1, 1, 0.18)
                border.width: 1
                border.color: Qt.rgba(0, 0, 0, 0.45)
            }
        }

        // Upper printed label sticker with live album artwork & accent stripe
        Rectangle {
            id: labelArea
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 16
            anchors.bottomMargin: 0
            height: Math.round(parent.height * 0.62)
            radius: Theme.radius.r10
            color: "#1a1b22"
            border.width: 1
            border.color: Qt.rgba(1, 1, 1, 0.14)
            clip: true

            Artwork {
                anchors.fill: parent
                radius: Theme.radius.r10
                crossfade: true
                forceDarkPlaceholder: true
                source: deck.source
                opacity: 0.42
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: 5
                color: deck.accentColor
                opacity: 0.90
            }

            // Center translucent tape window + dual spinning notched reels
            Rectangle {
                id: tapeWindow
                anchors.centerIn: parent
                width: Math.round(parent.width * 0.74)
                height: Math.round(parent.height * 0.56)
                radius: height / 2
                color: Qt.rgba(0.05, 0.05, 0.07, 0.88)
                border.width: 1.5
                border.color: Qt.rgba(1, 1, 1, 0.20)

                // Magnetic tape ribbon bridging the two spools
                Rectangle {
                    anchors.centerIn: parent
                    width: Math.round(parent.width * 0.46)
                    height: 6
                    radius: 3
                    color: Qt.rgba(deck.accentColor.r, deck.accentColor.g, deck.accentColor.b, 0.32)
                }

                Repeater {
                    model: [-0.27, 0.27]
                    delegate: Item {
                        required property real modelData
                        readonly property real hubSize: Math.round(tapeWindow.height * 0.72)
                        x: Math.round(tapeWindow.width * (0.5 + modelData) - hubSize * 0.5)
                        y: Math.round((tapeWindow.height - hubSize) * 0.5)
                        width: hubSize
                        height: hubSize
                        transformOrigin: Item.Center
                        rotation: Motion.reduceMotion ? 0 : deck.reelAngle

                        Rectangle {
                            anchors.fill: parent
                            radius: width / 2
                            color: "#22242c"
                            border.width: 2
                            border.color: Qt.rgba(1, 1, 1, 0.72)
                        }
                        Repeater {
                            model: 6
                            delegate: Rectangle {
                                required property int index
                                anchors.centerIn: parent
                                width: 3
                                height: Math.round(parent.height * 0.44)
                                radius: 1.5
                                color: deck.accentColor
                                transformOrigin: Item.Center
                                rotation: index * 60
                            }
                        }
                        Rectangle {
                            anchors.centerIn: parent
                            width: Math.round(parent.width * 0.34)
                            height: width
                            radius: width / 2
                            color: "#111216"
                            border.width: 1.5
                            border.color: Qt.rgba(1, 1, 1, 0.45)
                        }
                    }
                }
            }
        }

        // Bottom trapezoid tape-head housing + 12-segment beat-reactive LED VU meter
        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 12
            width: Math.round(parent.width * 0.72)
            height: Math.round(parent.height * 0.20)
            radius: Theme.radius.r8
            color: Qt.rgba(0, 0, 0, 0.45)
            border.width: 1
            border.color: Qt.rgba(1, 1, 1, 0.12)

            Row {
                anchors.centerIn: parent
                spacing: 5

                Repeater {
                    model: 12
                    delegate: Rectangle {
                        required property int index
                        readonly property real bandVal: (deck.bands && deck.bands.length > index * 2)
                            ? Number(deck.bands[index * 2]) : deck.rmsLevel
                        readonly property real lit: deck.playing ? Math.min(1.0, bandVal * 1.35 + deck.beatPulse * 0.35) : 0.12
                        width: Math.max(6, Math.round((shell.width * 0.56) / 12) - 5)
                        height: Math.round(10 + lit * 10)
                        anchors.verticalCenter: parent.verticalCenter
                        radius: 2
                        color: lit > 0.72 ? "#ffffff" : deck.accentColor
                        opacity: 0.25 + lit * 0.75
                    }
                }
            }
        }
    }
}
)";
    QFile mf(QDir(themeDir).filePath(QStringLiteral("manifest.json")));
    if (!mf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    mf.write(manifest);
    mf.close();

    QFile qf(QDir(themeDir).filePath(QStringLiteral("Theme.qml")));
    if (!qf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    qf.write(qml);
    qf.close();

    reloadExtensionThemes();
    return true;
}

double AppSettings::orbStageScale() const {
    return state().orbStageScale;
}

void AppSettings::setOrbStageScale(double scale) {
    const double clamped = std::clamp(std::isfinite(scale) ? scale : 1.0, 0.60, 1.40);
    if (qFuzzyCompare(state().orbStageScale, clamped)) {
        return;
    }
    state().orbStageScale = clamped;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbStageScale"), clamped);
    settings.sync();
    emit visualEffectsChanged();
}

double AppSettings::orbSpectrumScale() const {
    return state().orbSpectrumScale;
}

void AppSettings::setOrbSpectrumScale(double scale) {
    const double clamped = std::clamp(std::isfinite(scale) ? scale : 1.0, 0.50, 1.60);
    if (qFuzzyCompare(state().orbSpectrumScale, clamped)) {
        return;
    }
    state().orbSpectrumScale = clamped;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbSpectrumScale"), clamped);
    settings.sync();
    emit visualEffectsChanged();
}

double AppSettings::orbBeatIntensity() const {
    return state().orbBeatIntensity;
}

void AppSettings::setOrbBeatIntensity(double intensity) {
    const double clamped = std::clamp(std::isfinite(intensity) ? intensity : 1.0, 0.0, 1.60);
    if (qFuzzyCompare(1.0 + state().orbBeatIntensity, 1.0 + clamped)) {
        return;
    }
    state().orbBeatIntensity = clamped;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbBeatIntensity"), clamped);
    settings.sync();
    emit visualEffectsChanged();
}

bool AppSettings::orbBeatSync() const {
    return state().orbBeatSync;
}

void AppSettings::setOrbBeatSync(bool enabled) {
    if (enabled == state().orbBeatSync) {
        return;
    }
    state().orbBeatSync = enabled;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbBeatSync"), enabled);
    settings.sync();
    emit visualEffectsChanged();
}

double AppSettings::orbRotationSpeed() const {
    return state().orbRotationSpeed;
}

void AppSettings::setOrbRotationSpeed(double speed) {
    const double clamped = std::clamp(std::isfinite(speed) ? speed : 1.0, 0.0, 2.50);
    if (qFuzzyCompare(1.0 + state().orbRotationSpeed, 1.0 + clamped)) {
        return;
    }
    state().orbRotationSpeed = clamped;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbRotationSpeed"), clamped);
    settings.sync();
    emit visualEffectsChanged();
}

double AppSettings::orbOuterRingSpeed() const {
    return state().orbOuterRingSpeed;
}

void AppSettings::setOrbOuterRingSpeed(double speed) {
    const double clamped = std::clamp(std::isfinite(speed) ? speed : 1.0, 0.0, 2.50);
    if (qFuzzyCompare(1.0 + state().orbOuterRingSpeed, 1.0 + clamped)) {
        return;
    }
    state().orbOuterRingSpeed = clamped;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbOuterRingSpeed"), clamped);
    settings.sync();
    emit visualEffectsChanged();
}

int AppSettings::orbOuterRingDirection() const {
    return state().orbOuterRingDirection;
}

void AppSettings::setOrbOuterRingDirection(int direction) {
    const int norm = direction >= 0 ? 1 : -1;
    if (norm == state().orbOuterRingDirection) {
        return;
    }
    state().orbOuterRingDirection = norm;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbOuterRingDirection"), norm);
    settings.sync();
    emit visualEffectsChanged();
}

double AppSettings::orbInnerRingSpeed() const {
    return state().orbInnerRingSpeed;
}

void AppSettings::setOrbInnerRingSpeed(double speed) {
    const double clamped = std::clamp(std::isfinite(speed) ? speed : 1.0, 0.0, 2.50);
    if (qFuzzyCompare(1.0 + state().orbInnerRingSpeed, 1.0 + clamped)) {
        return;
    }
    state().orbInnerRingSpeed = clamped;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbInnerRingSpeed"), clamped);
    settings.sync();
    emit visualEffectsChanged();
}

int AppSettings::orbInnerRingDirection() const {
    return state().orbInnerRingDirection;
}

void AppSettings::setOrbInnerRingDirection(int direction) {
    const int norm = direction < 0 ? -1 : 1;
    if (norm == state().orbInnerRingDirection) {
        return;
    }
    state().orbInnerRingDirection = norm;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbInnerRingDirection"), norm);
    settings.sync();
    emit visualEffectsChanged();
}

double AppSettings::orbCoverRotationSpeed() const {
    return state().orbCoverRotationSpeed;
}

void AppSettings::setOrbCoverRotationSpeed(double speed) {
    const double clamped = std::clamp(std::isfinite(speed) ? speed : 0.0, 0.0, 2.50);
    if (qFuzzyCompare(1.0 + state().orbCoverRotationSpeed, 1.0 + clamped)) {
        return;
    }
    state().orbCoverRotationSpeed = clamped;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbCoverRotationSpeed"), clamped);
    settings.sync();
    emit visualEffectsChanged();
}

int AppSettings::orbCoverRotationDirection() const {
    return state().orbCoverRotationDirection;
}

void AppSettings::setOrbCoverRotationDirection(int direction) {
    const int norm = direction < 0 ? -1 : 1;
    if (norm == state().orbCoverRotationDirection) {
        return;
    }
    state().orbCoverRotationDirection = norm;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbCoverRotationDirection"), norm);
    settings.sync();
    emit visualEffectsChanged();
}

double AppSettings::vinylRotationSpeed() const {
    return state().vinylRotationSpeed;
}

void AppSettings::setVinylRotationSpeed(double speed) {
    const double clamped = std::clamp(std::isfinite(speed) ? speed : 1.0, 0.0, 2.50);
    if (qFuzzyCompare(1.0 + state().vinylRotationSpeed, 1.0 + clamped)) {
        return;
    }
    state().vinylRotationSpeed = clamped;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/vinylRotationSpeed"), clamped);
    settings.sync();
    emit visualEffectsChanged();
}

int AppSettings::vinylRotationDirection() const {
    return state().vinylRotationDirection;
}

void AppSettings::setVinylRotationDirection(int direction) {
    const int norm = direction < 0 ? -1 : 1;
    if (norm == state().vinylRotationDirection) {
        return;
    }
    state().vinylRotationDirection = norm;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/vinylRotationDirection"), norm);
    settings.sync();
    emit visualEffectsChanged();
}

double AppSettings::visualSaturation() const {
    return state().visualSaturation;
}

void AppSettings::setVisualSaturation(double saturation) {
    const double clamped = std::clamp(std::isfinite(saturation) ? saturation : 1.0, 0.30, 1.80);
    if (qFuzzyCompare(1.0 + state().visualSaturation, 1.0 + clamped)) {
        return;
    }
    state().visualSaturation = clamped;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/visualSaturation"), clamped);
    settings.sync();
    emit visualEffectsChanged();
}

int AppSettings::orbBarCount() const {
    return state().orbBarCount;
}

void AppSettings::setOrbBarCount(int count) {
    const int norm = (count == 32 || count == 48 || count == 64 || count == 96) ? count : 64;
    if (norm == state().orbBarCount) {
        return;
    }
    state().orbBarCount = norm;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbBarCount"), norm);
    settings.sync();
    emit visualEffectsChanged();
}

int AppSettings::beatVisualOffsetMs() const {
    return state().beatVisualOffsetMs;
}

void AppSettings::setBeatVisualOffsetMs(int offsetMs) {
    const int clamped = std::clamp(offsetMs, -150, 150);
    if (clamped == state().beatVisualOffsetMs) {
        return;
    }
    state().beatVisualOffsetMs = clamped;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/beatVisualOffsetMs"), clamped);
    settings.sync();
    emit visualEffectsChanged();
}

bool AppSettings::orbShowArcs() const {
    return state().orbShowArcs;
}

void AppSettings::setOrbShowArcs(bool show) {
    if (show == state().orbShowArcs) {
        return;
    }
    state().orbShowArcs = show;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbShowArcs"), show);
    settings.sync();
    emit visualEffectsChanged();
}

bool AppSettings::orbShowPeaks() const {
    return state().orbShowPeaks;
}

void AppSettings::setOrbShowPeaks(bool show) {
    if (show == state().orbShowPeaks) {
        return;
    }
    state().orbShowPeaks = show;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbShowPeaks"), show);
    settings.sync();
    emit visualEffectsChanged();
}

bool AppSettings::orbShowParticles() const {
    return state().orbShowParticles;
}

void AppSettings::setOrbShowParticles(bool show) {
    if (show == state().orbShowParticles) {
        return;
    }
    state().orbShowParticles = show;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbShowParticles"), show);
    settings.sync();
    emit visualEffectsChanged();
}

bool AppSettings::orbShowRipple() const {
    return state().orbShowRipple;
}

void AppSettings::setOrbShowRipple(bool show) {
    if (show == state().orbShowRipple) {
        return;
    }
    state().orbShowRipple = show;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbShowRipple"), show);
    settings.sync();
    emit visualEffectsChanged();
}

bool AppSettings::orbShowChartNotes() const {
    return state().orbShowChartNotes;
}

void AppSettings::setOrbShowChartNotes(bool show) {
    if (show == state().orbShowChartNotes) {
        return;
    }
    state().orbShowChartNotes = show;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbShowChartNotes"), show);
    settings.sync();
    emit visualEffectsChanged();
}

double AppSettings::orbChartScrollSpeed() const {
    return state().orbChartScrollSpeed;
}

void AppSettings::setOrbChartScrollSpeed(double speed) {
    const double clamped = std::clamp(speed, 10.0, 40.0);
    if (std::abs(clamped - state().orbChartScrollSpeed) < 0.01) {
        return;
    }
    state().orbChartScrollSpeed = clamped;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbChartScrollSpeed"), clamped);
    settings.sync();
    emit visualEffectsChanged();
}

double AppSettings::orbChartOpacity() const {
    return state().orbChartOpacity;
}

void AppSettings::setOrbChartOpacity(double opacity) {
    const double clamped = std::clamp(opacity, 0.20, 0.95);
    if (std::abs(clamped - state().orbChartOpacity) < 0.005) {
        return;
    }
    state().orbChartOpacity = clamped;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbChartOpacity"), clamped);
    settings.sync();
    emit visualEffectsChanged();
}

bool AppSettings::orbOrbitalLyrics() const {
    return state().orbOrbitalLyrics;
}

void AppSettings::setOrbOrbitalLyrics(bool enabled) {
    if (enabled == state().orbOrbitalLyrics) {
        return;
    }
    state().orbOrbitalLyrics = enabled;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbOrbitalLyrics"), enabled);
    settings.sync();
    emit visualEffectsChanged();
}

int AppSettings::orbLyricsDirection() const {
    return state().orbLyricsDirection;
}

void AppSettings::setOrbLyricsDirection(int direction) {
    const int normalized = direction < 0 ? -1 : (direction > 0 ? 1 : 0);
    if (normalized == state().orbLyricsDirection) {
        return;
    }
    state().orbLyricsDirection = normalized;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbLyricsDirection"), normalized);
    settings.sync();
    emit visualEffectsChanged();
}

double AppSettings::orbLyricsDriftSpeed() const {
    return state().orbLyricsDriftSpeed;
}

void AppSettings::setOrbLyricsDriftSpeed(double speed) {
    const double clamped = std::clamp(speed, 0.0, 2.50);
    if (qFuzzyCompare(clamped + 1.0, state().orbLyricsDriftSpeed + 1.0)) {
        return;
    }
    state().orbLyricsDriftSpeed = clamped;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbLyricsDriftSpeed"), clamped);
    settings.sync();
    emit visualEffectsChanged();
}

double AppSettings::orbLyricsRadius() const {
    return state().orbLyricsRadius;
}

void AppSettings::setOrbLyricsRadius(double radius) {
    const double clamped = std::clamp(radius, 1.35, 2.80);
    if (qFuzzyCompare(clamped, state().orbLyricsRadius)) {
        return;
    }
    state().orbLyricsRadius = clamped;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbLyricsRadius"), clamped);
    settings.sync();
    emit visualEffectsChanged();
}

double AppSettings::orbLyricsFontScale() const {
    return state().orbLyricsFontScale;
}

void AppSettings::setOrbLyricsFontScale(double scale) {
    const double clamped = std::clamp(scale, 0.65, 1.60);
    if (qFuzzyCompare(clamped, state().orbLyricsFontScale)) {
        return;
    }
    state().orbLyricsFontScale = clamped;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbLyricsFontScale"), clamped);
    settings.sync();
    emit visualEffectsChanged();
}

double AppSettings::orbLyricsPitch() const {
    return state().orbLyricsPitch;
}

void AppSettings::setOrbLyricsPitch(double pitchDeg) {
    const double clamped = std::clamp(pitchDeg, -35.0, 35.0);
    if (qFuzzyCompare(clamped + 100.0, state().orbLyricsPitch + 100.0)) {
        return;
    }
    state().orbLyricsPitch = clamped;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbLyricsPitch"), clamped);
    settings.sync();
    emit visualEffectsChanged();
}

double AppSettings::orbLyricsRoll() const {
    return state().orbLyricsRoll;
}

void AppSettings::setOrbLyricsRoll(double rollDeg) {
    const double clamped = std::clamp(rollDeg, -35.0, 35.0);
    if (qFuzzyCompare(clamped + 100.0, state().orbLyricsRoll + 100.0)) {
        return;
    }
    state().orbLyricsRoll = clamped;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbLyricsRoll"), clamped);
    settings.sync();
    emit visualEffectsChanged();
}

double AppSettings::orbLyricsFloat() const {
    return state().orbLyricsFloat;
}

void AppSettings::setOrbLyricsFloat(double amplitude) {
    const double clamped = std::clamp(amplitude, 0.0, 2.00);
    if (qFuzzyCompare(clamped + 1.0, state().orbLyricsFloat + 1.0)) {
        return;
    }
    state().orbLyricsFloat = clamped;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbLyricsFloat"), clamped);
    settings.sync();
    emit visualEffectsChanged();
}

double AppSettings::orbLyricsOpacity() const {
    return state().orbLyricsOpacity;
}

void AppSettings::setOrbLyricsOpacity(double opacity) {
    const double clamped = std::clamp(opacity, 0.25, 1.00);
    if (qFuzzyCompare(clamped, state().orbLyricsOpacity)) {
        return;
    }
    state().orbLyricsOpacity = clamped;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbLyricsOpacity"), clamped);
    settings.sync();
    emit visualEffectsChanged();
}

double AppSettings::orbLyricsBackOpacity() const {
    return state().orbLyricsBackOpacity;
}

void AppSettings::setOrbLyricsBackOpacity(double opacity) {
    const double clamped = std::clamp(opacity, 0.0, 1.00);
    if (qFuzzyCompare(clamped + 1.0, state().orbLyricsBackOpacity + 1.0)) {
        return;
    }
    state().orbLyricsBackOpacity = clamped;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbLyricsBackOpacity"), clamped);
    settings.sync();
    emit visualEffectsChanged();
}

double AppSettings::orbLyricsGlow() const {
    return state().orbLyricsGlow;
}

void AppSettings::setOrbLyricsGlow(double glow) {
    const double clamped = std::clamp(glow, 0.0, 2.00);
    if (qFuzzyCompare(clamped + 1.0, state().orbLyricsGlow + 1.0)) {
        return;
    }
    state().orbLyricsGlow = clamped;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbLyricsGlow"), clamped);
    settings.sync();
    emit visualEffectsChanged();
}

bool AppSettings::orbLyricsShowRails() const {
    return state().orbLyricsShowRails;
}

void AppSettings::setOrbLyricsShowRails(bool show) {
    if (show == state().orbLyricsShowRails) {
        return;
    }
    state().orbLyricsShowRails = show;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbLyricsShowRails"), show);
    settings.sync();
    emit visualEffectsChanged();
}

QString AppSettings::kiaiLightStyle() const {
    return state().kiaiLightStyle;
}

void AppSettings::setKiaiLightStyle(const QString& style) {
    const QString norm = style.trimmed().toLower();
    const QString valid = (norm == QLatin1String("side") || norm == QLatin1String("aurora") ||
                           norm == QLatin1String("prism") || norm == QLatin1String("beams") ||
                           norm == QLatin1String("both") || norm == QLatin1String("off"))
                              ? norm
                              : QStringLiteral("side");
    if (valid == state().kiaiLightStyle) {
        return;
    }
    state().kiaiLightStyle = valid;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/kiaiLightStyle"), valid);
    settings.sync();
    emit visualEffectsChanged();
}

double AppSettings::kiaiLightIntensity() const {
    return state().kiaiLightIntensity;
}

void AppSettings::setKiaiLightIntensity(double intensity) {
    const double clamped = std::clamp(std::isfinite(intensity) ? intensity : 1.0, 0.30, 1.60);
    if (std::abs(clamped - state().kiaiLightIntensity) < 0.005) {
        return;
    }
    state().kiaiLightIntensity = clamped;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/kiaiLightIntensity"), clamped);
    settings.sync();
    emit visualEffectsChanged();
}

QString AppSettings::kiaiBurstStyle() const {
    return state().kiaiBurstStyle;
}

void AppSettings::setKiaiBurstStyle(const QString& style) {
    const QString norm = style.trimmed().toLower();
    const QString valid = (norm == QLatin1String("stars") || norm == QLatin1String("nova") ||
                           norm == QLatin1String("motes") || norm == QLatin1String("off"))
                              ? norm
                              : QStringLiteral("stars");
    if (valid == state().kiaiBurstStyle) {
        return;
    }
    state().kiaiBurstStyle = valid;
    state().kiaiBubblesEnabled = (valid != QLatin1String("off"));
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/kiaiBurstStyle"), valid);
    settings.setValue(QStringLiteral("visuals/kiaiBubblesEnabled"), state().kiaiBubblesEnabled);
    settings.sync();
    emit visualEffectsChanged();
}

bool AppSettings::kiaiBubblesEnabled() const {
    return state().kiaiBubblesEnabled;
}

void AppSettings::setKiaiBubblesEnabled(bool enabled) {
    setKiaiBurstStyle(enabled ? QStringLiteral("stars") : QStringLiteral("off"));
}

bool AppSettings::crossSourceCompanion() const {
    return state().crossSourceCompanion;
}

void AppSettings::setCrossSourceCompanion(bool enabled) {
    if (enabled == state().crossSourceCompanion) {
        return;
    }
    state().crossSourceCompanion = enabled;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("library/crossSourceCompanion"), enabled);
    settings.sync();
    emit crossSourceCompanionChanged();
}

void AppSettings::resetVisualEffects() {
    SettingsState& s = state();
    s.orbStageScale = 1.0;
    s.orbSpectrumScale = 1.0;
    s.orbBeatIntensity = 1.0;
    s.orbBeatSync = true;
    s.orbRotationSpeed = 1.0;
    s.orbOuterRingSpeed = 1.0;
    s.orbOuterRingDirection = -1;
    s.orbInnerRingSpeed = 1.0;
    s.orbInnerRingDirection = 1;
    s.orbCoverRotationSpeed = 0.0;
    s.orbCoverRotationDirection = 1;
    s.vinylRotationSpeed = 1.0;
    s.vinylRotationDirection = 1;
    s.visualSaturation = 1.0;
    s.orbBarCount = 64;
    s.beatVisualOffsetMs = 0;
    s.orbShowArcs = true;
    s.orbShowPeaks = true;
    s.orbShowParticles = true;
    s.orbShowRipple = true;
    s.orbShowChartNotes = true;
    s.orbChartScrollSpeed = 22.0;
    s.orbChartOpacity = 0.62;
    s.orbOrbitalLyrics = true;
    s.orbLyricsDirection = -1;
    s.orbLyricsDriftSpeed = 1.0;
    s.orbLyricsRadius = 2.02;
    s.orbLyricsFontScale = 1.0;
    s.orbLyricsPitch = 8.5;
    s.orbLyricsRoll = 0.0;
    s.orbLyricsFloat = 1.0;
    s.orbLyricsOpacity = 0.78;
    s.orbLyricsBackOpacity = 0.34;
    s.orbLyricsGlow = 1.0;
    s.orbLyricsShowRails = true;
    s.kiaiLightStyle = QStringLiteral("side");
    s.kiaiLightIntensity = 1.0;
    s.kiaiBurstStyle = QStringLiteral("stars");
    s.kiaiBubblesEnabled = true;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("visuals/orbStageScale"), 1.0);
    settings.setValue(QStringLiteral("visuals/orbSpectrumScale"), 1.0);
    settings.setValue(QStringLiteral("visuals/orbBeatIntensity"), 1.0);
    settings.setValue(QStringLiteral("visuals/orbBeatSync"), true);
    settings.setValue(QStringLiteral("visuals/orbRotationSpeed"), 1.0);
    settings.setValue(QStringLiteral("visuals/orbOuterRingSpeed"), 1.0);
    settings.setValue(QStringLiteral("visuals/orbOuterRingDirection"), -1);
    settings.setValue(QStringLiteral("visuals/orbInnerRingSpeed"), 1.0);
    settings.setValue(QStringLiteral("visuals/orbInnerRingDirection"), 1);
    settings.setValue(QStringLiteral("visuals/orbCoverRotationSpeed"), 0.0);
    settings.setValue(QStringLiteral("visuals/orbCoverRotationDirection"), 1);
    settings.setValue(QStringLiteral("visuals/vinylRotationSpeed"), 1.0);
    settings.setValue(QStringLiteral("visuals/vinylRotationDirection"), 1);
    settings.setValue(QStringLiteral("visuals/visualSaturation"), 1.0);
    settings.setValue(QStringLiteral("visuals/orbBarCount"), 64);
    settings.setValue(QStringLiteral("visuals/beatVisualOffsetMs"), 0);
    settings.setValue(QStringLiteral("visuals/orbShowArcs"), true);
    settings.setValue(QStringLiteral("visuals/orbShowPeaks"), true);
    settings.setValue(QStringLiteral("visuals/orbShowParticles"), true);
    settings.setValue(QStringLiteral("visuals/orbShowRipple"), true);
    settings.setValue(QStringLiteral("visuals/orbShowChartNotes"), true);
    settings.setValue(QStringLiteral("visuals/orbChartScrollSpeed"), 22.0);
    settings.setValue(QStringLiteral("visuals/orbChartOpacity"), 0.62);
    settings.setValue(QStringLiteral("visuals/orbOrbitalLyrics"), true);
    settings.setValue(QStringLiteral("visuals/orbLyricsDirection"), -1);
    settings.setValue(QStringLiteral("visuals/orbLyricsDriftSpeed"), 1.0);
    settings.setValue(QStringLiteral("visuals/orbLyricsRadius"), 2.02);
    settings.setValue(QStringLiteral("visuals/orbLyricsFontScale"), 1.0);
    settings.setValue(QStringLiteral("visuals/orbLyricsPitch"), 8.5);
    settings.setValue(QStringLiteral("visuals/orbLyricsRoll"), 0.0);
    settings.setValue(QStringLiteral("visuals/orbLyricsFloat"), 1.0);
    settings.setValue(QStringLiteral("visuals/orbLyricsOpacity"), 0.78);
    settings.setValue(QStringLiteral("visuals/orbLyricsBackOpacity"), 0.34);
    settings.setValue(QStringLiteral("visuals/orbLyricsGlow"), 1.0);
    settings.setValue(QStringLiteral("visuals/orbLyricsShowRails"), true);
    settings.setValue(QStringLiteral("visuals/kiaiLightStyle"), QStringLiteral("side"));
    settings.setValue(QStringLiteral("visuals/kiaiLightIntensity"), 1.0);
    settings.setValue(QStringLiteral("visuals/kiaiBurstStyle"), QStringLiteral("stars"));
    settings.setValue(QStringLiteral("visuals/kiaiBubblesEnabled"), true);
    settings.sync();
    emit visualEffectsChanged();
}

bool AppSettings::desktopLyricsOpen() const {
    return state().desktopLyricsOpen;
}

void AppSettings::setDesktopLyricsOpen(bool open) {
    if (open == state().desktopLyricsOpen) {
        return;
    }
    state().desktopLyricsOpen = open;
    if (!open) {
        state().desktopLyricsLocked = false;
    }
    emit desktopLyricsChanged();
}

bool AppSettings::desktopLyricsLocked() const {
    return state().desktopLyricsLocked;
}

void AppSettings::setDesktopLyricsLocked(bool locked) {
    if (locked == state().desktopLyricsLocked) {
        return;
    }
    state().desktopLyricsLocked = locked;
    emit desktopLyricsChanged();
}

int AppSettings::desktopLyricsFontSize() const {
    return state().desktopLyricsFontSize;
}

void AppSettings::setDesktopLyricsFontSize(int size) {
    size = std::clamp(size, 18, 48);
    if (size == state().desktopLyricsFontSize) {
        return;
    }
    state().desktopLyricsFontSize = size;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("desktopLyrics/fontSize"), size);
    emit desktopLyricsChanged();
}

int AppSettings::desktopLyricsX() const {
    return state().desktopLyricsX;
}

int AppSettings::desktopLyricsY() const {
    return state().desktopLyricsY;
}

void AppSettings::saveDesktopLyricsPosition(int x, int y) {
    SettingsState& s = state();
    if (s.desktopLyricsX == x && s.desktopLyricsY == y) {
        return;
    }
    s.desktopLyricsX = x;
    s.desktopLyricsY = y;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("desktopLyrics/x"), x);
    settings.setValue(QStringLiteral("desktopLyrics/y"), y);
}

bool AppSettings::miniPlayerOpen() const {
    return state().miniPlayerOpen;
}

void AppSettings::setMiniPlayerOpen(bool open) {
    if (open == state().miniPlayerOpen) {
        return;
    }
    state().miniPlayerOpen = open;
    emit miniPlayerChanged();
}

int AppSettings::miniPlayerX() const {
    return state().miniPlayerX;
}

int AppSettings::miniPlayerY() const {
    return state().miniPlayerY;
}

void AppSettings::saveMiniPlayerPosition(int x, int y) {
    SettingsState& s = state();
    if (s.miniPlayerX == x && s.miniPlayerY == y) {
        return;
    }
    s.miniPlayerX = x;
    s.miniPlayerY = y;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("miniPlayer/x"), x);
    settings.setValue(QStringLiteral("miniPlayer/y"), y);
}

void AppSettings::requestRestoreMainWindow() {
    emit restoreMainWindowRequested();
}

void AppSettings::openTrayMenu(int globalX, int globalY) {
    emit trayMenuRequested(globalX, globalY);
}

void AppSettings::activatePopupWindow(QObject* window) {
    auto* win = qobject_cast<QWindow*>(window);
    if (win == nullptr) {
        return;
    }
    win->show();
    win->raise();
    win->requestActivate();
#ifdef _WIN32
    if (HWND hwnd = reinterpret_cast<HWND>(win->winId())) {
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        SetForegroundWindow(hwnd);
        SetActiveWindow(hwnd);
    }
#endif
}

void AppSettings::detachFloatingWindow(QObject* window) {
    auto* win = qobject_cast<QWindow*>(window);
    if (win == nullptr) {
        return;
    }
    auto applyDetach = [win]() {
        win->setTransientParent(nullptr);
#ifdef _WIN32
        if (HWND hwnd = reinterpret_cast<HWND>(win->winId())) {
            if (GetWindowLongPtrW(hwnd, GWLP_HWNDPARENT) != 0) {
                SetWindowLongPtrW(hwnd, GWLP_HWNDPARENT, 0);
            }
        }
#endif
    };
    applyDetach();
    if (!win->property("_opusDetachedOwnerHook").toBool()) {
        win->setProperty("_opusDetachedOwnerHook", true);
        QObject::connect(win, &QWindow::visibleChanged, win, [win](bool visible) {
            if (visible) {
                win->setTransientParent(nullptr);
#ifdef _WIN32
                if (HWND hwnd = reinterpret_cast<HWND>(win->winId())) {
                    if (GetWindowLongPtrW(hwnd, GWLP_HWNDPARENT) != 0) {
                        SetWindowLongPtrW(hwnd, GWLP_HWNDPARENT, 0);
                    }
                }
#endif
            }
        });
    }
}

bool AppSettings::isPointOnAnyScreen(int x, int y) const {
    const QList<QScreen*> screens = QGuiApplication::screens();
    for (const QScreen* s : screens) {
        if (s == nullptr) {
            continue;
        }
        const QRect g = s->geometry();
        if (x >= g.left() && x <= g.right() && y >= g.top() && y <= g.bottom()) {
            return true;
        }
    }
    return false;
}

QVariantMap AppSettings::screenBoundsAt(int gx, int gy) const {
    const QList<QScreen*> screens = QGuiApplication::screens();
    const QScreen* chosen = nullptr;
    for (const QScreen* s : screens) {
        if (s != nullptr && s->geometry().contains(gx, gy)) {
            chosen = s;
            break;
        }
    }
    if (chosen == nullptr) {
        chosen = QGuiApplication::primaryScreen();
    }
    const QRect avail = chosen != nullptr ? chosen->availableGeometry() : QRect(0, 0, 1920, 1080);
    return {
        {QStringLiteral("x"), avail.x()},
        {QStringLiteral("y"), avail.y()},
        {QStringLiteral("width"), avail.width()},
        {QStringLiteral("height"), avail.height()},
    };
}

void AppSettings::quitApplication() {
    setDesktopLyricsOpen(false);
    setMiniPlayerOpen(false);
    for (QWindow* w : QGuiApplication::allWindows()) {
        if (w != nullptr) {
            w->setProperty("_opusForceQuit", true);
            w->hide();
        }
    }
    QCoreApplication::exit(0);
}

QString AppSettings::systemDiagnostics() const {
    return QStringLiteral("Opus Diagnostics\n"
                          "OS: %1 (%2)\n"
                          "Qt: %3\n"
                          "Theme: %4 | Compact: %5 | Low-Spec: %6 | FPS Cap: %7")
        .arg(QSysInfo::prettyProductName(), QSysInfo::currentCpuArchitecture(),
             QString::fromLatin1(qVersion()), theme(),
             compactList() ? QStringLiteral("on") : QStringLiteral("off"),
             reducedEffects() ? QStringLiteral("on") : QStringLiteral("off"),
             targetFps() > 0 ? QString::number(targetFps()) : QStringLiteral("native"));
}

bool AppSettings::exportSettingsIni(const QUrl& fileUrl) const {
    const QString local = fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString().trimmed();
    if (local.isEmpty()) {
        return false;
    }
    const QFileInfo outInfo(local);
    if (!outInfo.dir().exists() && !QDir().mkpath(outInfo.dir().absolutePath())) {
        return false;
    }
    if (QFile::exists(local) && !QFile::remove(local)) {
        return false;
    }
    QSettings src(settingsFile(), QSettings::IniFormat);
    src.sync();
    QSettings dst(local, QSettings::IniFormat);
    const QStringList keys = src.allKeys();
    for (const QString& key : keys) {
        dst.setValue(key, src.value(key));
    }
    dst.setValue(QStringLiteral("meta/opusSettingsSnapshot"), 1);
    dst.sync();
    return dst.status() == QSettings::NoError && QFileInfo::exists(local);
}

bool AppSettings::importSettingsIni(const QUrl& fileUrl) {
    const QString local = fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString().trimmed();
    if (local.isEmpty() || !QFileInfo::exists(local)) {
        return false;
    }
    QSettings src(local, QSettings::IniFormat);
    src.sync();
    if (src.status() != QSettings::NoError) {
        return false;
    }
    const QStringList keys = src.allKeys();
    if (keys.isEmpty()) {
        return false;
    }
    QSettings dst(settingsFile(), QSettings::IniFormat);
    for (const QString& key : keys) {
        if (key == QLatin1String("meta/opusSettingsSnapshot")) {
            continue;
        }
        dst.setValue(key, src.value(key));
    }
    dst.sync();
    if (dst.status() != QSettings::NoError) {
        return false;
    }

    (void)initStartup({}, {});
    emit themeChanged();
    emit accentThemeChanged();
    emit customThemeChanged();
    emit customBackdropChanged();
    emit compactListChanged();
    emit showRemainingTimeChanged();
    emit closeToTrayChanged();
    emit askOnCloseChanged();
    emit playlistPageSizeChanged();
    emit reducedEffectsChanged();
    emit targetFpsChanged();
    emit songCategoriesChanged();
    emit micaBackdropChanged();
    emit globalHotkeysChanged();
    emit gamepadControlChanged();
    emit obsOverlayChanged();
    emit listenBrainzChanged();
    emit networkProxyChanged();
    emit shortcutsChanged();
    emit lyricsStyleChanged();
    emit nowPlayingLyricsOpenChanged();
    emit coverStyleChanged();
    emit visualEffectsChanged();
    emit desktopLyricsChanged();
    emit miniPlayerChanged();
    return true;
}

void AppSettings::copyToClipboard(const QString& text) const {
    if (QClipboard* cb = QGuiApplication::clipboard()) {
        cb->setText(text);
    }
}

QUrl AppSettings::bundledDocumentUrl(const QString& fileName, const QUrl& fallback) const {
    const QString path = QDir(QCoreApplication::applicationDirPath()).filePath(fileName);
    return QFileInfo::exists(path) ? QUrl::fromLocalFile(path) : fallback;
}

QString AppSettings::logDirectory() {
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + QStringLiteral("/logs");
}

void AppSettings::setWindowClickThrough(QObject* window, bool enabled) {
#ifdef _WIN32
    auto* qwin = qobject_cast<QWindow*>(window);
    if (qwin == nullptr) {
        return;
    }
    auto* hwnd = reinterpret_cast<HWND>(qwin->winId());
    if (hwnd == nullptr) {
        return;
    }
    LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (enabled) {
        exStyle |= (WS_EX_LAYERED | WS_EX_TRANSPARENT);
    } else {
        exStyle &= ~static_cast<LONG_PTR>(WS_EX_TRANSPARENT);
    }
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, exStyle);
#else
    (void)window;
    (void)enabled;
#endif
}

void AppSettings::registerWindowFramePacer(QObject* window) {
    auto* qwin = qobject_cast<QQuickWindow*>(window);
    if (qwin == nullptr) {
        return;
    }
    if (qwin->property("_opusFramePacerAttached").toBool()) {
        return;
    }
    qwin->setProperty("_opusFramePacerAttached", true);
    auto* pacer = new WindowFramePacer(qwin);
    QObject::connect(
        this, &AppSettings::targetFpsChanged, pacer, [pacer] { pacer->wake(); }, Qt::DirectConnection);
}

} // namespace opus::ui
