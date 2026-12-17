#!/usr/bin/env pwsh
<#
.SYNOPSIS
    Builds the merged tree's release archive: one deterministic zip, its
    SHA256SUMS, and the install tree they were made from.

.DESCRIPTION
    Installs a Release configure into a staged prefix and packs it as
    kr-<version>-<platform>/ with bin/, include/, lib/ and share/ (the staged
    sysroot, runtime and the contracts). The zip is deterministic: entries are
    sorted and every timestamp is fixed, so two builds of the same source produce
    the same bytes. Archives are build output and are never committed (Q13).

    The archive is not a substitute for the packages: krcm and krc keep their
    standalone CMake packages, and this tree's consumer rows prove they install
    and link from a prefix.

.PARAMETER Version
    Release version. Default: the root project() version.

.PARAMETER Platform
    Archive platform tag. Default: windows-x64 on Windows, linux-x64 elsewhere.

.PARAMETER Preset
    Configure preset used when -BuildDir is not given.

.PARAMETER BuildDir
    Configure and build this directory directly instead of a preset. Used by
    verify-release to build two independent trees. The configure sets
    KR_BIN_COLLECT=OFF, so a temporary build never copies its executables or
    sysroot into the checkout's canonical bin/ collections (bin/ is only
    collected by the presets' normal kr_bin target or refresh-canonical-bins).

.PARAMETER OutDir
    Where the archive and SHA256SUMS are written. Default build/releases.

.PARAMETER SkipBuild
    Pack the existing install tree without configuring or building.
#>
[CmdletBinding()]
param(
    [string]$Version = '',
    [string]$Platform = '',
    [string]$Preset = 'windows-msvc-release',
    [string]$BuildDir = '',
    [string]$OutDir = 'build/releases',
    [switch]$SkipBuild
)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
Set-Location $root

if (-not $Version) {
    $cmakeText = Get-Content 'CMakeLists.txt' -Raw
    if ($cmakeText -match 'project\(kr VERSION ([0-9.]+)') {
        $Version = $Matches[1]
    } else {
        throw 'release: cannot read the root project version'
    }
}
if (-not $Platform) {
    $Platform = if ($IsWindows -or $env:OS -eq 'Windows_NT') { 'windows-x64' } else { 'linux-x64' }
}

$configuration = 'Release'
if (-not $BuildDir) {
    $BuildDir = "build/$Preset"
    & cmake --preset $Preset
    if ($LASTEXITCODE -ne 0) { throw "release: configure failed for $Preset" }
    & cmake --build --preset $Preset
    if ($LASTEXITCODE -ne 0) { throw "release: build failed for $Preset" }
} else {
    # A temporary build root (verify-release builds two of them) must not touch
    # the checkout's canonical collections: the root kr_bin target is what
    # fills <repo>/bin and <repo>/bin/debug, and it is part of ALL unless
    # KR_BIN_COLLECT is off. The gate's normal preset builds keep the default.
    & cmake -S $root -B $BuildDir -G 'Visual Studio 18 2026' -A x64 -DKR_BIN_COLLECT=OFF
    if ($LASTEXITCODE -ne 0) { throw "release: configure failed for $BuildDir" }
    & cmake --build $BuildDir --config $configuration
    if ($LASTEXITCODE -ne 0) { throw "release: build failed for $BuildDir" }
}

$stageRoot = "build/release-stage"
$prefix = Join-Path $stageRoot "prefix-$Platform"
if (Test-Path $prefix) { Remove-Item -Recurse -Force $prefix }
& cmake --install $BuildDir --prefix $prefix --config $configuration
if ($LASTEXITCODE -ne 0) { throw "release: install failed for $BuildDir" }

$archiveDir = "kr-$Version-$Platform"
$stage = Join-Path $stageRoot $archiveDir
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
New-Item -ItemType Directory -Force -Path $stage | Out-Null
Copy-Item -Recurse (Join-Path $prefix '*') $stage

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$zipPath = Join-Path $OutDir "$archiveDir.zip"
if (Test-Path $zipPath) { Remove-Item -Force $zipPath }

# Deterministic zip: sorted relative paths and one fixed timestamp for every
# entry. CompressionLevel is fixed too, so the bytes do not depend on the host's
# clock or on directory enumeration order.
Add-Type -AssemblyName System.IO.Compression | Out-Null
Add-Type -AssemblyName System.IO.Compression.FileSystem | Out-Null
$fixedTime = [DateTimeOffset]::new(2000, 1, 1, 0, 0, 0, [TimeSpan]::Zero)
$files = Get-ChildItem -Path $stage -Recurse -File | ForEach-Object {
    [pscustomobject]@{
        FullName = $_.FullName
        Relative = [System.IO.Path]::GetRelativePath($stage, $_.FullName).Replace('\', '/')
    }
} | Sort-Object Relative

$zipStream = [System.IO.File]::Create($zipPath)
try {
    $zip = [System.IO.Compression.ZipArchive]::new(
        $zipStream, [System.IO.Compression.ZipArchiveMode]::Create, $false)
    try {
        foreach ($file in $files) {
            $entryName = "$archiveDir/$($file.Relative)"
            $entry = $zip.CreateEntry($entryName,
                [System.IO.Compression.CompressionLevel]::Optimal)
            $entry.LastWriteTime = $fixedTime
            $entryStream = $entry.Open()
            try {
                $source = [System.IO.File]::OpenRead($file.FullName)
                try { $source.CopyTo($entryStream) } finally { $source.Dispose() }
            } finally {
                $entryStream.Dispose()
            }
        }
    } finally {
        $zip.Dispose()
    }
} finally {
    $zipStream.Dispose()
}

$hash = (Get-FileHash -Algorithm SHA256 -LiteralPath $zipPath).Hash.ToLowerInvariant()
$sumsPath = Join-Path $OutDir 'SHA256SUMS'
"$hash  $archiveDir.zip" | Set-Content -LiteralPath $sumsPath -NoNewline
Add-Content -LiteralPath $sumsPath -Value ''

Write-Host "release: $zipPath"
Write-Host "release: $sumsPath"
Write-Host "release: $($files.Count) file(s), sha256 $hash"
