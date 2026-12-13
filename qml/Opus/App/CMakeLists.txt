# SPDX-License-Identifier: GPL-3.0-or-later
# Opus.App: the application's pages and the view models that back them.

qt_add_library(opus_ui STATIC)

qt_add_qml_module(opus_ui
    URI Opus.App
    VERSION 1.0
    QML_FILES
        Main.qml
        AppSidebar.qml
        BrandMark.qml
        EmptyLibrary.qml
        FolderPicker.qml
        PlaylistFileDialog.qml
        PlaylistImportModal.qml
        BackupFileDialog.qml
        ClipExportFileDialog.qml
        HealthReportFileDialog.qml
        HistoryExportFileDialog.qml
        IrFileDialog.qml
        BackdropFileDialog.qml
        ThemeFileDialog.qml
        PlayerBar.qml
        QueuePanel.qml
        SignalPathPanel.qml
        SpeedPanel.qml
        EqualizerPanel.qml
        AbxTestPanel.qml
        TrackInfoPanel.qml
        SpectrumVisualizer.qml
        BeatOrb.qml
        OrbitalLyricsRing.qml
        VinylTurntable.qml
        PrismShaderCover.qml
        DesktopLyricsWindow.qml
        MiniPlayerWindow.qml
        TrayMenuWindow.qml
        CommandPalette.qml
        ShortcutsOverlay.qml
        SongsPage.qml
        GroupsPage.qml
        RadioPage.qml
        SettingsPage.qml
        NowPlayingView.qml
        LyricsStudioPanel.qml
        AddToPlaylistPopover.qml
        Gallery.qml
    SOURCES
        AppSettings.h
        AppSettings.cpp
        UpdateChecker.h
        UpdateChecker.cpp
        PluginCatalog.h
        PluginCatalog.cpp
        DlnaCastController.h
        DlnaCastController.cpp
        GamepadController.h
        GamepadController.cpp
        LanguageManager.h
        LanguageManager.cpp
        LibraryModel.h
        LibraryModel.cpp
        LibraryGroups.h
        LibraryGroups.cpp
        LyricsModel.h
        LyricsModel.cpp
        PlaybackController.h
        PlaybackController.cpp
        OverlayServer.h
        OverlayServer.cpp
        ListenBrainzScrobbler.h
        ListenBrainzScrobbler.cpp
        MusicBrainzClient.h
        MusicBrainzClient.cpp
        OnlineEnrichmentClient.h
        OnlineEnrichmentClient.cpp
        NetworkLibraryClient.h
        NetworkLibraryClient.cpp
        PluginManager.h
        PluginManager.cpp
        PodcastClient.h
        PodcastClient.cpp
        UserLibrary.h
        UserLibrary.cpp
        CoverImageProvider.h
        CoverImageProvider.cpp
        CoverAccent.h
        CoverAccent.cpp
        VideoBackdrop.h
        VideoBackdrop.cpp
        StoryboardBackdrop.h
        StoryboardBackdrop.cpp
        OrbVisualiserItem.h
        OrbVisualiserItem.cpp
        KiaiLightsItem.h
        KiaiLightsItem.cpp
        ChartNotesItem.h
        ChartNotesItem.cpp
    IMPORTS
        Opus.Design)

qt_add_shaders(opus_ui "opus_storyboard_shaders"
    PREFIX "/opus/shaders"
    BASE "shaders"
    FILES
        "shaders/storyboard_sprite.vert"
        "shaders/storyboard_sprite.frag"
        "shaders/prism_aura.frag"
        "shaders/rounded_cover.frag"
        "shaders/square_frame.frag"
        "shaders/orbital_lyrics.frag")

target_include_directories(opus_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(opus_ui
    PUBLIC opus_design Qt6::Quick Qt6::Qml Qt6::Network
    PRIVATE opus::audio opus::library opus::lyrics opus::render opus::sources opus::storyboard opus_warnings)
if(WIN32)
    target_link_libraries(opus_ui PRIVATE shell32 ole32)
endif()
if(MSVC)
    # qmlcachegen AOT-compiled pages (e.g. SettingsPage.qml) can exceed the 65535 COFF section limit.
    target_compile_options(opus_ui PRIVATE /bigobj)
endif()
