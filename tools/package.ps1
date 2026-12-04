# SPDX-License-Identifier: GPL-3.0-or-later
<#
.SYNOPSIS
    Package a self-contained portable Windows x64 build of Opus using windeployqt.

.EXAMPLE
    pwsh tools/package.ps1                                   # build windows-release and create portable zip
    pwsh tools/package.ps1 -SkipBuild                        # package an already-built windows-release
    pwsh tools/package.ps1 -SkipBuild -OutputDir .agy/dist -ZipPath .agy/Opus-portable.zip
#>
[CmdletBinding()]
param(
    [ValidateSet('windows-release', 'windows-debug')]
    [string]$Preset = 'windows-release',
    [string]$OutputDir = '',
    [string]$ZipPath = '',
    [switch]$SkipBuild,
    [switch]$NoZip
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
Get-ChildItem -Path $buildDir -Filter '*.dll' -File | ForEach-Object {
    Copy-Item -Path $_.FullName -Destination $OutputDir
}

# 2. Include license and bilingual README files required for GPL-3.0-or-later redistribution.
foreach ($doc in 'LICENSE', 'README.md', 'README.zh-CN.md') {
    $src = Join-Path $repo $doc
    if (Test-Path $src) {
        Copy-Item -Path $src -Destination $OutputDir
    }
}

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
