// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtCore/QUrl>
#include <QtCore/QVariantList>
#include <QtCore/QVariantMap>
#include <QtNetwork/QNetworkProxy>
#include <QtQml/qqmlregistration.h>

namespace opus::ui {

/// Persists interface preferences (appearance, language) in settings.ini.
/// Command-line overrides (--theme, --lang) apply for the current run without overwriting saved values.
/// [thread: ui]
class AppSettings : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(QString theme READ theme WRITE setTheme NOTIFY themeChanged)
    Q_PROPERTY(QString accentTheme READ accentTheme WRITE setAccentTheme NOTIFY accentThemeChanged)
    /// Optional user-imported custom JSON theme name (empty = native Opus theme).
    Q_PROPERTY(QString customThemeName READ customThemeName NOTIFY customThemeChanged)
    /// Custom JSON theme color map: { name, accent, bgWindow, surfaceSidebar, surfaceContent }.
    Q_PROPERTY(QVariantMap customTheme READ customTheme NOTIFY customThemeChanged)
    Q_PROPERTY(QString customBackdropPath READ customBackdropPath WRITE setCustomBackdropPath NOTIFY
                   customBackdropChanged)
    Q_PROPERTY(QUrl customBackdropUrl READ customBackdropUrl NOTIFY customBackdropChanged)
    Q_PROPERTY(double customBackdropOpacity READ customBackdropOpacity WRITE setCustomBackdropOpacity NOTIFY
                   customBackdropChanged)
    Q_PROPERTY(bool compactList READ compactList WRITE setCompactList NOTIFY compactListChanged)
    Q_PROPERTY(bool showRemainingTime READ showRemainingTime WRITE setShowRemainingTime NOTIFY
                   showRemainingTimeChanged)
    Q_PROPERTY(bool closeToTray READ closeToTray WRITE setCloseToTray NOTIFY closeToTrayChanged)
    /// When true, closing the main window prompts to minimize to system tray or quit completely.
    Q_PROPERTY(bool askOnClose READ askOnClose WRITE setAskOnClose NOTIFY askOnCloseChanged)
    /// Tracks displayed per page on large playlists: 0 = Unlimited, or 10, 20, 50, 100, 200, 500.
    Q_PROPERTY(
        int playlistPageSize READ playlistPageSize WRITE setPlaylistPageSize NOTIFY playlistPageSizeChanged)
    Q_PROPERTY(bool reducedEffects READ reducedEffects WRITE setReducedEffects NOTIFY reducedEffectsChanged)
    /// Display render frame rate cap in FPS: 0 = Native VSync (follow monitor), 120, 60, or 30.
    Q_PROPERTY(int targetFps READ targetFps WRITE setTargetFps NOTIFY targetFpsChanged)
    /// Automatically show Songs-page category chips matching added library folders & detected sources.
    Q_PROPERTY(bool showFolderCategories READ showFolderCategories WRITE setShowFolderCategories NOTIFY
                   songCategoriesChanged)
    /// Built-in Songs-page filter chips enabled by the user (default: lossless, unheard).
    Q_PROPERTY(QStringList enabledBuiltinCategories READ enabledBuiltinCategories WRITE
                   setEnabledBuiltinCategories NOTIFY songCategoriesChanged)
    /// User-defined Songs-page category chips (`{ id, name, query }`), evaluated via SmartQuery.
    Q_PROPERTY(QVariantList customSongCategories READ customSongCategories NOTIFY songCategoriesChanged)
    Q_PROPERTY(bool micaBackdrop READ micaBackdrop WRITE setMicaBackdrop NOTIFY micaBackdropChanged)
    Q_PROPERTY(bool globalHotkeys READ globalHotkeys WRITE setGlobalHotkeys NOTIFY globalHotkeysChanged)
    Q_PROPERTY(bool gamepadControl READ gamepadControl WRITE setGamepadControl NOTIFY gamepadControlChanged)
    Q_PROPERTY(
        bool obsOverlayEnabled READ obsOverlayEnabled WRITE setObsOverlayEnabled NOTIFY obsOverlayChanged)
    Q_PROPERTY(bool obsOverlayLan READ obsOverlayLan WRITE setObsOverlayLan NOTIFY obsOverlayChanged)
    Q_PROPERTY(int obsOverlayPort READ obsOverlayPort WRITE setObsOverlayPort NOTIFY obsOverlayChanged)
    Q_PROPERTY(QString remotePin READ remotePin CONSTANT)
    /// Opt-in ListenBrainz / Maloja scrobbling (disabled by default; zero network traffic when off).
    Q_PROPERTY(bool listenBrainzEnabled READ listenBrainzEnabled WRITE setListenBrainzEnabled NOTIFY
                   listenBrainzChanged)
    Q_PROPERTY(QString listenBrainzToken READ listenBrainzToken WRITE setListenBrainzToken NOTIFY
                   listenBrainzChanged)
    Q_PROPERTY(QString listenBrainzServerUrl READ listenBrainzServerUrl WRITE setListenBrainzServerUrl NOTIFY
                   listenBrainzChanged)
    /// Optional HTTP or SOCKS5 proxy URL (e.g. http://127.0.0.1:8080, socks5://127.0.0.1:1080). Empty =
    /// direct.
    Q_PROPERTY(
        QString networkProxyUrl READ networkProxyUrl WRITE setNetworkProxyUrl NOTIFY networkProxyChanged)
    /// Maximum disk budget (in MiB) for the LRU online audio stream cache (0 = disabled, default 512).
    Q_PROPERTY(
        int streamCacheMaxMb READ streamCacheMaxMb WRITE setStreamCacheMaxMb NOTIFY onlineEnrichmentChanged)
    /// Selectable legal public online data sources for lyrics, covers, metadata & artist info.
    Q_PROPERTY(bool onlineSourceLrclib READ onlineSourceLrclib WRITE setOnlineSourceLrclib NOTIFY
                   onlineEnrichmentChanged)
    Q_PROPERTY(bool onlineSourceMusicBrainz READ onlineSourceMusicBrainz WRITE setOnlineSourceMusicBrainz
                   NOTIFY onlineEnrichmentChanged)
    Q_PROPERTY(bool onlineSourceItunes READ onlineSourceItunes WRITE setOnlineSourceItunes NOTIFY
                   onlineEnrichmentChanged)
    Q_PROPERTY(bool onlineSourceWikipedia READ onlineSourceWikipedia WRITE setOnlineSourceWikipedia NOTIFY
                   onlineEnrichmentChanged)
    Q_PROPERTY(bool onlineSourcePlugins READ onlineSourcePlugins WRITE setOnlineSourcePlugins NOTIFY
                   onlineEnrichmentChanged)
    /// Strictly opt-in background auto-fetch on play (both default false).
    Q_PROPERTY(bool onlineAutoFetchLyrics READ onlineAutoFetchLyrics WRITE setOnlineAutoFetchLyrics NOTIFY
                   onlineEnrichmentChanged)
    Q_PROPERTY(bool onlineAutoFetchCover READ onlineAutoFetchCover WRITE setOnlineAutoFetchCover NOTIFY
                   onlineEnrichmentChanged)
    /// Customizable in-app keyboard shortcuts map (`actionId -> QKeySequence portable string`).
    Q_PROPERTY(QVariantMap shortcuts READ shortcuts NOTIFY shortcutsChanged)
    Q_PROPERTY(QString lyricsStyle READ lyricsStyle WRITE setLyricsStyle NOTIFY lyricsStyleChanged)
    /// In-app Now Playing lyrics font size scale multiplier in [0.75, 1.50] (default 1.0).
    Q_PROPERTY(double lyricsFontScale READ lyricsFontScale WRITE setLyricsFontScale NOTIFY lyricsStyleChanged)
    /// Whether the in-app Now Playing lyrics pane is expanded (true) or collapsed (false).
    Q_PROPERTY(bool nowPlayingLyricsOpen READ nowPlayingLyricsOpen WRITE setNowPlayingLyricsOpen NOTIFY
                   nowPlayingLyricsOpenChanged)
    /// Whether to display bilingual lyric translations (from LRC or on-demand online translation).
    Q_PROPERTY(bool showLyricsTranslation READ showLyricsTranslation WRITE setShowLyricsTranslation NOTIFY
                   lyricsStyleChanged)
    /// Whether to display generated Japanese Romaji readings alongside Japanese lyric lines for sing-along.
    Q_PROPERTY(
        bool showRomajiLyrics READ showRomajiLyrics WRITE setShowRomajiLyrics NOTIFY lyricsStyleChanged)
    /// Whether Japanese Romaji is aligned word-by-word above each Japanese word (Ruby/Furigana) vs flat line.
    Q_PROPERTY(bool romajiAligned READ romajiAligned WRITE setRomajiAligned NOTIFY lyricsStyleChanged)
    /// Active Now Playing cover/visual theme id ("square", "orb", "vinyl", or an extension-registered id).
    Q_PROPERTY(QString coverStyle READ coverStyle WRITE setCoverStyle NOTIFY coverStyleChanged)
    /// Data-driven list of all built-in and extension-registered Now Playing cover/visual themes.
    Q_PROPERTY(QVariantList availableCoverStyles READ availableCoverStyles NOTIFY coverStylesChanged)
    /// User directory scanned for visual theme extension packs (`<dir>/<id>/manifest.json`).
    Q_PROPERTY(QString themesDirectory READ themesDirectory CONSTANT)
    /// Beat Orb full-stage diameter scale multiplier in [0.60, 1.40] (default 1.0).
    Q_PROPERTY(double orbStageScale READ orbStageScale WRITE setOrbStageScale NOTIFY visualEffectsChanged)
    /// Beat Orb radial spectrum length multiplier in [0.50, 1.60] (default 1.0).
    Q_PROPERTY(
        double orbSpectrumScale READ orbSpectrumScale WRITE setOrbSpectrumScale NOTIFY visualEffectsChanged)
    /// Beat bounce & climax punch intensity multiplier in [0.0, 1.60] (default 1.0).
    Q_PROPERTY(
        double orbBeatIntensity READ orbBeatIntensity WRITE setOrbBeatIntensity NOTIFY visualEffectsChanged)
    /// True = pulse on BPM timing grid; false = calm organic breathing orb (ideal for ballads / ambient).
    Q_PROPERTY(bool orbBeatSync READ orbBeatSync WRITE setOrbBeatSync NOTIFY visualEffectsChanged)
    /// Legacy master rotation multiplier in [0.0, 2.50] (default 1.0; kept for backwards compatibility).
    Q_PROPERTY(
        double orbRotationSpeed READ orbRotationSpeed WRITE setOrbRotationSpeed NOTIFY visualEffectsChanged)
    /// Beat Orb outer ring (outer orbital arcs & radial spectrum) speed multiplier in [0.0, 2.50]
    /// (default 1.0).
    Q_PROPERTY(double orbOuterRingSpeed READ orbOuterRingSpeed WRITE setOrbOuterRingSpeed NOTIFY
                   visualEffectsChanged)
    /// Beat Orb outer ring direction: +1 clockwise, -1 counter-clockwise (default -1).
    Q_PROPERTY(int orbOuterRingDirection READ orbOuterRingDirection WRITE setOrbOuterRingDirection NOTIFY
                   visualEffectsChanged)
    /// Beat Orb inner ring (inner comet arcs) speed multiplier in [0.0, 2.50] (default 1.0).
    Q_PROPERTY(double orbInnerRingSpeed READ orbInnerRingSpeed WRITE setOrbInnerRingSpeed NOTIFY
                   visualEffectsChanged)
    /// Beat Orb inner ring direction: +1 clockwise, -1 counter-clockwise (default +1).
    Q_PROPERTY(int orbInnerRingDirection READ orbInnerRingDirection WRITE setOrbInnerRingDirection NOTIFY
                   visualEffectsChanged)
    /// Beat Orb center album artwork rotation speed multiplier in [0.0, 2.50] (default 0.0 = stationary).
    Q_PROPERTY(double orbCoverRotationSpeed READ orbCoverRotationSpeed WRITE setOrbCoverRotationSpeed NOTIFY
                   visualEffectsChanged)
    /// Beat Orb center artwork direction: +1 clockwise, -1 counter-clockwise (default +1).
    Q_PROPERTY(int orbCoverRotationDirection READ orbCoverRotationDirection WRITE setOrbCoverRotationDirection
                   NOTIFY visualEffectsChanged)
    /// Vinyl Turntable platter speed multiplier in [0.0, 2.50] (default 1.0 = 33 1/3 RPM).
    Q_PROPERTY(double vinylRotationSpeed READ vinylRotationSpeed WRITE setVinylRotationSpeed NOTIFY
                   visualEffectsChanged)
    /// Vinyl Turntable rotation direction: +1 clockwise, -1 counter-clockwise (default +1).
    Q_PROPERTY(int vinylRotationDirection READ vinylRotationDirection WRITE setVinylRotationDirection NOTIFY
                   visualEffectsChanged)
    /// Glow & neon color saturation multiplier in [0.30, 1.80] (default 1.0).
    Q_PROPERTY(
        double visualSaturation READ visualSaturation WRITE setVisualSaturation NOTIFY visualEffectsChanged)
    /// Beat Orb radial spectrum bar count (32, 48, 64, or 96; default 64).
    Q_PROPERTY(int orbBarCount READ orbBarCount WRITE setOrbBarCount NOTIFY visualEffectsChanged)
    /// Global visual beat sync offset in [-150, +150] ms (default 0).
    Q_PROPERTY(int beatVisualOffsetMs READ beatVisualOffsetMs WRITE setBeatVisualOffsetMs NOTIFY
                   visualEffectsChanged)
    Q_PROPERTY(bool orbShowArcs READ orbShowArcs WRITE setOrbShowArcs NOTIFY visualEffectsChanged)
    Q_PROPERTY(bool orbShowPeaks READ orbShowPeaks WRITE setOrbShowPeaks NOTIFY visualEffectsChanged)
    Q_PROPERTY(
        bool orbShowParticles READ orbShowParticles WRITE setOrbShowParticles NOTIFY visualEffectsChanged)
    Q_PROPERTY(bool orbShowRipple READ orbShowRipple WRITE setOrbShowRipple NOTIFY visualEffectsChanged)
    /// Show translucent scrolling rhythm-game chart notes on the left side of Beat Orb full-stage mode.
    Q_PROPERTY(
        bool orbShowChartNotes READ orbShowChartNotes WRITE setOrbShowChartNotes NOTIFY visualEffectsChanged)
    /// Chart note scroll speed in osu!mania units [10..40] (default 22).
    Q_PROPERTY(double orbChartScrollSpeed READ orbChartScrollSpeed WRITE setOrbChartScrollSpeed NOTIFY
                   visualEffectsChanged)
    /// Chart note highway translucency [0.20..0.95] (default 0.62).
    Q_PROPERTY(
        double orbChartOpacity READ orbChartOpacity WRITE setOrbChartOpacity NOTIFY visualEffectsChanged)
    Q_PROPERTY(
        bool orbOrbitalLyrics READ orbOrbitalLyrics WRITE setOrbOrbitalLyrics NOTIFY visualEffectsChanged)
    /// 3D Orbital Lyrics glide direction: -1 = Leftward (default, natural reading flow), 0 = Still, 1 =
    /// Rightward.
    Q_PROPERTY(int orbLyricsDirection READ orbLyricsDirection WRITE setOrbLyricsDirection NOTIFY
                   visualEffectsChanged)
    /// 3D Orbital Lyrics continuous glide speed / drift arc multiplier in [0.00, 2.50] (default 1.00).
    Q_PROPERTY(double orbLyricsDriftSpeed READ orbLyricsDriftSpeed WRITE setOrbLyricsDriftSpeed NOTIFY
                   visualEffectsChanged)
    /// 3D Orbital Lyrics orbit radius multiplier relative to Beat Orb radius in [1.35, 2.80] (default 2.02).
    Q_PROPERTY(
        double orbLyricsRadius READ orbLyricsRadius WRITE setOrbLyricsRadius NOTIFY visualEffectsChanged)
    /// 3D Orbital Lyrics font size multiplier in [0.65, 1.60] (default 1.00).
    Q_PROPERTY(double orbLyricsFontScale READ orbLyricsFontScale WRITE setOrbLyricsFontScale NOTIFY
                   visualEffectsChanged)
    /// 3D Orbital Lyrics ring pitch tilt in degrees [-35.0, +35.0] (default +8.5).
    Q_PROPERTY(double orbLyricsPitch READ orbLyricsPitch WRITE setOrbLyricsPitch NOTIFY visualEffectsChanged)
    /// 3D Orbital Lyrics ring roll slant in degrees [-35.0, +35.0] (default -3.0).
    Q_PROPERTY(double orbLyricsRoll READ orbLyricsRoll WRITE setOrbLyricsRoll NOTIFY visualEffectsChanged)
    /// 3D Orbital Lyrics zero-gravity pitch/roll sway amplitude in [0.00, 2.00] (default 1.00).
    Q_PROPERTY(double orbLyricsFloat READ orbLyricsFloat WRITE setOrbLyricsFloat NOTIFY visualEffectsChanged)
    /// 3D Orbital Lyrics front hemisphere opacity in [0.25, 1.00] (default 0.78).
    Q_PROPERTY(
        double orbLyricsOpacity READ orbLyricsOpacity WRITE setOrbLyricsOpacity NOTIFY visualEffectsChanged)
    /// 3D Orbital Lyrics back hemisphere preview opacity in [0.00, 1.00] (default 0.34).
    Q_PROPERTY(double orbLyricsBackOpacity READ orbLyricsBackOpacity WRITE setOrbLyricsBackOpacity NOTIFY
                   visualEffectsChanged)
    /// 3D Orbital Lyrics halo glow & beat shimmer multiplier in [0.00, 2.00] (default 1.00).
    Q_PROPERTY(double orbLyricsGlow READ orbLyricsGlow WRITE setOrbLyricsGlow NOTIFY visualEffectsChanged)
    /// 3D Orbital Lyrics luminous orbital rail hairlines toggle (default true).
    Q_PROPERTY(bool orbLyricsShowRails READ orbLyricsShowRails WRITE setOrbLyricsShowRails NOTIFY
                   visualEffectsChanged)
    /// Kiai stage lighting style: "side", "aurora", "prism", "beams", "both", or "off" (default "side").
    Q_PROPERTY(QString kiaiLightStyle READ kiaiLightStyle WRITE setKiaiLightStyle NOTIFY visualEffectsChanged)
    /// Kiai stage lighting brightness multiplier in [0.30, 1.60] (default 1.00).
    Q_PROPERTY(double kiaiLightIntensity READ kiaiLightIntensity WRITE setKiaiLightIntensity NOTIFY
                   visualEffectsChanged)
    /// One-shot Kiai entry burst style: "stars" (osu! StarFountain), "nova" (triple optical rings),
    /// "motes" (horizon aurora fireflies), or "off" (default "stars").
    Q_PROPERTY(QString kiaiBurstStyle READ kiaiBurstStyle WRITE setKiaiBurstStyle NOTIFY visualEffectsChanged)
    /// Legacy boolean mirror of `kiaiBurstStyle != "off"` (preserved for compatibility).
    Q_PROPERTY(bool kiaiBubblesEnabled READ kiaiBubblesEnabled WRITE setKiaiBubblesEnabled NOTIFY
                   visualEffectsChanged)
    /// When enabled, playing a local lossless/music file automatically borrows exact timing points,
    /// Kiai glow, background video, storyboard, and hitsounds from a matching indexed osu!/Malody chart.
    Q_PROPERTY(bool crossSourceCompanion READ crossSourceCompanion WRITE setCrossSourceCompanion NOTIFY
                   crossSourceCompanionChanged)
    Q_PROPERTY(
        bool desktopLyricsOpen READ desktopLyricsOpen WRITE setDesktopLyricsOpen NOTIFY desktopLyricsChanged)
    Q_PROPERTY(bool desktopLyricsLocked READ desktopLyricsLocked WRITE setDesktopLyricsLocked NOTIFY
                   desktopLyricsChanged)
    Q_PROPERTY(int desktopLyricsFontSize READ desktopLyricsFontSize WRITE setDesktopLyricsFontSize NOTIFY
                   desktopLyricsChanged)
    Q_PROPERTY(int desktopLyricsX READ desktopLyricsX NOTIFY desktopLyricsChanged)
    Q_PROPERTY(int desktopLyricsY READ desktopLyricsY NOTIFY desktopLyricsChanged)
    Q_PROPERTY(bool miniPlayerOpen READ miniPlayerOpen WRITE setMiniPlayerOpen NOTIFY miniPlayerChanged)
    Q_PROPERTY(int miniPlayerX READ miniPlayerX NOTIFY miniPlayerChanged)
    Q_PROPERTY(int miniPlayerY READ miniPlayerY NOTIFY miniPlayerChanged)

public:
    explicit AppSettings(QObject* parent = nullptr);

    /// Reads saved preferences from settings.ini and applies any non-empty command-line overrides
    /// in memory without writing back to disk. Returns the language code to pass to LanguageManager.
    [[nodiscard]] static QString initStartup(const QString& cliTheme, const QString& cliLanguage);

    /// Saves the chosen language code ("system", "en", "zh_CN", "ja") to settings.ini.
    static void saveLanguage(const QString& code);

    /// Redirects settings I/O to `path` and resets in-memory state (for unit tests).
    static void setFilePathForTests(const QString& path);
    /// The settings file (settings.ini, or the test file), for other parts that keep a few keys there.
    [[nodiscard]] static QString filePath();
    /// Redirects visual theme extension discovery to `dirPath` (for unit tests).
    static void setThemesDirForTests(const QString& dirPath);

    [[nodiscard]] QString theme() const;
    void setTheme(const QString& mode);
    [[nodiscard]] QString accentTheme() const;
    void setAccentTheme(const QString& accent);
    [[nodiscard]] QString customBackdropPath() const;
    void setCustomBackdropPath(const QString& path);
    [[nodiscard]] QUrl customBackdropUrl() const;
    [[nodiscard]] double customBackdropOpacity() const;
    void setCustomBackdropOpacity(double opacity);
    Q_INVOKABLE void setCustomBackdropUrl(const QUrl& url);
    Q_INVOKABLE void clearCustomBackdrop();
    [[nodiscard]] QString customThemeName() const;
    [[nodiscard]] QVariantMap customTheme() const;
    /// Imports a custom Opus JSON theme file (`accent`, `bgWindow`, `surfaceSidebar`, `surfaceContent`,
    /// `mode`).
    Q_INVOKABLE bool importCustomThemeJson(const QUrl& fileUrl);
    /// Exports the active palette as a shareable Opus JSON theme file.
    Q_INVOKABLE bool exportCustomThemeJson(const QUrl& fileUrl, const QVariantMap& palette) const;
    Q_INVOKABLE void clearCustomTheme();

    [[nodiscard]] bool compactList() const;
    void setCompactList(bool compact);
    [[nodiscard]] bool showRemainingTime() const;
    void setShowRemainingTime(bool remaining);
    [[nodiscard]] bool closeToTray() const;
    void setCloseToTray(bool enabled);
    [[nodiscard]] bool askOnClose() const;
    void setAskOnClose(bool enabled);
    [[nodiscard]] int playlistPageSize() const;
    void setPlaylistPageSize(int pageSize);
    [[nodiscard]] static int normalizePlaylistPageSize(int pageSize);
    [[nodiscard]] bool reducedEffects() const;
    void setReducedEffects(bool enabled);
    [[nodiscard]] int targetFps() const;
    void setTargetFps(int fps);
    [[nodiscard]] static int normalizeTargetFps(int fps);
    [[nodiscard]] static int framePacerIntervalUs(int fps);
    [[nodiscard]] bool showFolderCategories() const;
    void setShowFolderCategories(bool enabled);
    [[nodiscard]] QStringList enabledBuiltinCategories() const;
    void setEnabledBuiltinCategories(const QStringList& ids);
    Q_INVOKABLE bool toggleBuiltinCategory(const QString& id);
    [[nodiscard]] QVariantList customSongCategories() const;
    Q_INVOKABLE QString addCustomSongCategory(const QString& name, const QString& query);
    Q_INVOKABLE bool removeCustomSongCategory(const QString& id);
    Q_INVOKABLE void resetSongCategories();
    [[nodiscard]] static QString customSongCategoryQuery(const QString& id);
    [[nodiscard]] bool micaBackdrop() const;
    void setMicaBackdrop(bool enabled);
    [[nodiscard]] bool globalHotkeys() const;
    void setGlobalHotkeys(bool enabled);
    [[nodiscard]] bool gamepadControl() const;
    void setGamepadControl(bool enabled);
    [[nodiscard]] bool obsOverlayEnabled() const;
    void setObsOverlayEnabled(bool enabled);
    [[nodiscard]] bool obsOverlayLan() const;
    void setObsOverlayLan(bool enabled);
    [[nodiscard]] int obsOverlayPort() const;
    void setObsOverlayPort(int port);
    [[nodiscard]] QString remotePin() const;
    Q_INVOKABLE [[nodiscard]] QString lanIpAddress() const;
    [[nodiscard]] bool listenBrainzEnabled() const;
    void setListenBrainzEnabled(bool enabled);
    [[nodiscard]] QString listenBrainzToken() const;
    void setListenBrainzToken(const QString& token);
    [[nodiscard]] QString listenBrainzServerUrl() const;
    void setListenBrainzServerUrl(const QString& url);
    [[nodiscard]] QString networkProxyUrl() const;
    void setNetworkProxyUrl(const QString& url);
    [[nodiscard]] int streamCacheMaxMb() const;
    void setStreamCacheMaxMb(int maxMb);
    [[nodiscard]] bool onlineSourceLrclib() const;
    void setOnlineSourceLrclib(bool enabled);
    [[nodiscard]] bool onlineSourceMusicBrainz() const;
    void setOnlineSourceMusicBrainz(bool enabled);
    [[nodiscard]] bool onlineSourceItunes() const;
    void setOnlineSourceItunes(bool enabled);
    [[nodiscard]] bool onlineSourceWikipedia() const;
    void setOnlineSourceWikipedia(bool enabled);
    [[nodiscard]] bool onlineSourcePlugins() const;
    void setOnlineSourcePlugins(bool enabled);
    [[nodiscard]] bool onlineAutoFetchLyrics() const;
    void setOnlineAutoFetchLyrics(bool enabled);
    [[nodiscard]] bool onlineAutoFetchCover() const;
    void setOnlineAutoFetchCover(bool enabled);
    /// Parses an optional `http://` or `socks5://` proxy URL into a QNetworkProxy (`NoProxy` when empty).
    [[nodiscard]] static QNetworkProxy parseNetworkProxy(const QString& proxyUrl);
    [[nodiscard]] QVariantMap shortcuts() const;
    Q_INVOKABLE [[nodiscard]] QString shortcutFor(const QString& actionId) const;
    /// Rebinds `actionId` to `sequence` (auto-swapping any conflicting action) and persists to settings.ini.
    Q_INVOKABLE bool setShortcut(const QString& actionId, const QString& sequence);
    Q_INVOKABLE void resetShortcuts();
    /// Converts a Qt KeyEvent `(key, modifiers)` into a portable QKeySequence string (empty for bare
    /// modifiers).
    Q_INVOKABLE [[nodiscard]] QString keyEventToSequence(int key, int modifiers) const;
    [[nodiscard]] QString lyricsStyle() const;
    void setLyricsStyle(const QString& style);
    [[nodiscard]] double lyricsFontScale() const;
    void setLyricsFontScale(double scale);
    [[nodiscard]] bool nowPlayingLyricsOpen() const;
    void setNowPlayingLyricsOpen(bool open);
    [[nodiscard]] bool showLyricsTranslation() const;
    void setShowLyricsTranslation(bool show);
    [[nodiscard]] bool showRomajiLyrics() const;
    void setShowRomajiLyrics(bool show);
    [[nodiscard]] bool romajiAligned() const;
    void setRomajiAligned(bool aligned);
    [[nodiscard]] QString coverStyle() const;
    void setCoverStyle(const QString& style);
    [[nodiscard]] QVariantList availableCoverStyles() const;
    /// Registers or updates an extension-supplied Now Playing visual/cover theme (`{ id, name, description,
    /// source, qmlSource }`). Built-in ids cannot be overwritten.
    Q_INVOKABLE bool registerCoverStyle(const QVariantMap& entry);
    /// Removes an extension-registered visual/cover theme by id (falls back to "square" if active).
    Q_INVOKABLE bool unregisterCoverStyle(const QString& id);
    /// Looks up the metadata map for `id`, or an empty map if not registered.
    Q_INVOKABLE [[nodiscard]] QVariantMap coverStyleEntry(const QString& id) const;
    [[nodiscard]] QString themesDirectory() const;
    /// Scans `themesDirectory` for `<id>/manifest.json` visual theme extension packs and hot-reloads them.
    Q_INVOKABLE void reloadExtensionThemes();
    /// Opens `themesDirectory` in the OS file manager (creating it if absent).
    Q_INVOKABLE void openThemesDirectory() const;
    /// Installs the official sample extension visual theme ("Retro Cassette Deck") into `themesDirectory`.
    Q_INVOKABLE bool installSampleVisualTheme();
    [[nodiscard]] double orbStageScale() const;
    void setOrbStageScale(double scale);
    [[nodiscard]] double orbSpectrumScale() const;
    void setOrbSpectrumScale(double scale);
    [[nodiscard]] double orbBeatIntensity() const;
    void setOrbBeatIntensity(double intensity);
    [[nodiscard]] bool orbBeatSync() const;
    void setOrbBeatSync(bool enabled);
    [[nodiscard]] double orbRotationSpeed() const;
    void setOrbRotationSpeed(double speed);
    [[nodiscard]] double orbOuterRingSpeed() const;
    void setOrbOuterRingSpeed(double speed);
    [[nodiscard]] int orbOuterRingDirection() const;
    void setOrbOuterRingDirection(int direction);
    [[nodiscard]] double orbInnerRingSpeed() const;
    void setOrbInnerRingSpeed(double speed);
    [[nodiscard]] int orbInnerRingDirection() const;
    void setOrbInnerRingDirection(int direction);
    [[nodiscard]] double orbCoverRotationSpeed() const;
    void setOrbCoverRotationSpeed(double speed);
    [[nodiscard]] int orbCoverRotationDirection() const;
    void setOrbCoverRotationDirection(int direction);
    [[nodiscard]] double vinylRotationSpeed() const;
    void setVinylRotationSpeed(double speed);
    [[nodiscard]] int vinylRotationDirection() const;
    void setVinylRotationDirection(int direction);
    [[nodiscard]] double visualSaturation() const;
    void setVisualSaturation(double saturation);
    [[nodiscard]] int orbBarCount() const;
    void setOrbBarCount(int count);
    [[nodiscard]] int beatVisualOffsetMs() const;
    void setBeatVisualOffsetMs(int offsetMs);
    [[nodiscard]] bool orbShowArcs() const;
    void setOrbShowArcs(bool show);
    [[nodiscard]] bool orbShowPeaks() const;
    void setOrbShowPeaks(bool show);
    [[nodiscard]] bool orbShowParticles() const;
    void setOrbShowParticles(bool show);
    [[nodiscard]] bool orbShowRipple() const;
    void setOrbShowRipple(bool show);
    [[nodiscard]] bool orbShowChartNotes() const;
    void setOrbShowChartNotes(bool show);
    [[nodiscard]] double orbChartScrollSpeed() const;
    void setOrbChartScrollSpeed(double speed);
    [[nodiscard]] double orbChartOpacity() const;
    void setOrbChartOpacity(double opacity);
    [[nodiscard]] bool orbOrbitalLyrics() const;
    void setOrbOrbitalLyrics(bool enabled);
    [[nodiscard]] int orbLyricsDirection() const;
    void setOrbLyricsDirection(int direction);
    [[nodiscard]] double orbLyricsDriftSpeed() const;
    void setOrbLyricsDriftSpeed(double speed);
    [[nodiscard]] double orbLyricsRadius() const;
    void setOrbLyricsRadius(double radius);
    [[nodiscard]] double orbLyricsFontScale() const;
    void setOrbLyricsFontScale(double scale);
    [[nodiscard]] double orbLyricsPitch() const;
    void setOrbLyricsPitch(double pitchDeg);
    [[nodiscard]] double orbLyricsRoll() const;
    void setOrbLyricsRoll(double rollDeg);
    [[nodiscard]] double orbLyricsFloat() const;
    void setOrbLyricsFloat(double amplitude);
    [[nodiscard]] double orbLyricsOpacity() const;
    void setOrbLyricsOpacity(double opacity);
    [[nodiscard]] double orbLyricsBackOpacity() const;
    void setOrbLyricsBackOpacity(double opacity);
    [[nodiscard]] double orbLyricsGlow() const;
    void setOrbLyricsGlow(double glow);
    [[nodiscard]] bool orbLyricsShowRails() const;
    void setOrbLyricsShowRails(bool show);
    [[nodiscard]] QString kiaiLightStyle() const;
    void setKiaiLightStyle(const QString& style);
    [[nodiscard]] double kiaiLightIntensity() const;
    void setKiaiLightIntensity(double intensity);
    [[nodiscard]] QString kiaiBurstStyle() const;
    void setKiaiBurstStyle(const QString& style);
    [[nodiscard]] bool kiaiBubblesEnabled() const;
    void setKiaiBubblesEnabled(bool enabled);
    [[nodiscard]] bool crossSourceCompanion() const;
    void setCrossSourceCompanion(bool enabled);
    Q_INVOKABLE void resetVisualEffects();

    [[nodiscard]] bool desktopLyricsOpen() const;
    void setDesktopLyricsOpen(bool open);
    [[nodiscard]] bool desktopLyricsLocked() const;
    void setDesktopLyricsLocked(bool locked);
    [[nodiscard]] int desktopLyricsFontSize() const;
    void setDesktopLyricsFontSize(int size);
    [[nodiscard]] int desktopLyricsX() const;
    [[nodiscard]] int desktopLyricsY() const;

    [[nodiscard]] bool miniPlayerOpen() const;
    void setMiniPlayerOpen(bool open);
    [[nodiscard]] int miniPlayerX() const;
    [[nodiscard]] int miniPlayerY() const;

    Q_INVOKABLE void saveDesktopLyricsPosition(int x, int y);
    Q_INVOKABLE void saveMiniPlayerPosition(int x, int y);
    Q_INVOKABLE void requestRestoreMainWindow();
    /// Opens the styled Opus QML system-tray popup menu at logical screen coordinates `(globalX, globalY)`.
    Q_INVOKABLE void openTrayMenu(int globalX, int globalY);
    /// Reliably raises and activates a frameless popup window on Windows (bypasses taskbar focus bounce).
    Q_INVOKABLE void activatePopupWindow(QObject* window);
    /// Detaches a floating auxiliary window (Desktop Lyrics, Mini Player, Tray Menu) from the main
    /// window's Win32 owner chain so minimizing or hiding Opus to tray never hides the floating window.
    Q_INVOKABLE void detachFloatingWindow(QObject* window);
    /// Returns true when the logical screen coordinate `(x, y)` lies on any connected monitor.
    Q_INVOKABLE [[nodiscard]] bool isPointOnAnyScreen(int x, int y) const;
    /// Returns the available desktop rectangle `{ x, y, width, height }` of the monitor containing `(gx, gy)`
    /// (falling back to the primary monitor).
    Q_INVOKABLE [[nodiscard]] QVariantMap screenBoundsAt(int gx, int gy) const;
    /// Cleanly closes auxiliary windows (Desktop Lyrics / Mini Player) and quits the application immediately.
    Q_INVOKABLE void quitApplication();
    /// Returns a compact platform/runtime diagnostics header for troubleshooting & bug reports.
    Q_INVOKABLE [[nodiscard]] QString systemDiagnostics() const;
    /// Exports a portable snapshot of all saved settings.ini keys to `fileUrl`.
    Q_INVOKABLE bool exportSettingsIni(const QUrl& fileUrl) const;
    /// Imports settings from a portable `.ini` snapshot into settings.ini and reloads UI preferences live.
    Q_INVOKABLE bool importSettingsIni(const QUrl& fileUrl);
    /// Copies plain text to the system clipboard.
    Q_INVOKABLE void copyToClipboard(const QString& text) const;
    /// A document that ships next to Opus.exe (e.g. "LICENSE.txt"), or `fallback` when it is not
    /// there (development builds).
    Q_INVOKABLE QUrl bundledDocumentUrl(const QString& fileName, const QUrl& fallback) const;
    /// Where the log file and crash dumps go: %LOCALAPPDATA%/Opus/logs.
    [[nodiscard]] static QString logDirectory();
    Q_INVOKABLE QUrl logFolderUrl() const { return QUrl::fromLocalFile(logDirectory()); }
    /// Enables or disables OS-level mouse click-through (Win32 WS_EX_TRANSPARENT) on `window`.
    Q_INVOKABLE void setWindowClickThrough(QObject* window, bool enabled);
    /// Attaches a render-thread frame pacer to a QQuickWindow so `targetFps` caps GPU/display FPS live.
    Q_INVOKABLE void registerWindowFramePacer(QObject* window);

signals:
    void themeChanged();
    void accentThemeChanged();
    void customThemeChanged();
    void customBackdropChanged();
    void compactListChanged();
    void showRemainingTimeChanged();
    void closeToTrayChanged();
    void askOnCloseChanged();
    void playlistPageSizeChanged();
    void reducedEffectsChanged();
    void targetFpsChanged();
    void songCategoriesChanged();
    void micaBackdropChanged();
    void globalHotkeysChanged();
    void gamepadControlChanged();
    void obsOverlayChanged();
    void listenBrainzChanged();
    void networkProxyChanged();
    void onlineEnrichmentChanged();
    void shortcutsChanged();
    void lyricsStyleChanged();
    void nowPlayingLyricsOpenChanged();
    void coverStyleChanged();
    void coverStylesChanged();
    void visualEffectsChanged();
    void crossSourceCompanionChanged();
    void desktopLyricsChanged();
    void miniPlayerChanged();
    void restoreMainWindowRequested();
    void trayMenuRequested(int globalX, int globalY);
};

} // namespace opus::ui
