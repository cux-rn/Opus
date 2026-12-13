// SPDX-License-Identifier: GPL-3.0-or-later
pragma Singleton
import QtQuick

/// The icon set: SVG path data on a 24 × 24 grid (DESIGN_SYSTEM §6). Stroke glyphs are drawn
/// with a 1.7 unit round stroke; filled glyphs are solid. Add new icons here, never inline.
QtObject {
    id: icons

    readonly property var glyphs: ({
        "missing": { d: "M5 5h14v14H5z", filled: false },
        "search": { d: "M4.5 11a6.5 6.5 0 1 0 13 0a6.5 6.5 0 1 0-13 0M20 20l-4.2-4.2", filled: false },
        "recent": { d: "M3.5 12a8.5 8.5 0 1 0 17 0a8.5 8.5 0 1 0-17 0M12 7.5V12l3 2", filled: false },
        "songs": { d: "M9 18V6l10-2v12M4 18a2.5 2.5 0 1 0 5 0a2.5 2.5 0 1 0-5 0M14 16a2.5 2.5 0 1 0 5 0a2.5 2.5 0 1 0-5 0", filled: false },
        "album": { d: "M6.5 3.5h11a3 3 0 0 1 3 3v11a3 3 0 0 1-3 3h-11a3 3 0 0 1-3-3v-11a3 3 0 0 1 3-3zM8.5 12a3.5 3.5 0 1 0 7 0a3.5 3.5 0 1 0-7 0", filled: false },
        "artist": { d: "M8.5 8.5a3.5 3.5 0 1 0 7 0a3.5 3.5 0 1 0-7 0M5 19.5c1.2-3.3 3.8-5 7-5s5.8 1.7 7 5", filled: false },
        "heart": { d: "M12 20s-7-4.35-7-9.5A4.2 4.2 0 0 1 12 7.6a4.2 4.2 0 0 1 7 2.9C19 15.65 12 20 12 20z", filled: false },
        "heartFilled": { d: "M12 20.4s-7.4-4.6-7.4-9.9A4.4 4.4 0 0 1 12 7.4a4.4 4.4 0 0 1 7.4 3.1c0 5.3-7.4 9.9-7.4 9.9z", filled: true },
        "osu": { d: "M3.5 12a8.5 8.5 0 1 0 17 0a8.5 8.5 0 1 0-17 0M8 12a4 4 0 1 0 8 0a4 4 0 1 0-8 0", filled: false },
        "malody": { d: "M5.5 4v16M10.2 4v16M14.8 4v16M19.5 4v16", filled: false },
        "folder": { d: "M3.5 7.5a2 2 0 0 1 2-2h4l2 2h7a2 2 0 0 1 2 2v7a2 2 0 0 1-2 2h-13a2 2 0 0 1-2-2z", filled: false },
        "download": { d: "M12 4v11.5 M7.5 11.5L12 16l4.5-4.5 M4.5 19.5h15", filled: false },
        "playlist": { d: "M4 6.5h11M4 11.5h11M4 16.5h7M15.5 17a2 2 0 1 0 4 0a2 2 0 1 0-4 0M19.5 17V9.5", filled: false },
        "smart": { d: "M12 4l1.8 4.7 4.7 1.8-4.7 1.8L12 17l-1.8-4.7-4.7-1.8 4.7-1.8zM18.5 15.5l.7 1.8 1.8.7-1.8.7-.7 1.8-.7-1.8-1.8-.7 1.8-.7z", filled: false },
        "lock": { d: "M7.5 10.5h9a2.5 2.5 0 0 1 2.5 2.5v4.5a2.5 2.5 0 0 1-2.5 2.5h-9A2.5 2.5 0 0 1 5 17.5V13a2.5 2.5 0 0 1 2.5-2.5zM8.5 10.5V8a3.5 3.5 0 0 1 7 0v2.5", filled: false },
        "unlock": { d: "M7.5 10.5h9a2.5 2.5 0 0 1 2.5 2.5v4.5a2.5 2.5 0 0 1-2.5 2.5h-9A2.5 2.5 0 0 1 5 17.5V13a2.5 2.5 0 0 1 2.5-2.5zM8.5 10.5V8a3.5 3.5 0 0 1 6.7-1.4", filled: false },
        "video": { d: "M4 6.5h16a1.5 1.5 0 0 1 1.5 1.5v8a1.5 1.5 0 0 1-1.5 1.5H4A1.5 1.5 0 0 1 2.5 16V8A1.5 1.5 0 0 1 4 6.5zM10 9.5l5 2.5-5 2.5z", filled: false },
        "desktopLyrics": { d: "M4 5.5h16a1.5 1.5 0 0 1 1.5 1.5v10a1.5 1.5 0 0 1-1.5 1.5H4A1.5 1.5 0 0 1 2.5 17V7A1.5 1.5 0 0 1 4 5.5zM6.5 11h11M8.5 14.5h7", filled: false },
        "review": { d: "M4.8 6a2.2 2.2 0 1 0 4.4 0a2.2 2.2 0 1 0-4.4 0M4.8 18a2.2 2.2 0 1 0 4.4 0a2.2 2.2 0 1 0-4.4 0M14.8 12a2.2 2.2 0 1 0 4.4 0a2.2 2.2 0 1 0-4.4 0M7 8.2v7.6M8.8 7.2c3 .5 5 2.2 6 3.6M8.8 16.8c3-.5 5-2.2 6-3.6", filled: false },
        "settings": { d: "M4 7h9M17 7h3M4 17h3M11 17h9M13 7a2 2 0 1 0 4 0a2 2 0 1 0-4 0M7 17a2 2 0 1 0 4 0a2 2 0 1 0-4 0", filled: false },
        "sun": { d: "M8.2 12a3.8 3.8 0 1 0 7.6 0a3.8 3.8 0 1 0-7.6 0M12 3.5v2M12 18.5v2M3.5 12h2M18.5 12h2M6 6l1.4 1.4M16.6 16.6L18 18M6 18l1.4-1.4M16.6 7.4L18 6", filled: false },
        "moon": { d: "M19.5 14.5A8 8 0 0 1 9.5 4.5a8 8 0 1 0 10 10z", filled: false },
        "globe": { d: "M3.5 12a8.5 8.5 0 1 0 17 0a8.5 8.5 0 1 0-17 0M3.5 12h17M12 3.5c2.3 2.4 3.5 5.2 3.5 8.5s-1.2 6.1-3.5 8.5c-2.3-2.4-3.5-5.2-3.5-8.5s1.2-6.1 3.5-8.5z", filled: false },
        "chevronLeft": { d: "M14.5 6l-6 6 6 6", filled: false },
        "chevronRight": { d: "M9.5 6l6 6-6 6", filled: false },
        "chevronUp": { d: "M6 14.5l6-6 6 6", filled: false },
        "chevronDown": { d: "M6 9.5l6 6 6-6", filled: false },
        "plus": { d: "M12 5v14M5 12h14", filled: false },
        "close": { d: "M7 7l10 10M17 7L7 17", filled: false },
        "volume": { d: "M4.5 9.5h3l4-3.5v12l-4-3.5h-3zM15.5 9a4 4 0 0 1 0 6", filled: false },
        "lyrics": { d: "M5 6.5h14a1.5 1.5 0 0 1 1.5 1.5v8a1.5 1.5 0 0 1-1.5 1.5h-7l-4 3v-3H5A1.5 1.5 0 0 1 3.5 16V8A1.5 1.5 0 0 1 5 6.5zM8 11h8M8 14h5", filled: false },
        "queue": { d: "M4 6.5h16M4 11.5h16M4 16.5h9M16.5 15v4l3.5-2z", filled: false },
        "shuffle": { d: "M3.5 7.5h3c2.2 0 3.4 1 4.6 2.8l1.8 2.8c1.2 1.8 2.4 2.9 4.6 2.9h3M3.5 16h3c1 0 1.8-.2 2.5-.7M13.5 8.2c.8-.5 1.6-.7 2.6-.7h4.4M18 5l2.5 2.5L18 10M18 13.5l2.5 2.5-2.5 2.5", filled: false },
        "repeat": { d: "M17 3.5l2.5 2.5L17 8.5M4.5 11.5V10a4 4 0 0 1 4-4h11M7 20.5L4.5 18 7 15.5M19.5 12.5V14a4 4 0 0 1-4 4h-11", filled: false },
        "signal": { d: "M3 12h4l2.5-6 5 12 2.5-6h4", filled: false },
        "eq": { d: "M6 5v14M12 5v14M18 5v14M4 9h4M10 15h4M16 11h4", filled: false },
        "speed": { d: "M4.5 16a7.5 7.5 0 1 1 15 0M12 16l3.5-4.5", filled: false },
        "play": { d: "M8 5.6v12.8c0 .8.9 1.3 1.6.9l10.2-6.4c.6-.4.6-1.4 0-1.8L9.6 4.7C8.9 4.3 8 4.8 8 5.6z", filled: true },
        "pause": { d: "M7.7 5h1.6a1.2 1.2 0 0 1 1.2 1.2v11.6a1.2 1.2 0 0 1-1.2 1.2H7.7a1.2 1.2 0 0 1-1.2-1.2V6.2A1.2 1.2 0 0 1 7.7 5zM14.7 5h1.6a1.2 1.2 0 0 1 1.2 1.2v11.6a1.2 1.2 0 0 1-1.2 1.2h-1.6a1.2 1.2 0 0 1-1.2-1.2V6.2A1.2 1.2 0 0 1 14.7 5z", filled: true },
        "previous": { d: "M6 6h1.4a1 1 0 0 1 1 1v10a1 1 0 0 1-1 1H6a1 1 0 0 1-1-1V7a1 1 0 0 1 1-1zM19 6.8v10.4c0 .8-.9 1.3-1.6.8l-7.8-5.2c-.6-.4-.6-1.3 0-1.7l7.8-5.1c.7-.5 1.6 0 1.6.8z", filled: true },
        "next": { d: "M16.6 6H18a1 1 0 0 1 1 1v10a1 1 0 0 1-1 1h-1.4a1 1 0 0 1-1-1V7a1 1 0 0 1 1-1zM5 6.8v10.4c0 .8.9 1.3 1.6.8l7.8-5.2c.6-.4.6-1.3 0-1.7L6.6 6c-.7-.5-1.6 0-1.6.8z", filled: true },
        "more": { d: "M4.6 12a1.4 1.4 0 1 0 2.8 0a1.4 1.4 0 1 0-2.8 0M10.6 12a1.4 1.4 0 1 0 2.8 0a1.4 1.4 0 1 0-2.8 0M16.6 12a1.4 1.4 0 1 0 2.8 0a1.4 1.4 0 1 0-2.8 0", filled: true },
        "grip": { d: "M6 8.5h12M6 12h12M6 15.5h12", filled: false },
        "fullscreen": { d: "M4.5 9V5.5a1 1 0 0 1 1-1H9M15 4.5h3.5a1 1 0 0 1 1 1V9M19.5 15v3.5a1 1 0 0 1-1 1H15M9 19.5H5.5a1 1 0 0 1-1-1V15", filled: false },
        "exitFullscreen": { d: "M9 4.5V8a1 1 0 0 1-1 1H4.5M19.5 9H16a1 1 0 0 1-1-1V4.5M15 19.5V16a1 1 0 0 1 1-1h3.5M4.5 15H8a1 1 0 0 1 1 1v3.5", filled: false },
        "locate": { d: "M5.5 12a6.5 6.5 0 1 0 13 0a6.5 6.5 0 1 0-13 0M10.5 12a1.5 1.5 0 1 0 3 0a1.5 1.5 0 1 0-3 0M12 2.5v3M12 18.5v3M2.5 12h3M18.5 12h3", filled: false },
        "power": { d: "M12 3.5v8M6.8 6.5a8 8 0 1 0 10.4 0", filled: false },
        "mic": { d: "M9 6.5a3 3 0 0 1 6 0v5a3 3 0 0 1-6 0zM6 11.5a6 6 0 0 0 12 0M12 17.5v3M9 20.5h6", filled: false },
        "check": { d: "M5 12.5l4.5 4.5L19 7.5", filled: false },
        "bolt": { d: "M13.5 3L5.5 13.5h6L10.5 21l8-10.5h-6z", filled: false },
        "rotateCw": { d: "M19 14.5a7.5 7.5 0 1 1-1.8-7.6L19.5 9.5M19.5 4.5v5h-5", filled: false },
        "rotateCcw": { d: "M5 14.5a7.5 7.5 0 1 0 1.8-7.6L4.5 9.5M4.5 4.5v5h5", filled: false },
        "sparkle": { d: "M12 3l1.9 7.1L21 12l-7.1 1.9L12 21l-1.9-7.1L3 12l7.1-1.9z", filled: true }
    })

    readonly property list<string> names: Object.keys(glyphs).filter(name => name !== "missing")

    function glyph(name: string): var {
        return icons.glyphs[name] ?? icons.glyphs["missing"];
    }
}
