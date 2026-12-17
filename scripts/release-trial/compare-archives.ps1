# Compares two release archives by extracted relative path and SHA-256.
#
#   pwsh -File scripts/release-trial/compare-archives.ps1 -Old <zip> -New <zip> -Out <md>
#
# Used by task-192 to show that a verifier run from a clean worktree produces
# the same file set as the final-tip archive, and by task-194 to show the
# archives built from LF and CRLF checkouts are byte-identical. Host binaries
# that embed the configure-time staged sysroot path may differ in bytes.
param(
    [Parameter(Mandatory = $true)][string]$Old,
    [Parameter(Mandatory = $true)][string]$New,
    [string]$Out = ''
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem | Out-Null
$repo = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$base = Join-Path $repo 'build\release-trial\archive-compare'
if (Test-Path $base) { Remove-Item -Recurse -Force $base }
foreach ($pair in @(@{ Tag = 'old'; Zip = (Resolve-Path $Old).Path }, @{ Tag = 'new'; Zip = (Resolve-Path $New).Path })) {
    $dest = Join-Path $base $pair.Tag
    New-Item -ItemType Directory -Force -Path $dest | Out-Null
    [System.IO.Compression.ZipFile]::ExtractToDirectory($pair.Zip, $dest)
}
function Get-Manifest([string]$Dir) {
    $root = Join-Path $Dir 'kr-0.2.0-windows-x64'
    $map = @{}
    Get-ChildItem $root -Recurse -File | ForEach-Object {
        $rel = [System.IO.Path]::GetRelativePath($root, $_.FullName).Replace('\', '/')
        $map[$rel] = (Get-FileHash -Algorithm SHA256 -LiteralPath $_.FullName).Hash.ToLowerInvariant()
    }
    return $map
}
$oldMap = Get-Manifest (Join-Path $base 'old')
$newMap = Get-Manifest (Join-Path $base 'new')
$onlyOld = @($oldMap.Keys | Where-Object { -not $newMap.ContainsKey($_) } | Sort-Object)
$onlyNew = @($newMap.Keys | Where-Object { -not $oldMap.ContainsKey($_) } | Sort-Object)
$differ = @($oldMap.Keys | Where-Object { $newMap.ContainsKey($_) -and $oldMap[$_] -ne $newMap[$_] } | Sort-Object)
$same = @($oldMap.Keys | Where-Object { $newMap.ContainsKey($_) -and $oldMap[$_] -eq $newMap[$_] })
Write-Host "old=$($oldMap.Count) new=$($newMap.Count) identical=$($same.Count) differ=$($differ.Count) onlyOld=$($onlyOld.Count) onlyNew=$($onlyNew.Count)"
foreach ($f in $differ) { Write-Host "  differs: $f" }
foreach ($f in $onlyOld) { Write-Host "  only old: $f" }
foreach ($f in $onlyNew) { Write-Host "  only new: $f" }
if ($Out) {
    $lines = @('# Archive comparison', '',
        "- old: ``$Old`` ($($oldMap.Count) files)",
        "- new: ``$New`` ($($newMap.Count) files)",
        "- identical files: $($same.Count)",
        "- differing files: $($differ.Count)",
        "- only old: $($onlyOld.Count); only new: $($onlyNew.Count)", '',
        '| File | Difference |', '|---|---|')
    foreach ($f in $differ) { $lines += "| ``$f`` | different bytes |" }
    foreach ($f in $onlyOld) { $lines += "| ``$f`` | only in old |" }
    foreach ($f in $onlyNew) { $lines += "| ``$f`` | only in new |" }
    Set-Content -LiteralPath $Out -Value ($lines -join "`n") -Encoding utf8
}
if ($onlyOld.Count -or $onlyNew.Count) { throw 'archive comparison: file sets differ' }
