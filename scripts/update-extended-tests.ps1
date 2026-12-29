#!/usr/bin/env pwsh
<#
.SYNOPSIS
    Recompute the measured long-test labels and the quick row-count sections.

.DESCRIPTION
    The `extended` label (x64) and the `arm64-extended` label (ARM64) are
    measured snapshots, not a permanent policy. The shared rule lives in
    scripts/extended-tests-policy.json:

      * a row is labelled on a platform when its sanitize cost data shows
        elapsed time >= thresholdSeconds (60 s);
      * the same named kept slow representatives are never labelled, on either
        platform, so the routine smoke set keeps a small representative slow
        set in the run.

    From the two CTest cost-data files this script computes the expected
    membership of:

      scripts/x64-extended-tests.txt       the x64-measured `extended` rows
      scripts/arm64-extended-tests.txt     the ARM64-measured `arm64-extended`
                                           rows left after `extended` is removed

    and the expected `[sanitize-quick]` and `[sanitize-quick-arm64]` sections
    of scripts/row-counts.tsv (the full sections minus the labelled rows). Both
    lists are plain sorted names (ordinal, one per line, LF, trailing newline).
    The `[sanitize]`, `[sanitize-arm64]` and all other sections are never
    modified: the full suites keep every row.

    -Check (the default) is read-only: it prints every added or removed name,
    every changed quick count, and exits 1 when the files on disk differ from
    the recomputation. -Update rewrites the two lists and the two quick
    sections, prints the same reviewable diff, and leaves every other line of
    scripts/row-counts.tsv untouched.

    Cost data is CTest's Testing/Temporary/CTestCostData.txt. For x64 take it
    from a linux-sanitize build tree (the WSL ext4 mirror path is
    ~/mirrors/kr/build/linux-sanitize/Testing/Temporary/CTestCostData.txt); for
    ARM64 take the snapshot from the bitwhiz linux-sanitize build tree and keep
    the two files with the gate evidence. Record their paths (and run
    -Check/-Update output) in the maintenance note.

    The x64 label is applied by per-directory loops in krc/tests/CMakeLists.txt
    (krc_, krld_), debugger/CMakeLists.txt (krdbg_) and vm/kr232/CMakeLists.txt
    (kr232_); the ARM64 label by loops in krc/tests/CMakeLists.txt and
    vm/kr216/tests/CMakeLists.txt. A slow row with no such owner prefix is
    refused rather than silently left unlabelled.

.PARAMETER X64CostData
    Path to the x64 linux-sanitize CTestCostData.txt snapshot.

.PARAMETER Arm64CostData
    Path to the ARM64 linux-sanitize CTestCostData.txt snapshot.

.PARAMETER Check
    Read-only comparison (the default):exit 0 when in sync, exit 1 on drift.

.PARAMETER Update
    Rewrite the two lists and the two quick-count sections from the cost data.

.EXAMPLE
    pwsh -NoProfile -File scripts/update-extended-tests.ps1 `
        -X64CostData build/extended-tests/1746bd8/x64-sanitize.CTestCostData.txt `
        -Arm64CostData build/gate-arm64/0545a83/CTestCostData-0545a83.txt -Check

.EXAMPLE
    pwsh -NoProfile -File scripts/update-extended-tests.ps1 `
        -X64CostData build/extended-tests/1746bd8/x64-sanitize.CTestCostData.txt `
        -Arm64CostData build/gate-arm64/0545a83/CTestCostData-0545a83.txt -Update
#>
[CmdletBinding(DefaultParameterSetName = 'Check')]
param(
    [Parameter(Mandatory = $true, ParameterSetName = 'Check')]
    [Parameter(Mandatory = $true, ParameterSetName = 'Update')]
    [string]$X64CostData,

    [Parameter(Mandatory = $true, ParameterSetName = 'Check')]
    [Parameter(Mandatory = $true, ParameterSetName = 'Update')]
    [string]$Arm64CostData,

    [Parameter(ParameterSetName = 'Check')]
    [switch]$Check,

    [Parameter(ParameterSetName = 'Update')]
    [switch]$Update
)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent

$policyPath = Join-Path $root 'scripts/extended-tests-policy.json'
$x64ListPath = Join-Path $root 'scripts/x64-extended-tests.txt'
$arm64ListPath = Join-Path $root 'scripts/arm64-extended-tests.txt'
$rowCountsPath = Join-Path $root 'scripts/row-counts.tsv'

$prefixes = @('krc_', 'krld_', 'krcm_', 'kr216_', 'kr232_', 'kr32_', 'krdbg_')
# Per-directory label loops own these prefixes (CMake cannot set properties on
# tests declared in another directory, so the shared lists are read in each
# owner directory). A new slow prefix needs a loop in its owner directory first.
$x64OwnerPattern = '^(krc_|krld_|krdbg_|kr232_)'
$arm64OwnerPattern = '^(krc_|krld_|kr216_)'

function Fail {
    param([string]$Message)
    throw "extended-tests: $Message"
}

function Get-SortedNames {
    param([string[]]$Names)
    $list = [System.Collections.Generic.List[string]]::new()
    foreach ($name in @($Names)) { $list.Add([string]$name) }
    $list.Sort([System.StringComparer]::Ordinal)
    return ,$list.ToArray()
}

function Read-CostData {
    param([string]$Path, [string]$Label)
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        Fail "$Label cost data not found: $Path"
    }
    $times = [System.Collections.Generic.Dictionary[string, double]]::new([System.StringComparer]::Ordinal)
    $lineNo = 0
    foreach ($line in [System.IO.File]::ReadLines($Path)) {
        $lineNo++
        if ([string]::IsNullOrWhiteSpace($line) -or $line -match '^\s*---\s*$') { continue }
        if ($line -notmatch '^(\S+)\s+(\d+)\s+([0-9]+(?:\.[0-9]+)?(?:[eE][+-]?[0-9]+)?)\s*$') {
            Fail "$Label cost data $Path line ${lineNo} is not a CTest cost line: $line"
        }
        $name = $Matches[1]
        $seconds = [double]::Parse($Matches[3], [System.Globalization.CultureInfo]::InvariantCulture)
        if ($times.ContainsKey($name)) { Fail "$Label cost data $Path lists '$name' more than once" }
        $times.Add($name, $seconds)
    }
    if ($times.Count -eq 0) { Fail "$Label cost data $Path has no test rows" }
    return $times
}

function Get-RowSection {
    param([string[]]$Lines, [string]$Section)
    $map = [ordered]@{}
    $inside = $false
    foreach ($line in $Lines) {
        if ($line -match '^\s*\[([^\]]+)\]\s*$') {
            $inside = ($Matches[1] -ceq $Section)
            continue
        }
        if ($inside -and $line -match '^([A-Za-z0-9_]+)\s+(\d+)\s*$') {
            $map[$Matches[1]] = [int]$Matches[2]
        }
    }
    if ($map.Count -eq 0) { Fail "scripts/row-counts.tsv has no [$Section] section" }
    return $map
}

function Get-NamePrefix {
    param([string]$Name)
    foreach ($prefix in $prefixes) {
        if ($Name.StartsWith($prefix, [System.StringComparison]::Ordinal)) { return $prefix }
    }
    return 'other'
}

function Get-PrefixCounts {
    param([string[]]$Names)
    $counts = [ordered]@{}
    foreach ($prefix in $prefixes) { $counts[$prefix] = 0 }
    $counts['other'] = 0
    foreach ($name in @($Names)) {
        $key = Get-NamePrefix $name
        $counts[$key] = [int]$counts[$key] + 1
    }
    return $counts
}

function Get-QuickCounts {
    param($Full, [string[]]$Excluded, [string]$Label)
    $fullMap = [ordered]@{}
    foreach ($key in @($Full.Keys)) { $fullMap[$key] = [int]$Full[$key] }
    $excludedCounts = Get-PrefixCounts -Names $Excluded
    $quick = [ordered]@{}
    foreach ($key in @($fullMap.Keys)) {
        if ($key -eq 'total') {
            $quick[$key] = [int]$fullMap[$key] - @($Excluded).Count
        } elseif ($key -eq 'other') {
            $quick[$key] = [int]$fullMap[$key] - [int]$excludedCounts['other']
        } elseif ($fullMap.Contains($key)) {
            $quick[$key] = [int]$fullMap[$key] - [int]$excludedCounts[$key]
        } else {
            $quick[$key] = [int]$fullMap[$key]
        }
    }
    $sum = $quick['other']
    foreach ($prefix in $prefixes) { $sum += $quick[$prefix] }
    if ($sum -ne $quick['total']) {
        Fail "$Label quick counts do not add up: prefixes + other = $sum but total = $($quick['total'])"
    }
    if ($quick['total'] -lt 0 -or @($quick.Keys | Where-Object { [int]$quick[$_] -lt 0 }).Count -gt 0) {
        Fail "$Label quick counts would be negative; the full section and the label lists disagree"
    }
    return $quick
}

function Get-ListDrift {
    param([string]$Label, [string]$Path, [string[]]$ExpectedNames)
    $expectedText = if (@($ExpectedNames).Count -eq 0) { '' } else { (@($ExpectedNames) -join "`n") + "`n" }
    $exists = Test-Path -LiteralPath $Path -PathType Leaf
    $raw = if ($exists) { [System.IO.File]::ReadAllText($Path) } else { '' }
    $current = @()
    if ($raw.Length -gt 0) { $current = @($raw -split "\r?\n" | Where-Object { $_ -ne '' }) }
    $expectedSet = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::Ordinal)
    foreach ($name in @($ExpectedNames)) { [void]$expectedSet.Add($name) }
    $currentSet = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::Ordinal)
    foreach ($name in $current) { [void]$currentSet.Add($name) }
    $added = @(@($ExpectedNames) | Where-Object { -not $currentSet.Contains($_) })
    $removed = @($current | Where-Object { -not $expectedSet.Contains($_) } | Sort-Object -Unique)
    return [pscustomobject]@{
        Label = $Label
        Path = $Path
        Exists = $exists
        Raw = $raw
        Current = $current
        Added = $added
        Removed = $removed
        Duplicates = $current.Count - $currentSet.Count
        SameText = ($exists -and ($raw -ceq $expectedText))
        ExpectedCount = @($ExpectedNames).Count
        ExpectedText = $expectedText
    }
}

function Write-ListDrift {
    param($Drift)
    if (-not $Drift.Exists) {
        Write-Host "extended-tests: $($Drift.Label) list missing: $($Drift.Path) (expected $($Drift.ExpectedCount) names)"
        return $true
    }
    $nameDrift = ($Drift.Added.Count -gt 0 -or $Drift.Removed.Count -gt 0)
    if ((-not $nameDrift) -and $Drift.SameText -and $Drift.Duplicates -eq 0) {
        Write-Host "extended-tests: $($Drift.Label) list matches ($($Drift.ExpectedCount) names)"
        return $false
    }
    Write-Host "extended-tests: $($Drift.Label) list drift: current $($Drift.Current.Count), recomputed $($Drift.ExpectedCount) (+$($Drift.Added.Count) -$($Drift.Removed.Count))"
    foreach ($name in $Drift.Added) { Write-Host "extended-tests:   + $name" }
    foreach ($name in $Drift.Removed) { Write-Host "extended-tests:   - $name" }
    if ($Drift.Duplicates -gt 0) {
        Write-Host "extended-tests:   duplicate names in list: $($Drift.Duplicates)"
    }
    if (-not $nameDrift) {
        Write-Host 'extended-tests:   same names, but the file is not the plain ordinal-sorted LF list with a trailing newline'
    }
    return $true
}

function Write-QuickDrift {
    param([string]$Section, $Current, $Expected)
    $keys = @($Expected.Keys)
    $diff = @($keys | Where-Object { $Current[$_] -ne $Expected[$_] })
    if ($diff.Count -eq 0 -and @($Current.Keys).Count -eq $keys.Count) {
        Write-Host "extended-tests: [$Section] matches ($($Expected['total']) rows)"
        return $false
    }
    Write-Host "extended-tests: [$Section] drift:"
    foreach ($key in $keys) {
        if ($Current[$key] -ne $Expected[$key]) {
            Write-Host ("extended-tests:   {0} {1} -> {2}" -f $key, $Current[$key], $Expected[$key])
        }
    }
    $extra = @(@($Current.Keys) | Where-Object { $keys -notcontains $_ })
    foreach ($key in $extra) { Write-Host "extended-tests:   unexpected key '$key' = $($Current[$key])" }
    return $true
}

function Set-QuickSectionText {
    param([string]$Raw, [string]$Section, $Values)
    $endsWithNewline = $Raw.EndsWith("`n")
    $body = if ($endsWithNewline) { $Raw.Substring(0, $Raw.Length - 1) } else { $Raw }
    $lines = [System.Collections.Generic.List[string]]::new()
    foreach ($line in ($body -split "`n")) { $lines.Add($line) }
    $header = -1
    for ($i = 0; $i -lt $lines.Count; $i++) {
        if ($lines[$i] -match ("^\s*\[" + [regex]::Escape($Section) + "\]\s*$")) { $header = $i; break }
    }
    if ($header -lt 0) { Fail "scripts/row-counts.tsv has no [$Section] section to update" }
    $end = $header + 1
    while ($end -lt $lines.Count -and $lines[$end] -notmatch '^\s*\[') { $end++ }
    $rebuilt = [System.Collections.Generic.List[string]]::new()
    for ($i = 0; $i -lt $header; $i++) { $rebuilt.Add($lines[$i]) }
    $rebuilt.Add("[$Section]")
    foreach ($key in @($Values.Keys)) { $rebuilt.Add(("{0}`t{1}" -f $key, $Values[$key])) }
    if ($end -lt $lines.Count) { $rebuilt.Add('') }
    for ($i = $end; $i -lt $lines.Count; $i++) { $rebuilt.Add($lines[$i]) }
    $text = $rebuilt -join "`n"
    if ($endsWithNewline) { $text += "`n" }
    return $text
}

function Write-TextFile {
    param([string]$Path, [string]$Text)
    [System.IO.File]::WriteAllText($Path, $Text, [System.Text.UTF8Encoding]::new($false))
}

function Get-RelativePath {
    param([string]$Path)
    if ($Path.StartsWith($root, [System.StringComparison]::OrdinalIgnoreCase)) {
        return $Path.Substring($root.Length).TrimStart('\', '/').Replace('\', '/')
    }
    return $Path
}

# ---- policy and cost data ---------------------------------------------------
if (-not (Test-Path -LiteralPath $policyPath -PathType Leaf)) { Fail "policy file not found: $policyPath" }
$policy = Get-Content -LiteralPath $policyPath -Raw | ConvertFrom-Json
$threshold = [double]$policy.thresholdSeconds
if ($threshold -le 0) { Fail 'scripts/extended-tests-policy.json thresholdSeconds must be positive' }
$keep = @($policy.keptSlowRepresentatives | ForEach-Object { [string]$_ })
if ($keep.Count -eq 0) { Fail 'scripts/extended-tests-policy.json has no keptSlowRepresentatives' }
$keepSet = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::Ordinal)
foreach ($name in $keep) {
    if (-not $keepSet.Add($name)) { Fail "scripts/extended-tests-policy.json lists kept representative '$name' twice" }
}

$x64Times = Read-CostData -Path $X64CostData -Label 'x64'
$arm64Times = Read-CostData -Path $Arm64CostData -Label 'ARM64'
$missingKeep = @($keep | Where-Object { -not $x64Times.ContainsKey($_) -and -not $arm64Times.ContainsKey($_) })
if ($missingKeep.Count -gt 0) {
    Fail "kept representative(s) not present in either cost dataset: $($missingKeep -join ', ')"
}

$thresholdText = $threshold.ToString([System.Globalization.CultureInfo]::InvariantCulture)
$x64AllSlow = @($x64Times.GetEnumerator() | Where-Object { $_.Value -ge $threshold } | ForEach-Object { $_.Key })
$x64Slow = Get-SortedNames -Names @($x64AllSlow | Where-Object { -not $keepSet.Contains($_) })
$x64Kept = @($x64AllSlow | Where-Object { $keepSet.Contains($_) })
$x64SlowSet = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::Ordinal)
foreach ($name in $x64Slow) { [void]$x64SlowSet.Add($name) }

$arm64AfterX64 = @($arm64Times.GetEnumerator() | Where-Object { -not $x64SlowSet.Contains($_.Key) })
$arm64AllSlow = @($arm64AfterX64 | Where-Object { $_.Value -ge $threshold } | ForEach-Object { $_.Key })
$arm64Slow = Get-SortedNames -Names @($arm64AllSlow | Where-Object { -not $keepSet.Contains($_) })
$arm64Kept = @($arm64AllSlow | Where-Object { $keepSet.Contains($_) })
$arm64SlowSet = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::Ordinal)
foreach ($name in $arm64Slow) { [void]$arm64SlowSet.Add($name) }
$overlap = @($x64Slow | Where-Object { $arm64SlowSet.Contains($_) })
if ($overlap.Count -gt 0) { Fail "x64-extended and arm64-extended would overlap: $($overlap -join ', ')" }
$unionNames = Get-SortedNames -Names @($x64Slow + $arm64Slow)

$badX64 = @($x64Slow | Where-Object { $_ -notmatch $x64OwnerPattern })
if ($badX64.Count -gt 0) {
    Fail "x64 slow row(s) have no extended-label owner loop ($x64OwnerPattern): $($badX64 -join ', '). Add a per-directory loop in the owning component before refreshing."
}
$badArm = @($arm64Slow | Where-Object { $_ -notmatch $arm64OwnerPattern })
if ($badArm.Count -gt 0) {
    Fail "ARM64 slow row(s) have no arm64-extended-label owner loop ($arm64OwnerPattern): $($badArm -join ', ')."
}

function Get-Hash {
    param([string]$Path)
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
}

Write-Host ("extended-tests: x64 cost data {0} ({1} rows, {2} >= {3} s; {4} labelled, {5} kept; sha256 {6})" -f `
    $X64CostData, $x64Times.Count, $x64AllSlow.Count, $thresholdText, $x64Slow.Count, $x64Kept.Count, (Get-Hash $X64CostData))
Write-Host ("extended-tests: arm64 cost data {0} ({1} rows, {2} >= {3} s; {4} remain after x64 extended, {5} labelled, {6} kept; sha256 {7})" -f `
    $Arm64CostData, $arm64Times.Count, @($arm64Times.GetEnumerator() | Where-Object { $_.Value -ge $threshold }).Count, $thresholdText,
    $arm64AllSlow.Count, $arm64Slow.Count, $arm64Kept.Count, (Get-Hash $Arm64CostData))
Write-Host ("extended-tests: rule: >= {0} s on a platform's sanitize cost data, except {1} named kept representatives (scripts/extended-tests-policy.json)" -f $thresholdText, $keep.Count)
Write-Host ("extended-tests: recomputed: {0} x64-extended + {1} arm64-extended = {2} excluded from the routine smoke set" -f $x64Slow.Count, $arm64Slow.Count, $unionNames.Count)

# ---- expected quick sections ------------------------------------------------
if (-not (Test-Path -LiteralPath $rowCountsPath -PathType Leaf)) { Fail "scripts/row-counts.tsv not found: $rowCountsPath" }
$rowRaw = [System.IO.File]::ReadAllText($rowCountsPath)
$rowLines = @($rowRaw -split "\r?\n")
$fullX64 = Get-RowSection -Lines $rowLines -Section 'sanitize'
$fullArm64 = Get-RowSection -Lines $rowLines -Section 'sanitize-arm64'
foreach ($pair in @(@('sanitize', $fullX64), @('sanitize-arm64', $fullArm64))) {
    $sum = [int]$pair[1]['other']
    foreach ($prefix in $prefixes) { $sum += [int]$pair[1][$prefix] }
    if ($sum -ne [int]$pair[1]['total']) {
        Fail "scripts/row-counts.tsv [$($pair[0])] prefixes + other = $sum but total = $($pair[1]['total'])"
    }
}
$currentQuickX64 = Get-RowSection -Lines $rowLines -Section 'sanitize-quick'
$currentQuickArm64 = Get-RowSection -Lines $rowLines -Section 'sanitize-quick-arm64'
$expectedQuickX64 = Get-QuickCounts -Full $fullX64 -Excluded $x64Slow -Label '[sanitize-quick]'
$expectedQuickArm64 = Get-QuickCounts -Full $fullArm64 -Excluded $unionNames -Label '[sanitize-quick-arm64]'

# ---- report the diff --------------------------------------------------------
$drift = $false
$x64Drift = Get-ListDrift -Label 'x64-extended' -Path $x64ListPath -ExpectedNames $x64Slow
$arm64Drift = Get-ListDrift -Label 'arm64-extended' -Path $arm64ListPath -ExpectedNames $arm64Slow
if (Write-ListDrift $x64Drift) { $drift = $true }
if (Write-ListDrift $arm64Drift) { $drift = $true }
if (Write-QuickDrift -Section 'sanitize-quick' -Current $currentQuickX64 -Expected $expectedQuickX64) { $drift = $true }
if (Write-QuickDrift -Section 'sanitize-quick-arm64' -Current $currentQuickArm64 -Expected $expectedQuickArm64) { $drift = $true }

$summary = "x64-extended {0}, arm64-extended {1}, union {2}; [sanitize-quick] {3} rows, [sanitize-quick-arm64] {4} rows" -f `
    $x64Slow.Count, $arm64Slow.Count, $unionNames.Count, $expectedQuickX64['total'], $expectedQuickArm64['total']

if ($Update) {
    $quickText = Set-QuickSectionText -Raw $rowRaw -Section 'sanitize-quick' -Values $expectedQuickX64
    $quickText = Set-QuickSectionText -Raw $quickText -Section 'sanitize-quick-arm64' -Values $expectedQuickArm64
    $newLines = @($quickText -split "\r?\n")
    # Guard: the full sections and every other section must be byte-identical.
    foreach ($section in @('default', 'linux', 'sanitize', 'arm64', 'sanitize-arm64')) {
        $before = Get-RowSection -Lines $rowLines -Section $section
        $after = Get-RowSection -Lines $newLines -Section $section
        foreach ($key in @($before.Keys)) {
            if ($before[$key] -ne $after[$key]) { Fail "internal guard: updating the quick sections changed [$section] $key" }
        }
    }
    foreach ($section in @('sanitize-quick', 'sanitize-quick-arm64')) {
        $before = Get-RowSection -Lines $newLines -Section $section
        $want = if ($section -eq 'sanitize-quick') { $expectedQuickX64 } else { $expectedQuickArm64 }
        foreach ($key in @($want.Keys)) {
            if ($before[$key] -ne $want[$key]) { Fail "internal guard: [$section] $key is $($before[$key]), expected $($want[$key])" }
        }
    }
    if (-not $x64Drift.SameText) { Write-TextFile -Path $x64ListPath -Text $x64Drift.ExpectedText; Write-Host "extended-tests: updated $(Get-RelativePath $x64ListPath)" }
    if (-not $arm64Drift.SameText) { Write-TextFile -Path $arm64ListPath -Text $arm64Drift.ExpectedText; Write-Host "extended-tests: updated $(Get-RelativePath $arm64ListPath)" }
    if ($quickText -cne $rowRaw) { Write-TextFile -Path $rowCountsPath -Text $quickText; Write-Host "extended-tests: updated $(Get-RelativePath $rowCountsPath) (quick sections only)" }
    Write-Host "extended-tests: UPDATE PASS ($summary)"
    exit 0
}

if ($drift) {
    Write-Host "extended-tests: CHECK FAILED ($summary); re-run with -Update to apply the recomputed labels and quick counts"
    exit 1
}
Write-Host "extended-tests: CHECK PASS ($summary)"
exit 0
