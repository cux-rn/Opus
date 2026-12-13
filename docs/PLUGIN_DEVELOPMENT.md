# Opus Plugin Development Guide

Opus provides a **two-tier, permission-gated plugin architecture** that keeps the core player fast, read-only, and clean while allowing community extensions for online lyrics, metadata, playlist importers, and custom audio containers.

All plugins live under `%APPDATA%/Opus/plugins/<plugin-id>/` (click **Settings → Plugins → Open Folder** to open it) and are **disabled by default** until the user reviews their permission badges and toggles them on.

---

## 1. Plugin Directory & `manifest.json`

Every plugin folder must contain a `manifest.json`:

```json
{
  "id": "my-plugin",
  "name": "My Awesome Plugin",
  "version": "1.0.0",
  "author": "Your Name",
  "description": "What this plugin does.",
  "entry": "main.js",
  "permissions": ["network", "storage"]
}
```

### Supported Permissions

| Permission | Grants access to |
|---|---|
| `playback.read` | `opus.playbackState()` and `onTrackChanged(track)` events |
| `playback.control` | `opus.playbackCommand(action, value)` (`togglePlay`, `next`, `previous`, `seek`, `setSpeed`, `setVolume`) |
| `library.read` | `opus.searchLibrary(query, maxResults)` and `opus.libraryCount()` (read-only) |
| `settings.read` | `opus.settingsInfo()` (`theme`, `accentTheme`) |
| `network` | On-demand `opus.httpGet(url)` and `opus.httpRequest(method, url, headers, body)` (honors Opus proxy, 8 s timeout, 2 MiB response cap) |
| `storage` | Isolated per-plugin `storage.json` via `opus.storageGet(key)` / `opus.storageSet(key, value)` |
| `audio.container` | Loading a strictly read-only native audio container shared library declared via `"nativeContainer"` (ADR-0004) |

---

## 2. JavaScript Plugins (`QJSEngine` Sandbox)

A JS plugin runs in its own isolated `QJSEngine` with the `opus` host bridge object injected globally. Export any subset of these global functions:

### Lifecycle Hooks
```js
function onLoad() {
  opus.log("Plugin loaded");
}

function onUnload() {
  opus.log("Plugin unloaded");
}

function onTrackChanged(track) {
  // Requires "playback.read": track = { title, artist, path, duration }
}
```

### Online Lyrics Hook (`searchLyrics`)
Triggered on demand from **Now Playing → `...` → Online Lyrics (Plugins)**:
```js
function searchLyrics(query) {
  // query = { title, artist }
  return [
    {
      title: query.title,
      artist: query.artist,
      synced: true,
      lyrics: "[00:01.00]Hello world"
    }
  ];
}
```

### Online Metadata Hook (`searchMetadata`)
Triggered on demand from **Track Info → Edit → Plugin Lookup**:
```js
function searchMetadata(query) {
  // query = { title, artist }
  return [
    {
      title: "Canonical Title",
      artist: "Canonical Artist",
      album: "Album Name",
      bpm: 170
    }
  ];
}
```

### Online Track Search & Streaming Hooks (`searchTracks` / `resolveTrackStream`)
Triggered on demand from **Radio & Streams → Online** when the user searches for online tracks. Both hooks execute off the UI thread on background workers:
```js
function searchTracks(query) {
  // query = { keyword, limit }
  return [
    {
      id: "track-123",
      title: "Sample Track",
      artist: "Sample Artist",
      album: "Sample Album",
      duration: 215,
      coverUrl: "https://example.org/cover.jpg",
      streamUrl: "https://example.org/stream.mp3", // optional if resolveTrackStream is provided
      badge: "Free" // optional subtle UI badge
    }
  ];
}

function resolveTrackStream(track) {
  // Optional lazy resolver called only when the user clicks Play.
  // Return { url, lyrics?, coverUrl? } or { error: "Reason..." }.
  return {
    url: "https://example.org/stream.mp3",
    lyrics: "[00:01.00]Optional synced LRC"
  };
}
```

### Playlist Importer Hook (`importPlaylist`)
Triggered on demand from **Sidebar → Import Playlist** when the user pastes a URL or playlist identifier. Return `null` if your plugin does not recognize the input; otherwise return `{ name, tracks }` and Opus will fuzzy-match every track strictly against the user's local library:

```js
function importPlaylist(input) {
  if (!input.startsWith("https://example.org/playlist/")) {
    return null;
  }
  var resp = opus.httpRequest("GET", input, { "Accept": "application/json" }, "");
  if (!resp.ok) {
    return { error: resp.error };
  }
  var data = JSON.parse(resp.body);
  return {
    name: data.name,
    tracks: data.items.map(function (t) {
      return {
        title: t.title,
        artist: t.artist,
        album: t.album || "",
        duration: t.durationSeconds || 0
      };
    })
  };
}
```

### Declarative Settings UI & Actions (`manifest.json`)
Plugins that require user-supplied credentials, API keys, or quality preferences can declare a `"settings"` schema and optional `"actions"` in `manifest.json`. Opus renders a native **Configure** panel directly inside **Settings → Plugins** and stores values in the plugin's private `storage.json` (accessible via `opus.storageGet(key)`):

```json
{
  "permissions": ["network", "storage"],
  "settings": [
    { "key": "api_key", "label": "API Key", "type": "secret", "placeholder": "Paste your key" },
    {
      "key": "quality",
      "label": "Quality",
      "type": "select",
      "default": "high",
      "options": [
        { "value": "standard", "label": "Standard" },
        { "value": "high", "label": "High" }
      ]
    }
  ],
  "actions": [
    { "id": "verify", "label": "Verify Account" }
  ]
}
```

When the user clicks an action button, Opus saves any pending edits and calls `onConfigAction(actionId)` off the UI thread:

```js
function onConfigAction(actionId) {
  if (actionId === "verify") {
    var key = opus.storageGet("api_key");
    return { ok: key.length > 0, message: key ? "Key configured." : "Missing key." };
  }
  return { ok: false, message: "Unknown action." };
}
```

---

## 3. Native Audio Container Plugins (Pure C ABI v1, ADR-0004)

For custom or wrapped audio container formats that require fast, random-access streaming directly into FFmpeg's `AVIOContext` on audio worker threads (zero Qt dependency, zero temporary files), Opus defines a minimal pure-C ABI in [`src/audio/include/opus/audio/ContainerPluginApi.h`](../src/audio/include/opus/audio/ContainerPluginApi.h).

### Manifest
```json
{
  "id": "my-container",
  "name": "My Read-Only Container",
  "version": "1.0.0",
  "author": "Your Name",
  "description": "Read-only streaming support for .myfmt files.",
  "nativeContainer": "opus_container_myfmt.dll",
  "permissions": ["audio.container"]
}
```

### ABI Contract (`OPUS_CONTAINER_ABI_VERSION == 1`)
Your shared library (`.dll` on Windows, `.so` on Linux, `.dylib` on macOS) exports a single C symbol:

```c
OPUS_CONTAINER_PLUGIN_EXPORT const OpusContainerPluginV1* opus_container_plugin_v1(void);
```

Design guarantees:
- **Zero cross-DLL heap transfers**: `read()` writes into the host's buffer; `read_metadata()` and `read_cover()` pass temporary pointers to synchronous host callbacks (`OpusContainerMetaCallback` / `OpusContainerCoverCallback`), which copy data immediately. Plugins built with MSVC `/MT`, `/MD`, Clang, MinGW, or Rust work cleanly with both Debug and Release builds of Opus.
- **Strictly read-only**: Plugins must never modify, move, or delete user files. Opus's `TagWriter` automatically rejects plugin containers.
- **Safe unloading**: Opus holds a reference-counted handle on the loaded module for every open stream, so disabling a plugin never unmaps code while audio is still playing.

See [`tests/unit/audio/TestXorContainerPlugin.cpp`](../tests/unit/audio/TestXorContainerPlugin.cpp) for a complete, minimal working reference implementation.

### Building a Standalone Windows DLL (MSVC)
```powershell
cl /O2 /LD /std:c++20 /EHsc /MT /utf-8 /W4 my_plugin.cpp /I path\to\Opus\src\audio\include /Fe:opus_container_myfmt.dll
```

Place the compiled `.dll` next to `manifest.json` inside `%APPDATA%/Opus/plugins/<id>/`, click **Reload** in **Settings → Plugins**, and enable the toggle.

---

## 4. Publishing Plugins: Plugin Sources

Users install JavaScript plugins from **plugin sources** in **Settings → Plugins → Get Plugins** (ADR-0005). A source is an `index.json` served over https:

```json
{
  "name": "My plugins",
  "plugins": [
    {
      "id": "my-plugin",
      "name": "My Plugin",
      "version": "1.2.0",
      "description": "What it does, in one or two sentences.",
      "author": "Your Name",
      "homepage": "https://github.com/you/my-plugin",
      "permissions": ["network"],
      "files": [
        { "path": "manifest.json", "url": "https://example.org/my-plugin/1.2.0/manifest.json", "sha256": "<64 hex digits>" },
        { "path": "main.js",       "url": "https://example.org/my-plugin/1.2.0/main.js",       "sha256": "<64 hex digits>" }
      ]
    }
  ]
}
```

Opus checks, and refuses a plugin that breaks any rule:

- `id`: lower-case letters, digits and `-`, up to 64 characters; `version`: numeric (`1.2.0`).
- `files`: relative paths inside the plugin folder (no `..`, no absolute paths, no `\`), only `.json .js .mjs .md .txt .png .svg .jpg .webp`, https URLs, and the lower-case hex SHA-256 of each file. `manifest.json` is required; `storage.json` is never shipped (it holds the user's settings for the plugin and survives updates).
- The downloaded `manifest.json` must have the same `id`, `version` and `permissions` as the index, and its `entry` file must be in `files`.
- Native container plugins (`audio.container`, DLLs) are never installed from a source; users copy them by hand.

New plugins start disabled. An update that asks for permissions the installed copy did not have is disabled again until the user enables it.

**The official source** (`https://github.com/cux-rn/opus-plugins`, built into Opus) accepts plugins that use open or official services only, identify themselves with an honest User-Agent, and contain no keys or personal data. Plugins that use unofficial service APIs belong in your own source; Opus does not list third-party sources. Plugins that decrypt platform-encrypted formats (NCM, QMC, KGM, …) are not accepted anywhere in the project.
