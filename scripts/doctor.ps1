#!/usr/bin/env pwsh
# Reports the tools the merged tree's gates need. Exits non-zero when a required
# tool is missing, so a broken host says so before a build fails halfway.
#
#   pwsh -File scripts/doctor.ps1

$ErrorActionPreference = 'Continue'
$missing = 0

function Report-Tool {
    param([string]$Name, [string]$Command, [string[]]$Arguments)
    $tool = Get-Command $Command -ErrorAction SilentlyContinue
    if (-not $tool) {
        Write-Host ("{0,-14} MISSING" -f $Name)
        $script:missing = 1
        return
    }
    $version = ''
    try {
        $version = (& $tool.Source @Arguments 2>&1 | Select-Object -First 1 | Out-String).Trim()
    } catch {
        $version = '(version query failed)'
    }
    Write-Host ("{0,-14} {1}" -f $Name, $version)
}

Write-Host '== windows gate tools'
Report-Tool cmake cmake @('--version')
Report-Tool ctest ctest @('--version')
Report-Tool ninja ninja @('--version')
Report-Tool cl cl @('/nologo', '/?')
Report-Tool git git @('--version')
Report-Tool node node @('--version')

if (Get-Command wsl.exe -ErrorAction SilentlyContinue) {
    $distro = ''
    try {
        $distro = ((wsl.exe --list --quiet 2>&1 | Where-Object { $_.Trim() -ne '' } |
            Select-Object -First 1 | Out-String).Trim() -replace "`0", '')
    } catch {
        $distro = '(not queryable)'
    }
    Write-Host ("{0,-14} {1}" -f 'wsl', $distro)
} else {
    Write-Host ("{0,-14} absent (the Linux gate needs it)" -f 'wsl')
}

if ($missing -ne 0) {
    Write-Error 'doctor: at least one required tool is missing'
    exit 1
}
Write-Host 'doctor: PASS'
