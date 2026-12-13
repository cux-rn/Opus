# Building Opus

Opus currently targets Windows 10 22H2+ and Windows 11 (x64). macOS and Linux will follow; the domain code is plain C++ and already portable.

## Prerequisites

| Tool | Version | Notes |
|---|---|---|
| Visual Studio 2022 | 17.10+ | "Desktop development with C++" workload, Windows 11 SDK |
| CMake | 3.28+ | |
| Ninja | any recent | Visual Studio ships one |
| vcpkg | a recent checkout | set `VCPKG_ROOT` |
| Qt | 6.11 (MSVC 2022, 64-bit) | modules: qtshadertools, qtmultimedia, qtimageformats |
| Python | 3.8+ | only for the helper scripts in `tools/` |
| clang-format | 21.x | only for contributing; CI pins 21.1.0 (`pip install clang-format==21.1.0` works too) |

### Installing Qt

The official Qt online installer works. Without a Qt account, use the helper script, which downloads from the official repository (or a mirror), verifies every archive against the SHA-1 published on download.qt.io and extracts it:

```powershell
python -I tools/install_qt.py --version 6.11.3 --out C:/Qt --modules qtshadertools qtmultimedia qtimageformats
# optional: --mirror https://mirrors.ustc.edu.cn/qtproject
```

aqtinstall 3.3 cannot install Qt 6.11 yet because the repository layout changed; the script exists for that reason.

## Configure the environment

Copy `tools/env.example.ps1` to `tools/env.local.ps1` (git-ignored) and set the paths:

```powershell
$env:VCPKG_ROOT = 'C:/src/vcpkg'
$env:QT_ROOT_DIR = 'C:/Qt/6.11.3/msvc2022_64'
```

## Build, test, run

`tools/build.ps1` sets up the MSVC environment itself, so a normal PowerShell is enough:

```powershell
pwsh tools/build.ps1                         # configure and build (windows-debug)
pwsh tools/build.ps1 -Test                   # also run the unit tests
pwsh tools/build.ps1 -Run                    # build and start Opus
pwsh tools/build.ps1 -Run -AppArgs '--gallery --theme dark'   # one string, split on spaces
pwsh tools/build.ps1 -Preset windows-release
pwsh tools/format.ps1                        # the CI formatting check; -Fix reformats in place
```

Presets: `windows-debug`, `windows-release` (RelWithDebInfo) and `windows-asan` (AddressSanitizer). Inside a Developer PowerShell you can also call `cmake --preset windows-debug` and `cmake --build --preset windows-debug` directly.

vcpkg dependencies are installed automatically on the first configure (manifest mode, `vcpkg.json`).

## Command-line options

| Option | Purpose |
|---|---|
| `--lang system\|en\|zh_CN\|ja` | Interface language (default: follow Windows) |
| `--theme system\|light\|dark` | Appearance |
| `--gallery` | Open the design-system gallery |
| `--capture <png>` | Save a screenshot after the first frame and quit (`--capture-delay <ms>`) |
| `--report <json>` | Write startup timings (first frame, budget) |
| `<files or folders…>` | Play these as a new queue. With Opus already running, they go to that window instead ("Open with Opus" uses this). |

`pwsh tools/build.ps1 -Capture shot.png -AppArgs '--gallery'` builds, captures and prints the startup report. Reviews of UI changes use this.

Logs and crash dumps: `%LOCALAPPDATA%\Opus\logs\opus.log` (the previous run's is `opus.prev.log`) and `opus-<date>-<time>.dmp` after a crash. *Settings → About → Open Logs Folder* opens the folder. Developer runs (`--capture`, `--qml`, `--gallery`) do not write the log.

## Packaging a release

```powershell
pwsh tools/package.ps1                       # build windows-release, then a portable folder and zip in build/dist
pwsh tools/package.ps1 -SkipBuild -Installer # package the current build, plus the Inno Setup installer
```

- The portable folder holds `Opus.exe`, the Qt runtime (`windeployqt`), the vcpkg DLLs, `LICENSE.txt`, `THIRD_PARTY_NOTICES.txt` and a `licenses/` folder with every bundled component's license text. The script stops if any of them is missing: a build must not ship without its notices.
- `-Installer` needs [Inno Setup 6](https://jrsoftware.org/isinfo.php) (`ISCC.exe`; set `OPUS_ISCC` in `tools/env.local.ps1` if it is not in a standard place). The script is `tools/installer/opus.iss`; it installs per user without a UAC prompt and can add Opus to "Open with" for audio files. The version comes from `project(Opus VERSION …)` in `CMakeLists.txt`.
- When you add or update a dependency, update `THIRD_PARTY_NOTICES.md` and the port list in `tools/package.ps1`.
- Opus is GPL-3.0-or-later: whoever receives a build must be able to get its source. Publish the source (for example the public repository at the release tag) alongside the binaries.

## Translations

Source strings are English. Translations live in `i18n/opus_<lang>.ts` (Qt Linguist format).

```powershell
pwsh tools/build.ps1 -Target update_translations   # extract new strings into the .ts files
```

Then edit the `.ts` files with Qt Linguist (`linguist.exe` in the Qt `bin` folder) or any text editor. They are compiled into the executable on the next build.

## Troubleshooting

- **"Found Python version '' … WindowsApps/python.exe" while vcpkg builds a port**: Windows' Store alias for `python.exe` shadows the real interpreter. Put your Python installation first on `PATH`, or turn off the alias in *Settings → Apps → Advanced app settings → App execution aliases*.
- **The app starts but QML modules are missing**: run it through `tools/build.ps1 -Run`, which puts the Qt `bin` folder on `PATH`, or use the packaged build from `tools/package.ps1`.
