#!/usr/bin/env pwsh
<#
.SYNOPSIS
    The merged tree's Windows gate: doctor, configure, build, test and the
    row-count assertion for one preset.

.DESCRIPTION
    Default: windows-msvc-debug (the batch-gate Windows row). A milestone gate adds
    windows-msvc-release. Run it from Developer PowerShell for VS 18, which supplies
    cmake, ctest, Ninja and the compiler.

    A failing run stops at the failing step and the exit code is non-zero, so a
    caller (a batch, a script, an agent) can branch on it.

.PARAMETER Preset
    The configure preset to gate. Default windows-msvc-debug.

.PARAMETER SkipTests
    Configure and build only; no ctest run and no row assertion.

.PARAMETER SkipDoctor
    Do not run scripts/doctor.ps1 first.

.PARAMETER SkipCollect
    Configure with KR_BIN_COLLECT=OFF so the build does not fill the canonical
    collection, and do not require the collection after the build. scripts/gate-x64.ps1
    uses this so the collections are refreshed from the verified build trees only
    at the end; a standalone row still fills the collection as before.

.EXAMPLE
    pwsh -File scripts/gate-windows.ps1
    pwsh -File scripts/gate-windows.ps1 -Preset windows-msvc-release
#>
[CmdletBinding()]
param(
    [string]$Preset = 'windows-msvc-debug',
    [switch]$SkipTests,
    [switch]$SkipDoctor,
    [switch]$SkipCollect
)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent

if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) {
    throw 'gate-windows: cmake is not on PATH; start Developer PowerShell for VS 18 and run this again'
}

Push-Location $root
try {
    if (-not $SkipDoctor) {
        & pwsh -NoProfile -File (Join-Path $root 'scripts/doctor.ps1')
        if ($LASTEXITCODE -ne 0) { throw 'gate-windows: doctor failed' }
    }

    Write-Host "== preset $Preset"
    $configureArgs = @('--preset', $Preset)
    if ($SkipCollect) { $configureArgs += '-DKR_BIN_COLLECT=OFF' }
    & cmake @configureArgs
    if ($LASTEXITCODE -ne 0) { throw "gate-windows: configure failed for $Preset" }

    & cmake --build --preset $Preset
    if ($LASTEXITCODE -ne 0) { throw "gate-windows: build failed for $Preset" }

    # The canonical collections (root CMakeLists kr_bin): Release -> bin/,
    # Debug -> bin/debug/. -SkipCollect leaves them alone for the caller to
    # refresh from the verified build tree after every row has passed.
    $collection = switch ($Preset) {
        'windows-msvc-release' { 'bin' }
        'windows-msvc-debug' { 'bin/debug' }
        default { '' }
    }
    if ($SkipCollect) {
        Write-Host "gate-windows: -SkipCollect: the canonical collection was not filled or checked"
    } elseif ($collection) {
        $expected = @('krc.exe', 'krld.exe', 'kr32.exe', 'kr216.exe', 'kr232.exe')
        foreach ($name in $expected) {
            if (-not (Test-Path (Join-Path $root "$collection/$name"))) {
                throw "gate-windows: $collection/$name is missing after the build"
            }
        }
        Write-Host "gate-windows: $collection/ holds the current executables"
    }

    if (-not $SkipTests) {
        & ctest --preset $Preset
        if ($LASTEXITCODE -ne 0) { throw "gate-windows: tests failed for $Preset" }

        # The row-count table (migration.md §7.2). A test that vanished without the
        # table being updated is a regression, not a greener suite.
        $list = & ctest --preset $Preset -N 2>&1
        $rows = @()
        foreach ($line in $list) {
            if ($line -match '^\s*Test\s+#\d+:\s+(.*?)\s*\.*$') {
                $rows += $Matches[1]
            }
        }
        $table = Get-Content (Join-Path $root 'scripts/row-counts.tsv')
        $section = if ($Preset -match 'sanitize') { '[sanitize]' } else { '[default]' }
        $inSection = $false
        $entries = @()
        foreach ($line in $table) {
            if ($line -match '^\[') {
                $inSection = $line.Trim() -eq $section
                continue
            }
            if ($inSection -and $line.Trim() -ne '' -and -not $line.Trim().StartsWith('#')) {
                $entries += $line
            }
        }
        if ($entries.Count -eq 0) { throw "gate-windows: no $section section in scripts/row-counts.tsv" }
        $sum = 0
        $failed = $false
        Write-Host ("{0,-8} {1,6} {2,6}" -f 'rows', 'found', 'want')
        foreach ($entry in $entries) {
            if ($entry -match '^\s*#' -or $entry.Trim() -eq '') { continue }
            $parts = $entry -split "`t"
            $prefix = $parts[0]
            $expected = [int]$parts[1]
            if ($prefix -eq 'other') { continue }
            if ($prefix -eq 'total') {
                $found = $rows.Count
            } else {
                $found = @($rows | Where-Object { $_.StartsWith($prefix) }).Count
                $sum += $found
            }
            Write-Host ("{0,-8} {1,6} {2,6}" -f $prefix, $found, $expected)
            if ($found -ne $expected) { $failed = $true }
        }
        $otherFound = $rows.Count - $sum
        $otherExpected = [int](($entries | Where-Object { $_ -match '^other\t' }) -split "`t")[1]
        $totalExpected = [int](($entries | Where-Object { $_ -match '^total\t' }) -split "`t")[1]
        Write-Host ("{0,-8} {1,6} {2,6}" -f 'other', $otherFound, $otherExpected)
        if ($otherFound -ne $otherExpected -or $rows.Count -ne $totalExpected) { $failed = $true }
        if ($failed) {
            throw "gate-windows: $Preset does not match scripts/row-counts.tsv [$section]"
        }
        Write-Host "assert-rows: $Preset matches scripts/row-counts.tsv ($($rows.Count) rows)"
    }

    Write-Host "gate-windows: $Preset PASS"
}
finally {
    Pop-Location
}
