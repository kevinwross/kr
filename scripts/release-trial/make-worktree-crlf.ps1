# Converts the tracked text files of a worktree to CRLF to reproduce the main
# checkout's legacy EOL state (core.autocrlf=true), so the release archive can be
# tested for EOL independence at one revision and one build root.
#
#   pwsh -File build/release-trial/make-worktree-crlf.ps1 -Worktree <dir> -ReferenceRepo <main repo>
#
# The path list comes from the reference checkout's `git ls-files --eol` (every
# tracked path whose working-tree form is w/crlf). Binary assets are untouched.
param(
    [Parameter(Mandatory = $true)][string]$Worktree,
    [string]$ReferenceRepo = ''
)
$ErrorActionPreference = 'Stop'
$work = (Resolve-Path $Worktree).Path
if (-not $ReferenceRepo) { $ReferenceRepo = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent }
$ref = (Resolve-Path $ReferenceRepo).Path
$lines = & git -C $ref ls-files --eol
if ($LASTEXITCODE -ne 0) { throw 'make-worktree-crlf: cannot list reference EOL state' }
$paths = @()
foreach ($line in $lines) {
    $parts = $line -split "`t", 2
    if ($parts.Count -lt 2) { continue }
    if ($parts[0] -match '\bw/crlf\b') { $paths += $parts[1] }
}
$latin1 = [System.Text.Encoding]::Latin1
$converted = 0
$already = 0
$missing = 0
foreach ($rel in $paths) {
    $target = Join-Path $work $rel
    if (-not (Test-Path -LiteralPath $target)) { $missing++; continue }
    $bytes = [System.IO.File]::ReadAllBytes($target)
    $text = $latin1.GetString($bytes)
    if ($text -match "`r`n") { $already++; continue }
    $crlf = $text.Replace("`r`n", "`n").Replace("`n", "`r`n")
    [System.IO.File]::WriteAllBytes($target, $latin1.GetBytes($crlf))
    $converted++
}
Write-Host "make-worktree-crlf: converted=$converted alreadyCRLF=$already missing=$missing (reference paths=$($paths.Count))"
