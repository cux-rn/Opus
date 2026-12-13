# Opus

**A fast, beautiful, deeply configurable local Hi-Fi music player with first-class rhythm-game library support.**

English · [简体中文](README.zh-CN.md)

> Active development on Windows 10/11 (MSVC 2022 + Qt 6.11 Quick + C++20, first frame in ~0.6–0.8 s on a typical desktop (budget: `< 500 ms`), **376 automated tests**, 100% EN / 简体中文 / 日本語 translations, 0 `qmllint` warnings). Core playback, 64-bit Hi-Fi DSP chain (including free real-time 5th-order PCM→DSD64/128 DoP, 20-bit HDCD decoding, 64-bit convolution, 37-model offline AutoEQ DB + opt-in 4,000+ open-source OPRA headphone catalog, analytical PEQ Auto-Preamp & custom user preset library, Mid/Side width, Sub-Bass Mono Maker, ±2 ms L/R Speaker Time Alignment, ISO 226 Equal-Loudness Compensation, Auto Silence Trimmer, 20 Hz Subsonic/DC Filter, Red Book CD 50/15 µs De-Emphasis, Night Mode soft-knee compressor, Class-A Tube Warmth, Mastering Monitor Matrix, bass-protected Vocal Remover, Offline 24-bit WAV DSP Renderer, and one-click Reset All DSP), multi-tempo BeatGridEstimator v4.2 with SQLite v13 `beat_grid_cache` & batch BPM backfill, 3D Orbital Lyrics & Beat Orb Stage, cross-source companion chart audio-offset alignment (timing, Kiai, hitsounds, video & storyboard), two-tier permission-gated plugin host (sandboxed JS + pure-C ABI v1 native audio container plugins), playlist link/text/`.kgl` import with manual unmatched-track linking, and 6-game rhythm library support (osu! stable + pure C++ read-only **osu! lazer** `client.realm`, Malody, StepMania, Quaver, Taiko, Geometry Dash) are implemented and verified.

## Highlights

- **Native & Fast (first frame well under a second).** Pure C++20 domain modules + Qt 6 Quick (QML), zero Electron/WebView overhead. SQLite 3 WAL + FTS5 library cache with Pinyin and Kana-Romaji instant search, **named Multi-Library Profiles** (isolated folder lists & `library_<id>.db` caches sharing `user.db`), **structured SmartQuery DSL** (`bpm:170-210`, `rating:>=4`, `tag:chill` / `#chill`, `mapper:`, `source:`, `ext:flac`, `has:video/sb`, `is:dup`), demuxed 128-bit **`audioHash` content fingerprinting**, incremental folder rescanning (30× faster on multi-thousand-song libraries), live directory watching, and viewport-prioritized thumbnail loading.
- **Uncompromising 64-Bit Hi-Fi Audio Pipeline.**
  - WASAPI shared & exclusive mode with lock-free seqlock **`PlaybackClock` + QPC sub-millisecond extrapolation**, runtime device switching, `IMMNotificationClient` hot-plug auto-reconnect, 4 buffer latency presets (20–160 ms), **cross-sample-rate gapless playback**, and **Smart Beat-Aware Crossfade** (matches 8-beat / 4-beat overlaps across compatible or 2×/0.5× BPMs while preserving 0 s bit-perfect album gapless transitions).
  - **FREE Real-Time 64-Bit 5th-Order PCM → DSD64 / DSD128 DoP Modulator** (`soxr VHQ` + 3-stage half-band FIR + dual-notch SDM over WASAPI Exclusive), plus native **DSD (`.dsf` / `.dff`) Hi-Res recognition & 64-bit float DXD PCM decoding** (`DSD64`–`DSD512`), **automatic 20-bit HDCD detection & decoding** (bit-exact pass-through on non-HDCD CDs), and lossless whole-image **CUE sheets** (`.cue`, embedded `CUESHEET`, and FLAC/MKA/M4B container chapters).
  - **64-bit floating-point DSP chain** (automatically bypassed bit-perfect whenever inactive, protected by an 8× oversampled true-peak limiter when active):
    - **Dual-Mode 10-Band Graphic & Parametric EQ** with live 20 Hz–20 kHz analytical response curve, **one-click analytical Anti-Clipping Auto-Preamp**, interactive band anchor nodes, per-band Freq / Q / Filter Type inspector, **built-in 37-model offline AutoEQ headphone & IEM database**, persistent **Custom User PEQ Preset Library** (`user.db` + JSON backup), and AutoEq / Equalizer APO import & share-code export.
    - Free 64-bit uniformly partitioned FFT **Convolution Engine** (`.wav` / `.flac` room & headphone impulse responses with automatic `soxr VHQ` resampling and dry/wet mix).
    - 64-bit linear-phase `soxr VHQ` upsampling (`Native` / `2×` / `48` / `96` / `192 kHz`), 64-bit **TPDF & 2nd-order psychoacoustic noise-shaped dither**, **bs2b headphone crossfeed**, **64-bit Mid/Side Stereo Width (`0%–200%`)**, **Sub-Bass Mono Maker (`80 / 120 / 160 Hz`)**, **±2.00 ms Cubic Fractional L/R Speaker Time Alignment**, **ISO 226 Volume-Linked Equal-Loudness Compensation**, **Soft-Knee Night Mode Dynamic Compressor**, **Class-A Triode Tube Warmth**, **Mastering Monitor Matrix** (`Stereo / 180° Invert / Mid / Side / L / R`), and **Bass-Protected Vocal Remover (Karaoke mode)**.
    - **One-Click Listening Scenes** (`Bit-Perfect Direct`, `Late Night Comfort`, `Rhythm / Instrument Practice`, `Karaoke`) and **Offline 24-bit Lossless WAV DSP / Clip Renderer** (`AudioClipExporter`).
    - ReplayGain / RFC 7845 + pure C++ **ITU-R BS.1770-4 / EBU R128** single-track & true cross-track gated album loudness analyzer (`LoudnessAnalyzer::analyzeAlbum`) cached in `library.db` schema v9 + background batch scanner.
  - Real-time **Signal Path Inspector** showing every active stage, bit-perfect status, wait-free stereo peak/RMS meters, **bipolar `-1 — 0 — +1` Stereo Phase Correlation meter**, and **Dynamic Crest Factor (`dB`)**.
- **Precision Speed, Pitch & Rhythm Practice.**
  - `0.25×`–`4.00×` at `0.01×` resolution in both **Nightcore** (`soxr` variable-rate) and **Pitch-Preserved** (`Rubber Band R3` / `Signalsmith Stretch`) modes, plus independent `±12.0` semitone pitch shifting and per-track speed/pitch memory.
  - **A-B Practice Ramp (Auto-Step Speed Trainer)**: set any A-B loop and automatically ramp playback speed (`+.02` / `+.05` / `+.10×`) on every completed pass up to your target tempo (`1.0×` / `1.25×` / `1.5×`).
- **Audiophile Lab, Calibration & Library Audit.**
  - **24-bit/48 kHz Hardware Calibration Test Signal Generator** (`1 kHz -12 dBFS`, `L/R Channel Check`, `Polarity +/−`, `Paul Kellet Pink Noise`, `20 Hz–20 kHz Log Sweep`) routed through the live Hi-Fi pipeline.
  - Single-pass File Info analyzer: **EBU R128 LUFS**, **4× True Peak (dBTP)**, **TT-DR14 Dynamic Range**, digital clipping detection, spectral cutoff / fake-lossless inspection, **20-bit HDCD detection**, **FLAC `STREAMINFO` MD5 verification**, and a full-track **STFT Acoustic Spectrogram**.
  - Built-in **Double-Blind ABX Listening Test** (`A / B / X` live switcher with exact one-tailed binomial `p`-value and copyable report).
  - **Library Audio Quality Audit** with one-click **Markdown (`.md`) & RFC 4180 CSV (`.csv`) report export** and `audioHash` cross-folder duplicate inspection.
- **Immersive Playback, Visualizers, Lyrics Studio, Auto-Mix, Plugins & Networking.**
  - Apple Music-inspired UI with **Windows 11 native DWM Mica backdrop & rounded corners**, **6 global accent themes**, **dynamic OKLab Cover Art accent**, **custom JSON theme import/export**, **bass-reactive Fluid Background bloom**, **96-bar waveform progress scrubber**, **Quad-Mode Visualizer** (click to cycle: `32-Band FFT Spectrum` → `Symmetric Mirrored Ribbon` → `64-Point Triggered Oscilloscope` → `Studio Dual-Channel VU + Phase Meter`), **`F11` Immersive Full-Screen mode**, **Desktop Floating Lyrics** (`Ctrl+Shift+L` with Win32 click-through lock), **Mini Player** (`Ctrl+Shift+M`), Spotlight **Command Palette** (`Ctrl+K`, 35+ commands), **interactive Keyboard Shortcuts editor** (`Ctrl+/`), Win32 global hotkeys, **Windows XInput Gamepad support**, and native Windows tray & SMTC integration.
  - **Auto-Mix Harmonic BPM DJ Set Planner** (`Steady Groove`, `Energy Ramp-Up`, `Night Cool-Down` with 1×/2×/0.5× harmonic BPM chaining, artist cooldown, and one-click **Save Queue as Playlist** in Up Next).
  - Synchronized, bilingual, and word-by-word karaoke lyrics (**LRC**, **Enhanced LRC**, **Apple Music `.ttml`**, **NetEase `.yrc`**) across **3 styles** (Immersive / Centered / Compact), plus the built-in **Interactive Tap-to-Sync Lyrics Studio** (press `Space` while listening to stamp `0.01 s` LRC timestamps, nudge `±0.1 s`, edit raw LRC, save to cache read-only) and plugin online lyrics picker.
  - **Two-Tier Permission-Gated Plugin Host** (`QJSEngine` JS sandbox with 6 capabilities + `searchLyrics` / `searchMetadata` / `importPlaylist` hooks, plus **Pure-C ABI v1 Native Audio Container Plugins** via `ContainerPluginApi.h` / ADR-0004 for strictly read-only streaming format extensions; all plugins disabled by default).
  - Opt-in networking (offline unless enabled, apart from a once-a-day update check you can turn off in *Settings → About*; honoring HTTP/SOCKS5 proxy): **Subsonic / Navidrome**, **Jellyfin / Emby**, **WebDAV / AList** remote libraries, **UPnP / DLNA MediaRenderer** casting, **ListenBrainz / Maloja scrobbler**, **HTTP(S) Internet Radio** (ICY titles), **RSS 2.0 / iTunes Podcasts**, on-demand **MusicBrainz WS/2**, **OBS Studio Browser Source live overlay**, and **PIN-protected LAN Mobile Web Remote**.
- **6-Game Rhythm Libraries & Strictly Read-Only Defaults.**
  - Read-only scanning of **osu!** (`Songs/`, `collection.db` mirror + explicit backup-verified `collection.db` export + **procedural zero-copyright osu! Hitsound Preview Synthesizer**), **Malody**, **StepMania / Etterna / ITGmania**, **Quaver**, **Taiko** (`.tja`), and **Geometry Dash**; beatmap pack & speed-up rate pack grouping; synchronized **background video** & custom MV binding; **osu! Storyboard** GPU rendering (all 35 easings, RGB tint, additive blending); and **Kiai Time** visual pulse.
  - Read-only in-app metadata override editor + explicit lossless FFmpeg stream-copy **Tag Writer** (mandatory byte-verified `.opus.bak.<timestamp>` backup before replace), personal `#tags` with one-click filter chips, 1–5 star ratings, Weekly / Monthly / All-Time Listening Recap, third-party migration importer (foobar2000 / MusicBee / iTunes / `.xspf` / `.pls` / `.m3u8`), moved-file re-linker, and full user-data JSON backup & restore.
- **Free & Open Source.** GPL-3.0-or-later. Every DSP, calibration, measurement, and visualizer feature is 100% free with zero paywalls, accounts, or telemetry.

## Languages

Opus ships with 100% complete **English**, **简体中文**, and **日本語** translations (1,630+ strings, 0 unfinished) in [`i18n/`](i18n/), following the system language by default.

## Documentation

- [Plugin development guide (JS & C ABI v1)](docs/PLUGIN_DEVELOPMENT.md)
- [Feature matrix](docs/FEATURE_MATRIX.md)
- [Product definition](docs/PRODUCT.md)
- [Architecture](docs/ARCHITECTURE.md)
- [Library data model](docs/LIBRARY_MODEL.md)
- [Design system](docs/DESIGN_SYSTEM.md)
- [Coding standards](docs/CODING_STANDARDS.md)
- [Roadmap](docs/ROADMAP.md)

## Download

Get the installer or the portable zip from [Releases](https://github.com/cux-rn/Opus/releases). Windows 10/11, x64.

- Builds are not code-signed yet, so Windows SmartScreen may warn on first launch: choose *More info → Run anyway*. Each release lists the SHA-256 of its files.
- Opus checks once a day whether a newer release is out and shows it in the sidebar; it never downloads or installs anything by itself. Turn the check off in *Settings → About*.
- Found a bug? [Open an issue](https://github.com/cux-rn/Opus/issues/new/choose) and attach `opus.log` (*Settings → About → Open Logs Folder*). What changed in each version: [CHANGELOG](CHANGELOG.md).

## Building & Portable Packaging

Opus builds on Windows 10/11 with MSVC 2022, CMake 4+, Ninja, vcpkg, and Qt 6.11. Step-by-step instructions are in [docs/BUILDING.md](docs/BUILDING.md).

```powershell
pwsh tools/build.ps1 -Preset windows-release -Test
pwsh tools/build.ps1 -Preset windows-release -Run
pwsh tools/package.ps1                             # self-contained portable Windows x64 zip
```

## License

Opus is free software, licensed under the [GNU General Public License v3.0 or later](LICENSE). The libraries and fonts it bundles keep their own licenses: see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

Opus is an independent project. It is not affiliated with or endorsed by ppy Pty Ltd (osu!) or the developers of Malody. Opus does not include any osu! or Malody assets.
