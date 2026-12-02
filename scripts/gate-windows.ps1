<#
.SYNOPSIS
    The merged tree's Windows gate: configure, build and test one preset.

.DESCRIPTION
    Default: windows-msvc-debug (the batch-gate Windows row). A milestone gate adds
    windows-msvc-release. Run it from Developer PowerShell for VS 18, which supplies
    cmake, ctest, Ninja and the compiler.

    A failing run stops at the failing step and the exit code is non-zero, so a
    caller (a batch, a script, an agent) can branch on it.

.PARAMETER Preset
    The configure preset to gate. Default windows-msvc-debug.

.PARAMETER SkipTests
    Configure and build only; no ctest run.

.EXAMPLE
    pwsh -File scripts/gate-windows.ps1
    pwsh -File scripts/gate-windows.ps1 -Preset windows-msvc-release
#>
[CmdletBinding()]
param(
    [string]$Preset = 'windows-msvc-debug',
    [switch]$SkipTests
)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent

if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) {
    throw 'gate-windows: cmake is not on PATH; start Developer PowerShell for VS 18 and run this again'
}

Push-Location $root
try {
    Write-Host "== preset $Preset"
    & cmake --preset $Preset
    if ($LASTEXITCODE -ne 0) { throw "gate-windows: configure failed for $Preset" }

    & cmake --build --preset $Preset
    if ($LASTEXITCODE -ne 0) { throw "gate-windows: build failed for $Preset" }

    if (-not $SkipTests) {
        & ctest --preset $Preset
        if ($LASTEXITCODE -ne 0) { throw "gate-windows: tests failed for $Preset" }
    }

    Write-Host "gate-windows: $Preset PASS"
}
finally {
    Pop-Location
}
