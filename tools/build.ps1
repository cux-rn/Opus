# SPDX-License-Identifier: GPL-3.0-or-later
<#
.SYNOPSIS
    Configure, build, test and run Opus from a plain PowerShell (no Developer Prompt needed).

.EXAMPLE
    pwsh tools/build.ps1                      # configure + build windows-debug
    pwsh tools/build.ps1 -Test                # ... and run the unit tests
    pwsh tools/build.ps1 -Run -AppArgs '--gallery'
    pwsh tools/build.ps1 -Capture shot.png -AppArgs '--theme dark --lang ja'
    pwsh tools/build.ps1 -Target update_translations

.NOTES
    Machine paths come from tools/env.local.ps1 (git-ignored; copy tools/env.example.ps1).
#>
[CmdletBinding()]
param(
    [ValidateSet('windows-debug', 'windows-release', 'windows-asan')]
    [string]$Preset = 'windows-debug',
    [string]$Target = '',
    [switch]$Test,
    [switch]$Run,
    [string]$Capture = '',
    # One string, split on spaces, so it survives `pwsh -File` (which flattens arrays).
    [string]$AppArgs = '',
    [int]$CaptureDelay = 1200,
    [switch]$Fresh
)

$appArgList = @()
if ($AppArgs) { $appArgList = @($AppArgs -split '\s+' | Where-Object { $_ }) }

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot

$localEnv = Join-Path $PSScriptRoot 'env.local.ps1'
if (Test-Path $localEnv) { . $localEnv }

foreach ($name in 'VCPKG_ROOT', 'QT_ROOT_DIR') {
    if (-not (Get-Item "env:$name" -ErrorAction SilentlyContinue)) {
        throw "$name is not set. Copy tools/env.example.ps1 to tools/env.local.ps1 and fill it in."
    }
}

# MSVC environment (cl, link, Windows SDK), imported once per shell.
if (-not $env:VCToolsInstallDir) {
    $vs = $env:OPUS_VS_DIR
    if (-not $vs) {
        $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
        if (Test-Path $vswhere) {
            $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
        }
    }
    if (-not $vs) { throw 'Visual Studio 2022 with C++ tools not found. Set OPUS_VS_DIR in tools/env.local.ps1.' }
    $vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
    $dump = & cmd.exe /d /c "`"$vcvars`" >nul 2>&1 && set"
    foreach ($line in $dump) {
        if ($line -match '^([^=]+)=(.*)$') { Set-Item -Path "env:$($Matches[1])" -Value $Matches[2] }
    }
    if (-not $env:VCToolsInstallDir) { throw "vcvars64.bat did not set up MSVC ($vcvars)." }
}

# Prefer the configured CMake over the one Visual Studio puts on PATH; Qt DLLs for running.
$pathParts = @("$env:QT_ROOT_DIR\bin")
if ($env:OPUS_CMAKE_DIR) { $pathParts = @($env:OPUS_CMAKE_DIR) + $pathParts }
# The Microsoft Store alias python.exe in WindowsApps fools meson-based vcpkg ports (rubberband)
# even when a real Python comes first on PATH; this process does not need anything from there.
$inherited = @($env:PATH -split ';' | Where-Object { $_ -and $_ -notmatch '\\Microsoft\\WindowsApps\\?$' })
$env:PATH = ($pathParts + $inherited) -join ';'

Push-Location $repo
try {
    $configureArgs = @('--preset', $Preset)
    if ($Fresh) { $configureArgs += '--fresh' }
    & cmake @configureArgs
    if ($LASTEXITCODE -ne 0) { throw 'configure failed' }

    $buildArgs = @('--build', '--preset', $Preset)
    if ($Target) { $buildArgs += @('--target', $Target) }
    & cmake @buildArgs
    if ($LASTEXITCODE -ne 0) { throw 'build failed' }

    if ($Test) {
        & ctest --preset $Preset
        if ($LASTEXITCODE -ne 0) { throw 'tests failed' }
    }

    # qt_standard_project_setup() puts all executables in the build directory root.
    $exe = Join-Path $repo "build\$Preset\Opus.exe"
    if ($Capture) {
        $png = [System.IO.Path]::GetFullPath($Capture)
        $report = [System.IO.Path]::ChangeExtension($png, '.json')
        $env:QT_FORCE_STDERR_LOGGING = '1'
        # The threaded render loop advances animations only as frames are presented; with the
        # display asleep (unattended runs) nothing animates. The basic loop keeps captures deterministic.
        $env:QSG_RENDER_LOOP = 'basic'
        $captureArgs = @('--capture', $png, '--capture-delay', "$CaptureDelay", '--report', $report) + $appArgList
        $proc = Start-Process -FilePath $exe -ArgumentList $captureArgs -PassThru -Wait -NoNewWindow
        if ($proc.ExitCode -ne 0) { throw "Opus exited with $($proc.ExitCode)" }
        Write-Host "capture: $png"
        Get-Content $report
    } elseif ($Run) {
        & $exe @appArgList
    }
} finally {
    Pop-Location
}
