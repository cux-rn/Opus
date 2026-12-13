# Third-party software in Opus

Opus is free software under the GNU General Public License, version 3 or later (see `LICENSE`).
Builds of Opus include the components below, each under its own license. The full license texts
ship with every build in the `licenses/` folder next to `Opus.exe`; the source code of each
component is available from the project linked here.

Opus links the components dynamically where their license asks for it (Qt, FFmpeg, soxr), so you
can replace those libraries with your own builds of the same version.

| Component | Version | License | Source |
|---|---|---|---|
| Qt (Core, Gui, Network, Qml, Quick, Quick Effects, Quick Shapes, Svg, and the plugins `windeployqt` adds) | 6.11.3 | LGPL-3.0-only (`licenses/Qt-LGPL-3.0.txt`, with the GPL-3.0 text in `LICENSE`) | https://download.qt.io/official_releases/qt/ |
| FFmpeg (libavcodec, libavformat, libavfilter, libavutil, libswresample, libswscale), built without the GPL parts | 9.0.1 | LGPL-2.1-or-later (`licenses/ffmpeg.txt`) | https://ffmpeg.org/download.html |
| Rubber Band Library | 4.0.0 | GPL-2.0-or-later (`licenses/rubberband.txt`) | https://breakfastquay.com/rubberband/ |
| Signalsmith Stretch | 1.1.0 | MIT (`licenses/signalsmith-stretch.txt`) | https://github.com/Signalsmith-Audio/signalsmith-stretch |
| Signalsmith DSP | 1.6.2 | MIT (`licenses/signalsmith-dsp.txt`) | https://github.com/Signalsmith-Audio/dsp |
| SoX Resampler (libsoxr) | 0.1.3 | LGPL-2.1-or-later (`licenses/soxr.txt`) | https://sourceforge.net/projects/soxr/ |
| libsamplerate | 0.2.2 | BSD-2-Clause (`licenses/libsamplerate.txt`) | https://github.com/libsndfile/libsamplerate |
| SLEEF | 3.9.0 | BSL-1.0 (`licenses/sleef.txt`) | https://github.com/shibatch/sleef |
| SQLite | 3.53.4 | Public domain (`licenses/sqlite3.txt`) | https://sqlite.org/ |
| JSON for Modern C++ (nlohmann/json) | 3.12.0 | MIT (`licenses/nlohmann-json.txt`) | https://github.com/nlohmann/json |
| tl::expected | 1.3.1 | CC0-1.0 (`licenses/tl-expected.txt`) | https://github.com/TartanLlama/expected |
| Inter (typeface) | bundled in `resources/fonts` | SIL Open Font License 1.1 (`licenses/Inter-OFL.txt`) | https://rsms.me/inter/ |

Data that Opus downloads only when you ask for it (it is not part of the build):

- OPRA headphone EQ profiles, CC BY-SA 4.0, https://github.com/opra-project/OPRA (Equalizer panel,
  "Sync OPRA"). The app credits OPRA where the profiles are listed.

Packaging: `tools/package.ps1` copies these license texts from the vcpkg build
(`vcpkg_installed/x64-windows/share/<port>/copyright`) and from `resources/` into `licenses/`.
When a dependency is added or updated, update this table and the list in `tools/package.ps1`
(ARCHITECTURE §9).
