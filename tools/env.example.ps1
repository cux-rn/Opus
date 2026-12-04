# SPDX-License-Identifier: GPL-3.0-or-later
# Copy to tools/env.local.ps1 (git-ignored) and adjust the paths for your machine.
# tools/build.ps1 dot-sources it before building.

$env:VCPKG_ROOT = 'C:/src/vcpkg'                          # a vcpkg checkout
$env:QT_ROOT_DIR = 'C:/Qt/6.11.3/msvc2022_64'             # Qt 6.11 for MSVC 2022, 64-bit
# $env:OPUS_VS_DIR = 'C:/Program Files/Microsoft Visual Studio/2022/Community'  # if vswhere cannot find it
# $env:OPUS_CMAKE_DIR = 'C:/Program Files/CMake/bin'       # to prefer this CMake over Visual Studio's
# $env:OPUS_CLANG_FORMAT = 'C:/Program Files/LLVM/bin/clang-format.exe'  # tools/format.ps1, if not on PATH
