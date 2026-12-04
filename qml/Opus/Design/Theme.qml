// SPDX-License-Identifier: GPL-3.0-or-later
pragma Singleton
import QtQuick

/// Design tokens (DESIGN_SYSTEM §2–§5): the only place visual values live.
QtObject {
    id: theme

    /// "system", "light" or "dark".
    property string mode: "system"
    /// Accent palette: "crimson", "ocean", "violet", "emerald", "amber", "graphite", or "cover".
    property string accentPreset: "crimson"
    /// Dynamic OKLab cover accent injected by the app shell when a track with artwork is playing.
    property color coverAccent: "transparent"
    /// Optional user-imported custom JSON theme color overrides ("transparent" = use native token).
    property color customAccent: "transparent"
    property color customBgWindow: "transparent"
    property color customSurfaceSidebar: "transparent"
    property color customSurfaceContent: "transparent"
    readonly property bool dark: mode === "dark"
        || (mode === "system" && Application.styleHints.colorScheme === Qt.ColorScheme.Dark)

    readonly property bool useCustomAccent: customAccent.a > 0.01
    readonly property bool useCoverAccent: !useCustomAccent && accentPreset === "cover" && coverAccent.a > 0.01
    readonly property color resolvedLightAccent: useCustomAccent ? customAccent
        : useCoverAccent ? Qt.darker(coverAccent, 1.12)
        : accentPreset === "ocean" ? "#0284C7"
        : accentPreset === "violet" ? "#7C3AED"
        : accentPreset === "emerald" ? "#059669"
        : accentPreset === "amber" ? "#D97706"
        : accentPreset === "graphite" ? "#3F3F46"
        : "#E11D48"
    readonly property color resolvedDarkAccent: useCustomAccent ? customAccent
        : useCoverAccent ? Qt.lighter(coverAccent, 1.18)
        : accentPreset === "ocean" ? "#38BDF8"
        : accentPreset === "violet" ? "#A78BFA"
        : accentPreset === "emerald" ? "#34D399"
        : accentPreset === "amber" ? "#FBBF24"
        : accentPreset === "graphite" ? "#D4D4D8"
        : "#FB7185"
    readonly property color resolvedAccentFill: useCustomAccent ? customAccent
        : useCoverAccent ? coverAccent
        : accentPreset === "ocean" ? "#0284C7"
        : accentPreset === "violet" ? "#7C3AED"
        : accentPreset === "emerald" ? "#059669"
        : accentPreset === "amber" ? "#D97706"
        : accentPreset === "graphite" ? "#52525B"
        : "#E11D48"
    readonly property color resolvedAccentFillHover: useCustomAccent ? Qt.lighter(customAccent, 1.12)
        : useCoverAccent ? Qt.lighter(coverAccent, 1.12)
        : accentPreset === "ocean" ? "#0EA5E9"
        : accentPreset === "violet" ? "#8B5CF6"
        : accentPreset === "emerald" ? "#10B981"
        : accentPreset === "amber" ? "#F59E0B"
        : accentPreset === "graphite" ? "#71717A"
        : "#F43F5E"

    /// Swatch preview colors for the Settings accent picker (single source of truth in Theme).
    function accentSwatchColor(presetId: string): color {
        if (presetId === "ocean") return "#0284C7";
        if (presetId === "violet") return "#7C3AED";
        if (presetId === "emerald") return "#059669";
        if (presetId === "amber") return "#D97706";
        if (presetId === "graphite") return "#52525B";
        return "#E11D48";
    }

    readonly property ColorPalette color: dark ? theme.darkPalette : theme.lightPalette
    readonly property Typography typography: Typography {}
    readonly property Spacing spacing: Spacing {}
    readonly property Radii radius: Radii {}
    readonly property Materials material: Materials { dark: theme.dark }

    /// Face for interface text; follows the UI language (DESIGN_SYSTEM §3.1). Content text picks
    /// its face per string through Fonts.familyFor (Label.content).
    readonly property string fontFamily: Fonts.uiFamily

    readonly property ColorPalette lightPalette: ColorPalette {
        bgWindow: theme.customBgWindow.a > 0.01 ? theme.customBgWindow : "#F6F6F8"
        surfaceSidebar: theme.customSurfaceSidebar.a > 0.01 ? theme.customSurfaceSidebar : "#EFEFF2"
        surfaceContent: theme.customSurfaceContent.a > 0.01 ? theme.customSurfaceContent : "#FFFFFF"
        surfaceRaised: "#FFFFFF"
        surfaceSunken: Qt.rgba(0, 0, 0, 0.04)
        labelPrimary: Qt.rgba(0, 0, 0, 0.88)
        labelSecondary: Qt.rgba(0, 0, 0, 0.56)
        labelTertiary: Qt.rgba(0, 0, 0, 0.32)
        labelQuaternary: Qt.rgba(0, 0, 0, 0.16)
        fillHover: Qt.rgba(0, 0, 0, 0.045)
        fillPressed: Qt.rgba(0, 0, 0, 0.08)
        fillSelected: Qt.rgba(theme.resolvedLightAccent.r, theme.resolvedLightAccent.g, theme.resolvedLightAccent.b, 0.12)
        fillTrack: Qt.rgba(0, 0, 0, 0.10)
        separator: Qt.rgba(0, 0, 0, 0.07)
        accent: theme.resolvedLightAccent
        accentFill: theme.resolvedAccentFill
        accentFillHover: theme.resolvedAccentFillHover
        onAccentFill: "#FFFFFF"
        segmentThumb: "#FFFFFF"
        success: "#16A34A"
        warning: "#D97706"
        danger: "#DC2626"
        glassHighlight: Qt.rgba(1, 1, 1, 0.35)
        glassEdge: Qt.rgba(0, 0, 0, 0.06)
        shadow: Qt.rgba(0, 0, 0, 0.14)
    }

    readonly property ColorPalette darkPalette: ColorPalette {
        bgWindow: theme.customBgWindow.a > 0.01 ? theme.customBgWindow : "#161618"
        surfaceSidebar: theme.customSurfaceSidebar.a > 0.01 ? theme.customSurfaceSidebar : "#1B1B1E"
        surfaceContent: theme.customSurfaceContent.a > 0.01 ? theme.customSurfaceContent : "#1E1E20"
        surfaceRaised: "#2A2A2D"
        surfaceSunken: Qt.rgba(1, 1, 1, 0.06)
        labelPrimary: Qt.rgba(1, 1, 1, 0.92)
        labelSecondary: Qt.rgba(1, 1, 1, 0.60)
        labelTertiary: Qt.rgba(1, 1, 1, 0.34)
        labelQuaternary: Qt.rgba(1, 1, 1, 0.18)
        fillHover: Qt.rgba(1, 1, 1, 0.06)
        fillPressed: Qt.rgba(1, 1, 1, 0.10)
        fillSelected: Qt.rgba(theme.resolvedDarkAccent.r, theme.resolvedDarkAccent.g, theme.resolvedDarkAccent.b, 0.20)
        fillTrack: Qt.rgba(1, 1, 1, 0.14)
        separator: Qt.rgba(1, 1, 1, 0.07)
        accent: theme.resolvedDarkAccent
        accentFill: theme.resolvedAccentFill
        accentFillHover: theme.resolvedAccentFillHover
        onAccentFill: "#FFFFFF"
        segmentThumb: Qt.rgba(1, 1, 1, 0.14)
        success: "#4ADE80"
        warning: "#FBBF24"
        danger: "#F87171"
        glassHighlight: Qt.rgba(1, 1, 1, 0.10)
        glassEdge: Qt.rgba(1, 1, 1, 0.06)
        shadow: Qt.rgba(0, 0, 0, 0.45)
    }
}
