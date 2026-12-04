# SPDX-License-Identifier: GPL-3.0-or-later
<#
.SYNOPSIS
    Runs the same clang-format check as CI over every C++ file in the repository.

.EXAMPLE
    pwsh tools/format.ps1          # check only; lists the files that need formatting
    pwsh tools/format.ps1 -Fix     # reformat them in place

.NOTES
    CI pins clang-format 21.1.0. Set OPUS_CLANG_FORMAT in tools/env.local.ps1 if clang-format is
    not on PATH. Untracked (new) files are checked too, so run this before committing.
#>
[CmdletBinding()]
param([switch]$Fix)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot

$localEnv = Join-Path $PSScriptRoot 'env.local.ps1'
if (Test-Path $localEnv) { . $localEnv }

$clangFormat = if ($env:OPUS_CLANG_FORMAT) { $env:OPUS_CLANG_FORMAT } else { 'clang-format' }
if (-not (Get-Command $clangFormat -ErrorAction SilentlyContinue)) {
    throw "clang-format not found. Install LLVM 21 or set OPUS_CLANG_FORMAT in tools/env.local.ps1."
}
$version = & $clangFormat --version
if ($version -notmatch 'version 21\.') {
    Write-Warning "CI uses clang-format 21.1.0; this is: $version"
}

Push-Location $repo
try {
    $files = @(git ls-files '*.cpp' '*.h') + @(git ls-files --others --exclude-standard '*.cpp' '*.h') |
        Sort-Object -Unique
    if ($Fix) {
        & $clangFormat -i --style=file @files
        if ($LASTEXITCODE -ne 0) { throw 'clang-format failed' }
    }
    $report = & $clangFormat --dry-run --Werror --style=file @files 2>&1
    $bad = @($report | ForEach-Object { "$_" } | Where-Object { $_ -match '^(.+?\.(cpp|h)):\d+:\d+: error' } |
        ForEach-Object { $Matches[1] } | Sort-Object -Unique)
    if ($bad.Count -gt 0) {
        Write-Host "needs formatting ($($bad.Count)): run pwsh tools/format.ps1 -Fix"
        $bad | ForEach-Object { Write-Host "  $_" }
        exit 1
    }
    Write-Host "clang-format: $($files.Count) files clean"
} finally {
    Pop-Location
}
