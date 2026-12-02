# Builds the P0 parity-corpus manifest (p0-checklist.md §0.5).
#
# Every tracked file of the five imported repositories, excluding build output, git state,
# distributions and third-party trees, with a hash, a size, an automatic class guess and a
# frozen flag. `class` is a heuristic: review it rather than trusting it.
#
#   pwsh -File p0\make-parity-corpus.ps1
#
[CmdletBinding()]
param(
    [string]$Family = 'C:\Users\kevin\repos',
    [string]$Out = 'C:\Users\kevin\repos\kr\p0\parity-corpus.tsv'
)

$ErrorActionPreference = 'Stop'
$repos = 'krcompiler', 'kr32', 'kr216', 'kr232', 'krdbg'
$excludeDirs = '\\(build|\.git|dist|vm|third_party|\.agents)\\'

$frozenPatterns = @(
    'tests/fixtures/listing/.*\.lst$',
    'presenter/golden\.ppm$',
    'tests/fixtures/vmcli/surface1\.json$',
    'fixtures/.*\.(hash|sha256|presentation-hash)$',
    'tests/fixtures/presenter/.*\.ppm$',
    'goldens/.*\.hash$'
)

function Get-Class([string]$rel) {
    $r = $rel -replace '\\', '/'
    if ($r -match '\.ppm$') { return 'golden-binary' }
    if ($r -match '\.(hash|sha256|presentation-hash)$') { return 'golden-hash' }
    if ($r -match '\.lst$') { return 'golden-text' }
    if ($r -match '(^|/)(targets|sysroot|src216|kr32os|examples|benchmarks)/') { return 'guest-source' }
    if ($r -match '(^|/)tests/fixtures/') { return 'fixture' }
    if ($r -match '\.(kr16|kr32|kr216|kr232|k232|kex|k32|kro|bin)$') { return 'guest-image' }
    if ($r -match '\.(c|cc|cpp|cxx|h|hpp|s|S)$') { return 'host-source' }
    if ($r -match '\.(md|txt|json|schema|cmake|ps1|sh|mjs|py|cmd)$') { return 'text' }
    return 'other'
}

$rows = New-Object System.Collections.Generic.List[string]
foreach ($repo in $repos) {
    $root = Join-Path $Family $repo
    if (-not (Test-Path $root)) { continue }
    Get-ChildItem $root -Recurse -File -Force |
        Where-Object { $_.FullName -notmatch $excludeDirs } |
        ForEach-Object {
            $rel = $_.FullName.Substring($root.Length + 1)
            $norm = $rel -replace '\\', '/'
            $frozen = 'no'
            foreach ($pattern in $frozenPatterns) {
                if ($norm -match $pattern) { $frozen = 'yes'; break }
            }
            $hash = (Get-FileHash $_.FullName -Algorithm SHA256).Hash
            $rows.Add(("{0}`t{1}`t{2}`t{3}`t{4}`t{5}`t{6}" -f
                $repo, $norm, $hash, $_.Length, (Get-Class $rel), 'review', $frozen))
        }
}

$header = "repo`tpath`tsha256`tbytes`tclass`tproducer`tfrozen"
$dir = Split-Path -Parent $Out
if (-not (Test-Path $dir)) { New-Item -ItemType Directory -Force $dir | Out-Null }
Set-Content -LiteralPath $Out -Value (@($header) + $rows) -Encoding UTF8
Write-Host ("parity-corpus: {0} files -> {1}" -f $rows.Count, $Out)
