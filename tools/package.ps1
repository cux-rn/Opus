# SPDX-License-Identifier: GPL-3.0-or-later
<#
.SYNOPSIS
    Package a self-contained portable Windows x64 build of Opus using windeployqt.

.EXAMPLE
    pwsh tools/package.ps1                                   # build windows-release and create portable zip
    pwsh tools/package.ps1 -SkipBuild                        # package an already-built windows-release
    pwsh tools/package.ps1 -SkipBuild -OutputDir .agy/dist -ZipPath .agy/Opus-portable.zip
    pwsh tools/package.ps1 -SkipBuild -Installer             # also build the Inno Setup installer
#>
[CmdletBinding()]
param(
    [ValidateSet('windows-release', 'windows-debug')]
    [string]$Preset = 'windows-release',
    [string]$OutputDir = '',
    [string]$ZipPath = '',
    [switch]$SkipBuild,
    [switch]$NoZip,
    # Builds tools/installer/opus.iss with Inno Setup 6 (ISCC.exe on PATH, in Program Files, or
    # per-user under %LOCALAPPDATA%\Programs; or set OPUS_ISCC in tools/env.local.ps1).
    [switch]$Installer
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot

$localEnv = Join-Path $PSScriptRoot 'env.local.ps1'
if (Test-Path $localEnv) { . $localEnv }

if (-not $env:QT_ROOT_DIR) {
    throw 'QT_ROOT_DIR is not set. Copy tools/env.example.ps1 to tools/env.local.ps1 and fill it in.'
}

$windeployqt = Join-Path $env:QT_ROOT_DIR 'bin\windeployqt.exe'
if (-not (Test-Path $windeployqt)) {
    throw "windeployqt.exe not found at $windeployqt"
}

if (-not $SkipBuild) {
    & (Join-Path $PSScriptRoot 'build.ps1') -Preset $Preset -Test
    if ($LASTEXITCODE -ne 0) { throw 'build/test failed before packaging' }
}

$buildDir = Join-Path $repo "build\$Preset"
$exePath = Join-Path $buildDir 'Opus.exe'
if (-not (Test-Path $exePath)) {
    throw "Executable not found at $exePath. Run without -SkipBuild first."
}

if (-not $OutputDir) {
    $OutputDir = Join-Path $repo 'build\dist\Opus-portable'
} else {
    $OutputDir = [System.IO.Path]::GetFullPath($OutputDir)
}

if (-not $ZipPath -and -not $NoZip) {
    $ZipPath = Join-Path (Split-Path -Parent $OutputDir) 'Opus-windows-x64-portable.zip'
} elseif ($ZipPath) {
    $ZipPath = [System.IO.Path]::GetFullPath($ZipPath)
}

if (Test-Path $OutputDir) {
    Remove-Item -Recurse -Force $OutputDir
}
New-Item -ItemType Directory -Path $OutputDir | Out-Null

# 1. Copy Opus.exe and all runtime DLLs staged alongside it by vcpkg (FFmpeg, soxr, rubberband, sqlite3, etc.).
Copy-Item -Path $exePath -Destination $OutputDir
Get-ChildItem -Path $buildDir -Filter '*.dll' -File |
    Where-Object { $_.Name -notlike 'gtest*.dll' -and $_.Name -notlike 'gmock*.dll' } |
    ForEach-Object {
        Copy-Item -Path $_.FullName -Destination $OutputDir
    }

# 2. Licenses: Opus's own (GPL-3.0-or-later), the third-party notices, and every bundled
#    component's license text (THIRD_PARTY_NOTICES.md lists them; keep both in sync).
#    The license documents get a .txt name so a double-click opens them, and Settings -> About
#    opens them by these names (AppSettings::bundledDocumentUrl).
$docs = [ordered]@{ 'LICENSE' = 'LICENSE.txt'; 'THIRD_PARTY_NOTICES.md' = 'THIRD_PARTY_NOTICES.txt';
                    'README.md' = 'README.md'; 'README.zh-CN.md' = 'README.zh-CN.md' }
foreach ($doc in $docs.Keys) {
    $src = Join-Path $repo $doc
    if (-not (Test-Path $src)) {
        throw "$doc is missing: a build must not ship without its license notices."
    }
    Copy-Item -Path $src -Destination (Join-Path $OutputDir $docs[$doc])
}
$licenseDir = Join-Path $OutputDir 'licenses'
New-Item -ItemType Directory -Path $licenseDir | Out-Null
$vcpkgShare = Join-Path $buildDir 'vcpkg_installed\x64-windows\share'
foreach ($port in 'ffmpeg', 'rubberband', 'signalsmith-stretch', 'signalsmith-dsp', 'soxr', 'libsamplerate',
                  'sleef', 'sqlite3', 'nlohmann-json', 'tl-expected') {
    $src = Join-Path $vcpkgShare "$port\copyright"
    if (-not (Test-Path $src)) {
        throw "License text of $port not found at $src"
    }
    Copy-Item -Path $src -Destination (Join-Path $licenseDir "$port.txt")
}
Copy-Item -Path (Join-Path $repo 'resources\licenses\LGPL-3.0.txt') -Destination (Join-Path $licenseDir 'Qt-LGPL-3.0.txt')
Copy-Item -Path (Join-Path $repo 'resources\fonts\Inter-LICENSE.txt') -Destination (Join-Path $licenseDir 'Inter-OFL.txt')

# 3. Deploy Qt 6 runtime DLLs, QML modules, imageformat plugins, and TLS backend via windeployqt.
$deployMode = if ($Preset -eq 'windows-debug') { '--debug' } else { '--release' }
$deployArgs = @(
    $deployMode,
    '--qmldir', (Join-Path $repo 'qml'),
    '--no-opengl-sw',
    '--no-system-d3d-compiler',
    '--no-translations',
    (Join-Path $OutputDir 'Opus.exe')
)
Write-Host "Running windeployqt ($deployMode) -> $OutputDir"
& $windeployqt @deployArgs
if ($LASTEXITCODE -ne 0) {
    throw "windeployqt failed with exit code $LASTEXITCODE"
}

$files = Get-ChildItem -Path $OutputDir -Recurse -File
$totalMb = [math]::Round((($files | Measure-Object -Property Length -Sum).Sum / 1MB), 2)
Write-Host "Portable bundle ready: $($files.Count) files, $totalMb MB at $OutputDir"

if (-not $NoZip -and $ZipPath) {
    $zipParent = Split-Path -Parent $ZipPath
    if (-not (Test-Path $zipParent)) {
        New-Item -ItemType Directory -Path $zipParent | Out-Null
    }
    if (Test-Path $ZipPath) {
        Remove-Item -Force $ZipPath
    }
    Compress-Archive -Path (Join-Path $OutputDir '*') -DestinationPath $ZipPath -CompressionLevel Optimal
    $zipInfo = Get-Item $ZipPath
    $zipMb = [math]::Round(($zipInfo.Length / 1MB), 2)
    $sha = (Get-FileHash -Path $ZipPath -Algorithm SHA256).Hash
    Write-Host "Portable archive: $ZipPath ($zipMb MB)"
    Write-Host "SHA-256: $sha"
}

if ($Installer) {
    $cmake = Get-Content (Join-Path $repo 'CMakeLists.txt') -Raw
    if ($cmake -notmatch 'project\(Opus\s+VERSION\s+([0-9.]+)') {
        throw 'Could not read the project VERSION from CMakeLists.txt'
    }
    $version = $Matches[1]
    $isccCmd = Get-Command ISCC.exe -ErrorAction SilentlyContinue
    $iscc = @($env:OPUS_ISCC,
              $(if ($isccCmd) { $isccCmd.Source }),
              (Join-Path ${env:ProgramFiles(x86)} 'Inno Setup 6\ISCC.exe'),
              (Join-Path $env:LOCALAPPDATA 'Programs\Inno Setup 6\ISCC.exe')) |
        Where-Object { $_ -and (Test-Path $_) } | Select-Object -First 1
    if (-not $iscc) {
        throw 'Inno Setup 6 (ISCC.exe) not found. Install it or set OPUS_ISCC in tools/env.local.ps1.'
    }
    $installerOut = Split-Path -Parent $OutputDir
    & $iscc "/DSourceDir=$OutputDir" "/DAppVersion=$version" "/DOutputDir=$installerOut" `
        (Join-Path $repo 'tools\installer\opus.iss')
    if ($LASTEXITCODE -ne 0) {
        throw "ISCC failed with exit code $LASTEXITCODE"
    }
    $setup = Join-Path $installerOut "Opus-$version-windows-x64-setup.exe"
    Write-Host "Installer: $setup"
    Write-Host "SHA-256: $((Get-FileHash -Path $setup -Algorithm SHA256).Hash)"
}
