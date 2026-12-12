// SPDX-License-Identifier: GPL-3.0-or-later
#include "AppSettings.h"

#include "GamepadController.h"
#include "LanguageManager.h"
#include "LibraryModel.h"
#include "PluginManager.h"

#include <gtest/gtest.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QTemporaryDir>
#include <QtGui/QColor>

namespace opus::ui {
namespace {

QCoreApplication& app() {
    static int argc = 1;
    static char name[] = "opus_ui_tests";
    static char* argv[] = {name, nullptr};
    static QCoreApplication instance(argc, argv);
    return instance;
}

class AppSettingsFixture : public ::testing::Test {
protected:
    void SetUp() override {
        app();
        ASSERT_TRUE(m_dir.isValid());
        m_path = m_dir.filePath(QStringLiteral("settings.ini"));
        AppSettings::setFilePathForTests(m_path);
        LanguageManager::applyStartupLanguage(QStringLiteral("system"));
    }

    void TearDown() override { AppSettings::setFilePathForTests({}); }

    QTemporaryDir m_dir;
    QString m_path;
};

TEST_F(AppSettingsFixture, DefaultsToSystemWhenMissing) {
    const QString lang = AppSettings::initStartup({}, {});
    AppSettings settings;
    EXPECT_EQ(settings.theme(), QStringLiteral("system"));
    EXPECT_EQ(lang, QStringLiteral("system"));
}

TEST_F(AppSettingsFixture, ThemeAndLanguagePersistAcrossRestarts) {
    AppSettings settings;
    settings.setTheme(QStringLiteral("dark"));
    LanguageManager langManager;
    langManager.setLanguage(QStringLiteral("ja"));

    // Simulate a fresh start with the same settings file.
    AppSettings::setFilePathForTests(m_path);
    const QString loadedLang = AppSettings::initStartup({}, {});
    EXPECT_EQ(settings.theme(), QStringLiteral("dark"));
    EXPECT_EQ(loadedLang, QStringLiteral("ja"));
}

TEST_F(AppSettingsFixture, CliOverridesDoNotOverwriteSavedSettings) {
    AppSettings settings;
    settings.setTheme(QStringLiteral("light"));
    AppSettings::saveLanguage(QStringLiteral("zh_CN"));

    // Simulate a run with explicit --theme dark --lang en.
    AppSettings::setFilePathForTests(m_path);
    const QString cliLang = AppSettings::initStartup(QStringLiteral("dark"), QStringLiteral("en"));
    EXPECT_EQ(settings.theme(), QStringLiteral("dark"));
    EXPECT_EQ(cliLang, QStringLiteral("en"));

    // Next normal run still reads the saved preferences.
    AppSettings::setFilePathForTests(m_path);
    const QString nextLang = AppSettings::initStartup({}, {});
    EXPECT_EQ(settings.theme(), QStringLiteral("light"));
    EXPECT_EQ(nextLang, QStringLiteral("zh_CN"));
}

TEST_F(AppSettingsFixture, UnknownValuesNormalizeToSystem) {
    AppSettings settings;
    settings.setTheme(QStringLiteral("dark"));
    settings.setTheme(QStringLiteral("neon"));
    EXPECT_EQ(settings.theme(), QStringLiteral("system"));

    const QString loadedLang = AppSettings::initStartup(QStringLiteral("bogus"), QStringLiteral("xx"));
    EXPECT_EQ(settings.theme(), QStringLiteral("system"));
    EXPECT_EQ(loadedLang, QStringLiteral("system"));
}

TEST_F(AppSettingsFixture, LanguageChangeEmitsSignal) {
    LanguageManager manager;
    int emissions = 0;
    QObject::connect(&manager, &LanguageManager::languageChanged, [&emissions] { ++emissions; });

    manager.setLanguage(QStringLiteral("zh_CN"));
    EXPECT_EQ(emissions, 1);
    EXPECT_EQ(manager.language(), QStringLiteral("zh_CN"));
    EXPECT_EQ(manager.effectiveLanguage(), QStringLiteral("zh_CN"));

    // Setting the same language again is a no-op.
    manager.setLanguage(QStringLiteral("zh_CN"));
    EXPECT_EQ(emissions, 1);
}

TEST_F(AppSettingsFixture, DesktopLyricsPreferencesClampAndPersist) {
    AppSettings settings;
    settings.setDesktopLyricsFontSize(99);
    EXPECT_EQ(settings.desktopLyricsFontSize(), 48);
    settings.setDesktopLyricsFontSize(10);
    EXPECT_EQ(settings.desktopLyricsFontSize(), 18);
    settings.setDesktopLyricsFontSize(34);
    settings.saveDesktopLyricsPosition(240, 720);
    settings.setDesktopLyricsOpen(true);
    settings.setDesktopLyricsLocked(true);
    EXPECT_TRUE(settings.desktopLyricsLocked());
    settings.setDesktopLyricsOpen(false);
    EXPECT_FALSE(settings.desktopLyricsLocked());

    // Font size and position survive restart; open/locked always start clean.
    AppSettings::setFilePathForTests(m_path);
    (void)AppSettings::initStartup({}, {});
    EXPECT_EQ(settings.desktopLyricsFontSize(), 34);
    EXPECT_EQ(settings.desktopLyricsX(), 240);
    EXPECT_EQ(settings.desktopLyricsY(), 720);
    EXPECT_FALSE(settings.desktopLyricsOpen());
    EXPECT_FALSE(settings.desktopLyricsLocked());
}

TEST_F(AppSettingsFixture, CompactListAndCloseToTrayPersist) {
    AppSettings settings;
    EXPECT_FALSE(settings.compactList());
    EXPECT_FALSE(settings.closeToTray());
    EXPECT_FALSE(settings.reducedEffects());
    EXPECT_TRUE(settings.showLyricsTranslation());
    settings.setCompactList(true);
    settings.setCloseToTray(true);
    settings.setReducedEffects(true);
    settings.setShowLyricsTranslation(false);

    AppSettings::setFilePathForTests(m_path);
    (void)AppSettings::initStartup({}, {});
    EXPECT_TRUE(settings.compactList());
    EXPECT_TRUE(settings.closeToTray());
    EXPECT_TRUE(settings.reducedEffects());
    EXPECT_FALSE(settings.showLyricsTranslation());

    EXPECT_TRUE(settings.askOnClose());
    EXPECT_EQ(settings.playlistPageSize(), 100);
    settings.setAskOnClose(false);
    settings.setPlaylistPageSize(50);
    AppSettings::setFilePathForTests(m_path);
    (void)AppSettings::initStartup({}, {});
    EXPECT_FALSE(settings.askOnClose());
    EXPECT_EQ(settings.playlistPageSize(), 50);
    settings.setPlaylistPageSize(0);
    EXPECT_EQ(settings.playlistPageSize(), 0);
    settings.setPlaylistPageSize(999);
    EXPECT_EQ(settings.playlistPageSize(), 100);
}

TEST_F(AppSettingsFixture, MiniPlayerPositionPersistsAndStartsClosed) {
    AppSettings settings;
    EXPECT_FALSE(settings.miniPlayerOpen());
    settings.setMiniPlayerOpen(true);
    EXPECT_TRUE(settings.miniPlayerOpen());
    settings.saveMiniPlayerPosition(1200, 860);

    AppSettings::setFilePathForTests(m_path);
    (void)AppSettings::initStartup({}, {});
    EXPECT_FALSE(settings.miniPlayerOpen());
    EXPECT_EQ(settings.miniPlayerX(), 1200);
    EXPECT_EQ(settings.miniPlayerY(), 860);
}

TEST_F(AppSettingsFixture, AccentThemeAndObsOverlayPersist) {
    AppSettings settings;
    EXPECT_EQ(settings.accentTheme(), QStringLiteral("crimson"));
    EXPECT_FALSE(settings.obsOverlayEnabled());
    EXPECT_EQ(settings.obsOverlayPort(), 47290);

    settings.setAccentTheme(QStringLiteral("bogus"));
    EXPECT_EQ(settings.accentTheme(), QStringLiteral("crimson"));
    settings.setAccentTheme(QStringLiteral("ocean"));
    settings.setObsOverlayEnabled(true);
    settings.setObsOverlayPort(48123);
    settings.setCustomBackdropPath(QStringLiteral("D:/Wallpapers/Night.png"));
    settings.setCustomBackdropOpacity(0.99);
    EXPECT_DOUBLE_EQ(settings.customBackdropOpacity(), 0.55);
    settings.setCustomBackdropOpacity(0.24);

    AppSettings::setFilePathForTests(m_path);
    (void)AppSettings::initStartup({}, {});
    EXPECT_EQ(settings.accentTheme(), QStringLiteral("ocean"));
    EXPECT_TRUE(settings.obsOverlayEnabled());
    EXPECT_EQ(settings.obsOverlayPort(), 48123);
    EXPECT_EQ(settings.customBackdropPath(), QStringLiteral("D:/Wallpapers/Night.png"));
    EXPECT_DOUBLE_EQ(settings.customBackdropOpacity(), 0.24);
}

TEST_F(AppSettingsFixture, CustomThemeJsonExportImportAndClearRoundTrip) {
    AppSettings settings;
    const QUrl themeUrl = QUrl::fromLocalFile(m_dir.filePath(QStringLiteral("midnight-sakura.json")));
    ASSERT_TRUE(settings.exportCustomThemeJson(
        themeUrl, {{QStringLiteral("accent"), QColor(QStringLiteral("#ff5c8a"))},
                   {QStringLiteral("bgWindow"), QColor(QStringLiteral("#121018"))},
                   {QStringLiteral("surfaceSidebar"), QColor(QStringLiteral("#191522"))},
                   {QStringLiteral("surfaceContent"), QColor(QStringLiteral("#221d2e"))}}));

    ASSERT_TRUE(settings.importCustomThemeJson(themeUrl));
    EXPECT_EQ(settings.customThemeName(), QStringLiteral("Opus Custom Theme"));
    EXPECT_EQ(settings.customTheme().value(QStringLiteral("accent")).toString(), QStringLiteral("#ff5c8a"));
    EXPECT_EQ(settings.customTheme().value(QStringLiteral("bgWindow")).toString(), QStringLiteral("#121018"));

    // Reload from INI to prove persistence.
    AppSettings::setFilePathForTests(m_path);
    const auto reloaded = AppSettings::initStartup({}, {});
    (void)reloaded;
    AppSettings reloadedSettings;
    EXPECT_EQ(reloadedSettings.customTheme().value(QStringLiteral("surfaceSidebar")).toString(),
              QStringLiteral("#191522"));
    EXPECT_EQ(reloadedSettings.customTheme().value(QStringLiteral("surfaceContent")).toString(),
              QStringLiteral("#221d2e"));

    // Clear restores native theme tokens cleanly.
    settings.clearCustomTheme();
    EXPECT_TRUE(settings.customThemeName().isEmpty());
    EXPECT_TRUE(settings.customTheme().value(QStringLiteral("accent")).toString().isEmpty());
}

TEST_F(AppSettingsFixture, ListenBrainzAndNetworkProxyPersistAndParse) {
    AppSettings settings;
    EXPECT_FALSE(settings.listenBrainzEnabled());
    EXPECT_EQ(settings.listenBrainzServerUrl(), QStringLiteral("https://api.listenbrainz.org"));
    EXPECT_EQ(AppSettings::parseNetworkProxy(QString()).type(), QNetworkProxy::NoProxy);

    settings.setListenBrainzEnabled(true);
    settings.setListenBrainzToken(QStringLiteral("  my-token-123  "));
    settings.setListenBrainzServerUrl(QStringLiteral("https://maloja.example.com/"));
    settings.setNetworkProxyUrl(QStringLiteral("socks5://user:pass@127.0.0.1:1080"));

    AppSettings::setFilePathForTests(m_path);
    const auto lang = AppSettings::initStartup({}, {});
    (void)lang;
    AppSettings reloaded;
    EXPECT_TRUE(reloaded.listenBrainzEnabled());
    EXPECT_EQ(reloaded.listenBrainzToken(), QStringLiteral("my-token-123"));
    EXPECT_EQ(reloaded.listenBrainzServerUrl(), QStringLiteral("https://maloja.example.com"));
    EXPECT_EQ(reloaded.networkProxyUrl(), QStringLiteral("socks5://user:pass@127.0.0.1:1080"));

    const QNetworkProxy socks = AppSettings::parseNetworkProxy(reloaded.networkProxyUrl());
    EXPECT_EQ(socks.type(), QNetworkProxy::Socks5Proxy);
    EXPECT_EQ(socks.hostName(), QStringLiteral("127.0.0.1"));
    EXPECT_EQ(socks.port(), 1080);
    EXPECT_EQ(socks.user(), QStringLiteral("user"));
    EXPECT_EQ(socks.password(), QStringLiteral("pass"));

    const QNetworkProxy http = AppSettings::parseNetworkProxy(QStringLiteral("http://proxy.local:8888"));
    EXPECT_EQ(http.type(), QNetworkProxy::HttpProxy);
    EXPECT_EQ(http.hostName(), QStringLiteral("proxy.local"));
    EXPECT_EQ(http.port(), 8888);
}

TEST_F(AppSettingsFixture, CustomKeyboardShortcutsPersistSwapConflictsAndReset) {
    AppSettings settings;
    EXPECT_EQ(settings.shortcutFor(QStringLiteral("commandPalette")), QStringLiteral("Ctrl+K"));
    EXPECT_EQ(settings.shortcutFor(QStringLiteral("queue")), QStringLiteral("Ctrl+Q"));
    EXPECT_EQ(settings.shortcutFor(QStringLiteral("toggleFullScreen")), QStringLiteral("F11"));
    EXPECT_TRUE(settings.keyEventToSequence(Qt::Key_Control, Qt::ControlModifier).isEmpty());
    EXPECT_TRUE(settings.keyEventToSequence(Qt::Key_Escape, Qt::NoModifier).isEmpty());
    EXPECT_EQ(settings.keyEventToSequence(Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier),
              QStringLiteral("Ctrl+Shift+P"));

    // Custom rebind to a free key combo.
    ASSERT_TRUE(settings.setShortcut(QStringLiteral("commandPalette"), QStringLiteral("Ctrl+Shift+P")));
    EXPECT_EQ(settings.shortcutFor(QStringLiteral("commandPalette")), QStringLiteral("Ctrl+Shift+P"));

    // Rebinding to an already-used key combo swaps cleanly so nothing becomes unbound or duplicated.
    ASSERT_TRUE(settings.setShortcut(QStringLiteral("queue"), QStringLiteral("Ctrl+Shift+P")));
    EXPECT_EQ(settings.shortcutFor(QStringLiteral("queue")), QStringLiteral("Ctrl+Shift+P"));
    EXPECT_EQ(settings.shortcutFor(QStringLiteral("commandPalette")), QStringLiteral("Ctrl+Q"));

    // Reload from INI to verify persistence.
    AppSettings::setFilePathForTests(m_path);
    const auto lang = AppSettings::initStartup({}, {});
    (void)lang;
    AppSettings reloaded;
    EXPECT_EQ(reloaded.shortcutFor(QStringLiteral("queue")), QStringLiteral("Ctrl+Shift+P"));
    EXPECT_EQ(reloaded.shortcutFor(QStringLiteral("commandPalette")), QStringLiteral("Ctrl+Q"));

    // Reset restores factory defaults cleanly.
    reloaded.resetShortcuts();
    EXPECT_EQ(reloaded.shortcutFor(QStringLiteral("commandPalette")), QStringLiteral("Ctrl+K"));
    EXPECT_EQ(reloaded.shortcutFor(QStringLiteral("queue")), QStringLiteral("Ctrl+Q"));
}

TEST_F(AppSettingsFixture, GamepadControlPersistsAndDecodesEdgeTriggeredButtons) {
    AppSettings settings;
    EXPECT_TRUE(settings.gamepadControl());
    settings.setGamepadControl(false);
    EXPECT_FALSE(settings.gamepadControl());

    AppSettings::setFilePathForTests(m_path);
    const auto lang = AppSettings::initStartup({}, {});
    (void)lang;
    AppSettings reloaded;
    EXPECT_FALSE(reloaded.gamepadControl());

    // Rising edge triggers once; holding the button does NOT fire again.
    const auto pressA = GamepadController::decodeActions(0u, GamepadController::kButtonA);
    ASSERT_EQ(pressA.size(), 1u);
    EXPECT_EQ(pressA[0], GamepadAction::PlayPause);
    EXPECT_TRUE(
        GamepadController::decodeActions(GamepadController::kButtonA, GamepadController::kButtonA).empty());

    // Simultaneous LB + D-Pad Up triggers Previous and VolumeUp cleanly.
    const auto combo = GamepadController::decodeActions(
        0u, static_cast<std::uint16_t>(GamepadController::kLeftShoulder | GamepadController::kDpadUp |
                                       GamepadController::kButtonY));
    ASSERT_EQ(combo.size(), 3u);
    EXPECT_EQ(combo[0], GamepadAction::Previous);
    EXPECT_EQ(combo[1], GamepadAction::VolumeUp);
    EXPECT_EQ(combo[2], GamepadAction::ToggleNowPlaying);
}

TEST_F(AppSettingsFixture, ExportAndImportSettingsIniRoundTrip) {
    AppSettings settings;
    settings.setTheme(QStringLiteral("dark"));
    settings.setAccentTheme(QStringLiteral("emerald"));
    settings.setCompactList(true);
    settings.setLyricsFontScale(1.25);
    settings.setNowPlayingLyricsOpen(false);
    settings.setCoverStyle(QStringLiteral("orb"));
    ASSERT_TRUE(settings.setShortcut(QStringLiteral("commandPalette"), QStringLiteral("Ctrl+Shift+K")));

    const QString snapshotPath = m_dir.filePath(QStringLiteral("opus-snapshot.ini"));
    ASSERT_TRUE(settings.exportSettingsIni(QUrl::fromLocalFile(snapshotPath)));

    // Mutate local state and verify importing the snapshot restores all saved values live.
    settings.setTheme(QStringLiteral("light"));
    settings.setAccentTheme(QStringLiteral("crimson"));
    settings.setCompactList(false);
    settings.setLyricsFontScale(0.85);
    settings.setNowPlayingLyricsOpen(true);
    settings.setCoverStyle(QStringLiteral("square"));
    settings.resetShortcuts();

    ASSERT_TRUE(settings.importSettingsIni(QUrl::fromLocalFile(snapshotPath)));
    EXPECT_EQ(settings.theme(), QStringLiteral("dark"));
    EXPECT_EQ(settings.accentTheme(), QStringLiteral("emerald"));
    EXPECT_TRUE(settings.compactList());
    EXPECT_DOUBLE_EQ(settings.lyricsFontScale(), 1.25);
    EXPECT_FALSE(settings.nowPlayingLyricsOpen());
    EXPECT_EQ(settings.coverStyle(), QStringLiteral("orb"));
    EXPECT_EQ(settings.shortcutFor(QStringLiteral("commandPalette")), QStringLiteral("Ctrl+Shift+K"));

    // Non-existent snapshot fails safely without touching state.
    EXPECT_FALSE(
        settings.importSettingsIni(QUrl::fromLocalFile(m_dir.filePath(QStringLiteral("missing.ini")))));
}

TEST_F(AppSettingsFixture, ExtensibleCoverThemeRegistryAndIndependentRotations) {
    QTemporaryDir emptyThemes;
    ASSERT_TRUE(emptyThemes.isValid());
    AppSettings::setThemesDirForTests(emptyThemes.path());

    AppSettings settings;
    EXPECT_EQ(settings.availableCoverStyles().size(), 4);

    // Built-in ids cannot be overwritten by extensions.
    EXPECT_FALSE(settings.registerCoverStyle(
        {{QStringLiteral("id"), QStringLiteral("orb")}, {QStringLiteral("name"), QStringLiteral("Hijack")}}));
    EXPECT_FALSE(settings.registerCoverStyle({{QStringLiteral("id"), QStringLiteral("prism")},
                                              {QStringLiteral("name"), QStringLiteral("Hijack")}}));

    // Extension theme registers cleanly, can be selected, and falls back to square when unregistered.
    ASSERT_TRUE(
        settings.registerCoverStyle({{QStringLiteral("id"), QStringLiteral("ext.cassette")},
                                     {QStringLiteral("name"), QStringLiteral("Retro Cassette")},
                                     {QStringLiteral("description"), QStringLiteral("Dual-reel tape")},
                                     {QStringLiteral("source"), QStringLiteral("cassette-plugin")}}));
    EXPECT_EQ(settings.availableCoverStyles().size(), 5);
    settings.setCoverStyle(QStringLiteral("ext.cassette"));
    EXPECT_EQ(settings.coverStyle(), QStringLiteral("ext.cassette"));
    EXPECT_EQ(
        settings.coverStyleEntry(QStringLiteral("ext.cassette")).value(QStringLiteral("name")).toString(),
        QStringLiteral("Retro Cassette"));

    // Independent outer/inner/cover/vinyl rotation speeds & CW/CCW directions persist and reset cleanly.
    settings.setOrbOuterRingSpeed(1.80);
    settings.setOrbOuterRingDirection(1);
    settings.setOrbInnerRingSpeed(0.60);
    settings.setOrbInnerRingDirection(-1);
    settings.setOrbCoverRotationSpeed(1.25);
    settings.setOrbCoverRotationDirection(-1);
    settings.setVinylRotationSpeed(1.50);
    settings.setVinylRotationDirection(-1);

    AppSettings::setFilePathForTests(m_path);
    (void)AppSettings::initStartup({}, {});
    EXPECT_EQ(settings.coverStyle(), QStringLiteral("ext.cassette"));
    EXPECT_DOUBLE_EQ(settings.orbOuterRingSpeed(), 1.80);
    EXPECT_EQ(settings.orbOuterRingDirection(), 1);
    EXPECT_DOUBLE_EQ(settings.orbInnerRingSpeed(), 0.60);
    EXPECT_EQ(settings.orbInnerRingDirection(), -1);
    EXPECT_DOUBLE_EQ(settings.orbCoverRotationSpeed(), 1.25);
    EXPECT_EQ(settings.orbCoverRotationDirection(), -1);
    EXPECT_DOUBLE_EQ(settings.vinylRotationSpeed(), 1.50);
    EXPECT_EQ(settings.vinylRotationDirection(), -1);

    settings.resetVisualEffects();
    EXPECT_DOUBLE_EQ(settings.orbOuterRingSpeed(), 1.0);
    EXPECT_EQ(settings.orbOuterRingDirection(), -1);
    EXPECT_DOUBLE_EQ(settings.orbInnerRingSpeed(), 1.0);
    EXPECT_EQ(settings.orbInnerRingDirection(), 1);
    EXPECT_DOUBLE_EQ(settings.orbCoverRotationSpeed(), 0.0);
    EXPECT_EQ(settings.orbCoverRotationDirection(), 1);
    EXPECT_DOUBLE_EQ(settings.vinylRotationSpeed(), 1.0);
    EXPECT_EQ(settings.vinylRotationDirection(), 1);

    // Re-registering and unregistering the active extension falls back cleanly to "square".
    ASSERT_TRUE(settings.registerCoverStyle({{QStringLiteral("id"), QStringLiteral("ext.cassette")},
                                             {QStringLiteral("name"), QStringLiteral("Retro Cassette")}}));
    settings.setCoverStyle(QStringLiteral("ext.cassette"));
    EXPECT_TRUE(settings.unregisterCoverStyle(QStringLiteral("ext.cassette")));
    EXPECT_EQ(settings.coverStyle(), QStringLiteral("square"));
    AppSettings::setThemesDirForTests({});
}

TEST_F(AppSettingsFixture, DiskExtensionThemesConfinePathsAndInstallSample) {
    QTemporaryDir themesDir;
    ASSERT_TRUE(themesDir.isValid());
    AppSettings::setThemesDirForTests(themesDir.path());

    // Write a malicious traversal theme + corrupt manifest; both MUST be ignored safely.
    const QString evilDir = QDir(themesDir.path()).filePath(QStringLiteral("evil"));
    ASSERT_TRUE(QDir().mkpath(evilDir));
    QFile outsideQml(QDir(themesDir.path()).filePath(QStringLiteral("escape.qml")));
    ASSERT_TRUE(outsideQml.open(QIODevice::WriteOnly));
    outsideQml.write("import QtQuick\nItem {}\n");
    outsideQml.close();
    QFile evilManifest(QDir(evilDir).filePath(QStringLiteral("manifest.json")));
    ASSERT_TRUE(evilManifest.open(QIODevice::WriteOnly));
    evilManifest.write(R"({"id":"ext.evil","name":"Evil","entry":"../escape.qml"})");
    evilManifest.close();

    const QString brokenDir = QDir(themesDir.path()).filePath(QStringLiteral("broken"));
    ASSERT_TRUE(QDir().mkpath(brokenDir));
    QFile brokenManifest(QDir(brokenDir).filePath(QStringLiteral("manifest.json")));
    ASSERT_TRUE(brokenManifest.open(QIODevice::WriteOnly));
    brokenManifest.write("{not-valid-json");
    brokenManifest.close();

    AppSettings settings;
    settings.reloadExtensionThemes();
    EXPECT_EQ(settings.availableCoverStyles().size(), 4);

    // Installing the official Retro Cassette sample theme adds a valid theme-pack entry.
    ASSERT_TRUE(settings.installSampleVisualTheme());
    EXPECT_EQ(settings.availableCoverStyles().size(), 5);
    const QVariantMap entry = settings.coverStyleEntry(QStringLiteral("ext.retro-cassette"));
    EXPECT_EQ(entry.value(QStringLiteral("name")).toString(), QStringLiteral("Retro Cassette Deck"));
    EXPECT_TRUE(entry.value(QStringLiteral("qmlSource")).toString().startsWith(QStringLiteral("file://")));
    AppSettings::setThemesDirForTests({});
}

TEST_F(AppSettingsFixture, CrossSourceCompanionMatchingScoresAndRejectsMismatches) {
    // Matches local FLAC/WAV against osu! chart with "(feat. ...)" suffix and collaborative artist list.
    const int deityScore = LibraryModel::companionMatchScore(
        QStringLiteral("Deity Mode"), QStringLiteral("ReeK,Asatsumei,L4hee"), 270.0, QStringLiteral("osu"),
        QStringLiteral("Deity Mode (feat. L4hee)"), QStringLiteral("ReeK & Asatsumei"), 269.0, true, false);
    EXPECT_GT(deityScore, 60);

    // Rejects TV-size vs full-version duration mismatch (> 12 s delta).
    const int tvMismatch = LibraryModel::companionMatchScore(
        QStringLiteral("Bluenation"), QStringLiteral("yaseta"), 255.0, QStringLiteral("osu"),
        QStringLiteral("Bluenation"), QStringLiteral("yaseta"), 90.0, true, true);
    EXPECT_EQ(tvMismatch, 0);

    // Rejects non-rhythm-game folder entries as companions.
    const int folderReject = LibraryModel::companionMatchScore(
        QStringLiteral("Bluenation"), QStringLiteral("yaseta"), 255.0, QStringLiteral("folder"),
        QStringLiteral("Bluenation"), QStringLiteral("yaseta"), 255.0, false, false);
    EXPECT_EQ(folderReject, 0);

    // Matches cross-script CJK artist vs Romanized Malody/osu! chart when title & duration match tightly.
    const int crossScript = LibraryModel::companionMatchScore(
        QStringLiteral("bloom"), QStringLiteral("三木谷奈々"), 299.7, QStringLiteral("malody"),
        QStringLiteral("bloom"), QStringLiteral("Sakuraba Ema (Mikitani Nana)"), 299.2, false, false);
    EXPECT_GT(crossScript, 0);

    // Rejects same-script different artists even when title & duration match.
    const int diffLatinArtist = LibraryModel::companionMatchScore(
        QStringLiteral("bloom"), QStringLiteral("Artist One"), 299.7, QStringLiteral("malody"),
        QStringLiteral("bloom"), QStringLiteral("Artist Two"), 299.2, false, false);
    EXPECT_EQ(diffLatinArtist, 0);
}

TEST_F(AppSettingsFixture, LrclibPluginInstallsDisabledWithNetworkPermission) {
    QTemporaryDir pluginDir;
    ASSERT_TRUE(pluginDir.isValid());
    PluginManager::setPluginsDirForTests(pluginDir.path());
    PluginManager pm;
    ASSERT_TRUE(pm.installLrclibPlugin());
    const QVariantList list = pm.plugins();
    ASSERT_EQ(list.size(), 1);
    const QVariantMap p = list.first().toMap();
    EXPECT_EQ(p.value(QStringLiteral("id")).toString(), QStringLiteral("lrclib-lyrics"));
    EXPECT_FALSE(p.value(QStringLiteral("enabled")).toBool());
    EXPECT_TRUE(p.value(QStringLiteral("permissions")).toStringList().contains(QStringLiteral("network")));
    PluginManager::setPluginsDirForTests({});
}

TEST_F(AppSettingsFixture, TargetFpsNormalizesPersistsAndComputesPacerInterval) {
    AppSettings settings;
    EXPECT_EQ(settings.targetFps(), 0); // Default: Follow Screen (Native VSync)
    EXPECT_EQ(settings.shortcutFor(QStringLiteral("locateTrack")), QStringLiteral("Ctrl+G"));

    EXPECT_EQ(AppSettings::normalizeTargetFps(-10), 0);
    EXPECT_EQ(AppSettings::normalizeTargetFps(0), 0);
    EXPECT_EQ(AppSettings::normalizeTargetFps(30), 30);
    EXPECT_EQ(AppSettings::normalizeTargetFps(45), 30);
    EXPECT_EQ(AppSettings::normalizeTargetFps(60), 60);
    EXPECT_EQ(AppSettings::normalizeTargetFps(75), 60);
    EXPECT_EQ(AppSettings::normalizeTargetFps(120), 120);
    EXPECT_EQ(AppSettings::normalizeTargetFps(240), 120);

    EXPECT_EQ(AppSettings::framePacerIntervalUs(0), 0);
    EXPECT_EQ(AppSettings::framePacerIntervalUs(30), 33333);
    EXPECT_EQ(AppSettings::framePacerIntervalUs(60), 16666);
    EXPECT_EQ(AppSettings::framePacerIntervalUs(120), 8333);

    settings.setTargetFps(60);
    EXPECT_EQ(settings.targetFps(), 60);

    AppSettings::setFilePathForTests(m_path);
    const auto lang = AppSettings::initStartup({}, {});
    (void)lang;
    AppSettings reloaded;
    EXPECT_EQ(reloaded.targetFps(), 60);

    reloaded.setTargetFps(0);
    EXPECT_EQ(reloaded.targetFps(), 0);
}

TEST_F(AppSettingsFixture, SongCategoriesAndOrbBeatSyncPersistAndReset) {
    AppSettings settings;
    EXPECT_TRUE(settings.showFolderCategories());
    EXPECT_EQ(settings.enabledBuiltinCategories(),
              (QStringList{QStringLiteral("lossless"), QStringLiteral("unheard")}));
    EXPECT_TRUE(settings.customSongCategories().isEmpty());
    EXPECT_TRUE(settings.orbBeatSync());

    settings.setShowFolderCategories(false);
    EXPECT_TRUE(settings.toggleBuiltinCategory(QStringLiteral("highBpm")));
    EXPECT_FALSE(settings.toggleBuiltinCategory(QStringLiteral("unheard")));
    const QString catId =
        settings.addCustomSongCategory(QStringLiteral("Ballads"), QStringLiteral("bpm:60..100"));
    ASSERT_FALSE(catId.isEmpty());
    EXPECT_EQ(AppSettings::customSongCategoryQuery(catId), QStringLiteral("bpm:60..100"));

    settings.setOrbBeatSync(false);
    EXPECT_FALSE(settings.orbBeatSync());

    AppSettings::setFilePathForTests(m_path);
    const auto lang = AppSettings::initStartup({}, {});
    (void)lang;
    AppSettings reloaded;
    EXPECT_FALSE(reloaded.showFolderCategories());
    EXPECT_EQ(reloaded.enabledBuiltinCategories(),
              (QStringList{QStringLiteral("lossless"), QStringLiteral("highBpm")}));
    ASSERT_EQ(reloaded.customSongCategories().size(), 1);
    EXPECT_EQ(AppSettings::customSongCategoryQuery(catId), QStringLiteral("bpm:60..100"));
    EXPECT_FALSE(reloaded.orbBeatSync());

    EXPECT_TRUE(reloaded.removeCustomSongCategory(catId));
    EXPECT_TRUE(reloaded.customSongCategories().isEmpty());
    EXPECT_TRUE(AppSettings::customSongCategoryQuery(catId).isEmpty());

    reloaded.resetSongCategories();
    EXPECT_TRUE(reloaded.showFolderCategories());
    EXPECT_EQ(reloaded.enabledBuiltinCategories(),
              (QStringList{QStringLiteral("lossless"), QStringLiteral("unheard")}));

    reloaded.resetVisualEffects();
    EXPECT_TRUE(reloaded.orbBeatSync());
}

} // namespace
} // namespace opus::ui
