# Audits the KDBG source records of the images built in a staged release tree.
#
#   pwsh -File scripts/release-trial/kdbg-audit.ps1 -Root C:\kr -Out build/release-trial/kdbg-audit.md
#
# Every recorded source must be a release-root-relative path that exists under
# -Root; an absolute path or a path resolving outside the root is a failure.
param(
    [string]$Root = 'C:\kr',
    [string]$Out = ''
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path $Root).Path
$krc = Join-Path $root 'bin\krc.exe'
$images = @()
$images += Get-ChildItem (Join-Path $root 'examples\build') -Recurse -File -ErrorAction SilentlyContinue |
    Where-Object { $_.Extension -in '.kr32', '.kr216', '.kr232' }
$images += Get-ChildItem (Join-Path $root 'kros') -Recurse -File -ErrorAction SilentlyContinue |
    Where-Object { $_.Extension -in '.kr32', '.kr216', '.kr232' }
$images = $images | Sort-Object FullName

$rows = @()
$totalSources = 0
$totalMissing = 0
$totalOutside = 0
$failed = 0
$noKdbg = 0
foreach ($image in $images) {
    $relative = [System.IO.Path]::GetRelativePath($root, $image.FullName).Replace('\', '/')
    $dump = & $krc --dump-symbols $image.FullName 2>&1 | Out-String
    if ($LASTEXITCODE -ne 0) {
        if ($dump -match "section '\.kdbg' was not found") {
            $rows += [pscustomobject]@{ Image = $relative; Sources = 0; Missing = 0; Outside = 0; Note = 'no KDBG section' }
            $noKdbg++
        } else {
            $rows += [pscustomobject]@{ Image = $relative; Sources = 0; Missing = 0; Outside = 0; Note = 'dump failed' }
            $failed++
        }
        continue
    }
    $sources = @()
    foreach ($line in ($dump -split "`r?`n")) {
        if ($line -match '^source \d+ (.+)$') { $sources += $Matches[1].Trim() }
    }
    $missing = 0
    $outside = 0
    foreach ($source in $sources) {
        $normalized = $source.Replace('\', '/')
        if ([System.IO.Path]::IsPathRooted($normalized)) {
            $outside++
            continue
        }
        $full = [System.IO.Path]::GetFullPath((Join-Path $root $normalized))
        if (-not $full.StartsWith($root + [System.IO.Path]::DirectorySeparatorChar)) {
            $outside++
        } elseif (-not (Test-Path -LiteralPath $full)) {
            $missing++
        }
    }
    $totalSources += $sources.Count
    $totalMissing += $missing
    $totalOutside += $outside
    $rows += [pscustomobject]@{ Image = $relative; Sources = $sources.Count; Missing = $missing; Outside = $outside; Note = '' }
}

$rows | Format-Table -AutoSize | Out-String -Width 220 | Write-Host
$summary = "images=$($images.Count) sourced=$($totalSources) missing=$totalMissing outside=$totalOutside noKdbg=$noKdbg failed=$failed"
Write-Host "kdbg-audit: $summary"
if ($Out) {
    $lines = @('# KDBG source-path audit', '', "Root: ``$root``", '', "Summary: $summary", '',
        '| Image | Sources | Missing | Outside | Note |', '|---|---|---|---|---|')
    foreach ($row in $rows) {
        $lines += "| ``$($row.Image)`` | $($row.Sources) | $($row.Missing) | $($row.Outside) | $($row.Note) |"
    }
    Set-Content -LiteralPath $Out -Value ($lines -join "`n") -Encoding utf8
}
if ($totalMissing -gt 0 -or $totalOutside -gt 0 -or $failed -gt 0) {
    throw "kdbg-audit: $summary"
}
