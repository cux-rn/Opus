# Opus brand assets

Provided by the maintainer (2026-11-30). Same license as the rest of the repository unless stated otherwise.

| File | Use |
|---|---|
| `opus-mark.svg` | The mark: two rings and a pulse line, drawn for dark backgrounds. In the app it is redrawn in QML (`qml/Opus/App/BrandMark.qml`) with theme colours, so it works in light mode too. |
| `opus-lockup.svg` | Mark + "opus." + "Beyond listening." on the dark tile. README header. |
| `opus-app-icon.svg` | The application icon (dark rounded tile). |
| `opus.ico` | Generated from `opus-app-icon.svg`; embedded in `Opus.exe` through `opus.rc`. |

Regenerate the `.ico` after changing the icon SVG:

```powershell
pwsh tools/build.ps1 -Target opus-icongen
build\windows-debug\opus-icongen.exe resources/brand/opus-app-icon.svg resources/brand/opus.ico
```

The generator thickens strokes below 48 px (up to 2.5x at 16 px) so the hairline rings stay visible in small shell icons; the shapes are unchanged.
