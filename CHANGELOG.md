# Changelog

All notable changes to Opus. Versions follow [Semantic Versioning](https://semver.org/); before
1.0, minor versions may change settings and data formats.

## 0.1.0 — first public preview (unreleased)

The first build meant for other people's machines. Windows 10/11, x64. See the README for the full
feature list.

### Highlights

- **Local library**: music folders plus osu! (stable and lazer), Malody, StepMania, Quaver, Taiko
  and Geometry Dash libraries, read-only; speed-up packs folded into their originals; fast search
  with pinyin and romaji; albums, artists, playlists, smart views, ratings, history.
- **Playback**: WASAPI shared and bit-perfect exclusive output, gapless, Nightcore-style and
  pitch-preserving speed, a 64-bit DSP chain (EQ with headphone presets, convolution, crossfeed,
  ReplayGain, dither, …) that steps aside when nothing is active.
- **Now Playing**: synced and word-by-word lyrics, background video and osu! storyboards, the
  Beat Orb, desktop lyrics, mini player.
- **Integration**: Windows media keys and volume flyout (SMTC), tray, global hotkeys, "Open with
  Opus" for audio files, English / 简体中文 / 日本語.
- **Online (off until you turn it on)**: plugins you install yourself, remote libraries
  (Subsonic, Jellyfin, WebDAV), internet radio, podcasts, scrobbling.

### Since the previous internal build

- Startup: the first frame no longer waits for Qt's system font fallback search (Chinese UI
  1.2 s → 0.8 s on the maintainer's machine), and normal starts skip a 0.24 s single-instance probe.
- Web remote / OBS overlay: other web pages can no longer call the library, streams or controls
  from your browser; wrong PINs lock the sender out; requests that name the server by a foreign
  domain are refused.
- Settings → About: version, license notices, third-party licenses, logs folder.
- `opus.log` and crash dumps in `%LOCALAPPDATA%\Opus\logs` for bug reports.
- Audio files and folders given on the command line (or "Open with") play right away, also in
  an Opus that is already running.
- Japanese translation complete again (217 strings were missing); English no longer shows Chinese
  units in play counts.
- Packages ship every bundled component's license text (`licenses/`, `THIRD_PARTY_NOTICES.txt`).
- Settings → Plugins → Get Plugins: install and update plugins from plugin sources. The official
  source ([opus-plugins](https://github.com/cux-rn/opus-plugins): LRCLIB, Audius, Deezer / Spotify)
  is built in; other sources can be added. Files are checked against their SHA-256, native plugins
  never install from a source, and a plugin's own settings survive updates.
- A daily update check (Settings → About) points to new releases.
- The Design Gallery left the sidebar (developer tool; Ctrl+Shift+G still opens it).

### Known limitations

- Windows only. No automatic updates yet: check the releases page.
- The first frame takes about 0.6–0.8 s on a typical desktop; the goal is under 0.5 s.
- ASIO output is not supported yet.
- Online sources work only through third-party plugins, which Opus does not ship or vouch for.
