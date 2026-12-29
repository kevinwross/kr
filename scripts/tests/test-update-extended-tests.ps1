#!/usr/bin/env pwsh
<#
.SYNOPSIS
    Focused test for scripts/update-extended-tests.ps1 (task-40).

.DESCRIPTION
    Builds a small synthetic repo under a temporary directory, copies the real
    script into it, and exercises the extended-label maintenance rules with
    synthetic CTest cost data:

      * >=60 s is inclusive and 59.999 s is not;
      * the named kept representative is never labelled on either platform;
      * a row slow on both platforms belongs only to x64 `extended`;
      * the ARM64 list only contains rows left after the x64 list is removed;
      * -Check (and the default mode) is read-only, reports the added/removed
        names and changed quick counts, and exits 1 on drift;
      * -Update rewrites only the two lists and the two quick sections, leaves
        every full section byte-identical, and -Check then passes;
      * same names in the wrong order is reported as a format drift;
      * a slow row with no per-directory label owner is refused;
      * a kept representative missing from both cost datasets is refused.

    Writes nothing outside a temporary directory. Run with:
        pwsh -NoProfile -File scripts/tests/test-update-extended-tests.ps1
#>
[CmdletBinding()]
param(
    [switch]$Keep
)

$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$tool = Join-Path $repoRoot 'scripts/update-extended-tests.ps1'
if (-not (Test-Path -LiteralPath $tool -PathType Leaf)) { throw "cannot find $tool" }
$pwsh = (Get-Process -Id $PID).Path
if (-not $pwsh) { $pwsh = (Get-Command pwsh -ErrorAction Stop).Source }

$scratch = Join-Path ([System.IO.Path]::GetTempPath()) ('kr-update-extended-tests-' + [guid]::NewGuid().ToString('N'))
$scriptsDir = Join-Path $scratch 'scripts'
New-Item -ItemType Directory -Force -Path $scriptsDir | Out-Null
Copy-Item -LiteralPath $tool -Destination (Join-Path $scriptsDir 'update-extended-tests.ps1')

$toolCopy = Join-Path $scriptsDir 'update-extended-tests.ps1'
$policyPath = Join-Path $scriptsDir 'extended-tests-policy.json'
$x64ListPath = Join-Path $scriptsDir 'x64-extended-tests.txt'
$arm64ListPath = Join-Path $scriptsDir 'arm64-extended-tests.txt'
$rowCountsPath = Join-Path $scriptsDir 'row-counts.tsv'
$x64Cost = Join-Path $scratch 'x64-cost.txt'
$arm64Cost = Join-Path $scratch 'arm64-cost.txt'
$x64CostUnknown = Join-Path $scratch 'x64-cost-unknown.txt'

$script:failures = [System.Collections.Generic.List[string]]::new()
function Add-Failure { param([string]$Message) $script:failures.Add($Message) }

function Write-Utf8Lf {
    param([string]$Path, [string]$Text)
    [System.IO.File]::WriteAllText($Path, $Text, [System.Text.UTF8Encoding]::new($false))
}

function Read-Raw {
    param([string]$Path)
    return [System.IO.File]::ReadAllText($Path)
}

function Get-FileHashText {
    param([string]$Path)
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash
}

$prefixes = @('krc_', 'krld_', 'krcm_', 'kr216_', 'kr232_', 'kr32_', 'krdbg_')

function Get-Counts {
    param([string[]]$Names, [string[]]$Excluded)
    $counts = [ordered]@{}
    foreach ($prefix in $prefixes) { $counts[$prefix] = 0 }
    $counts['other'] = 0
    foreach ($name in $Names) {
        $key = 'other'
        foreach ($prefix in $prefixes) {
            if ($name.StartsWith($prefix, [System.StringComparison]::Ordinal)) { $key = $prefix; break }
        }
        $counts[$key] = [int]$counts[$key] + 1
    }
    $counts['total'] = @($Names).Count
    if ($null -ne $Excluded) {
        foreach ($name in $Excluded) {
            $key = 'other'
            foreach ($prefix in $prefixes) {
                if ($name.StartsWith($prefix, [System.StringComparison]::Ordinal)) { $key = $prefix; break }
            }
            $counts[$key] = [int]$counts[$key] - 1
            $counts['total'] = [int]$counts['total'] - 1
        }
    }
    return $counts
}

function Format-Section {
    param([string]$Name, $Counts)
    $lines = @("[$Name]")
    foreach ($key in @('krc_', 'krld_', 'krcm_', 'kr216_', 'kr232_', 'kr32_', 'krdbg_', 'other', 'total')) {
        $lines += ("{0}`t{1}" -f $key, $Counts[$key])
    }
    return ($lines -join "`n")
}

function Format-RowCounts {
    param($FullX64, $FullArm, $QuickX64, $QuickArm)
    $parts = @(
        "# synthetic row-counts for scripts/tests/test-update-extended-tests.ps1",
        (Format-Section 'default' $FullX64),
        (Format-Section 'linux' $FullX64),
        (Format-Section 'sanitize' $FullX64),
        (Format-Section 'sanitize-quick' $QuickX64),
        (Format-Section 'arm64' $FullArm),
        (Format-Section 'sanitize-arm64' $FullArm),
        (Format-Section 'sanitize-quick-arm64' $QuickArm)
    )
    return (($parts -join "`n`n") + "`n")
}

function Invoke-Tool {
    param([string[]]$ExtraArguments, [string]$X64 = $x64Cost)
    $argList = @('-NoProfile', '-File', $toolCopy, '-X64CostData', $X64, '-Arm64CostData', $arm64Cost) + $ExtraArguments
    $outputText = & $pwsh @argList 2>&1 | Out-String
    return [pscustomobject]@{ Output = $outputText; Code = $LASTEXITCODE }
}

function Get-TestSection {
    param([string]$Text, [string]$Section)
    $map = [ordered]@{}
    $inside = $false
    foreach ($line in ($Text -split "`n")) {
        if ($line -match '^\[([^\]]+)\]\s*$') { $inside = ($Matches[1] -ceq $Section); continue }
        if ($inside -and $line -match '^([A-Za-z0-9_]+)\s+(\d+)\s*$') { $map[$Matches[1]] = [int]$Matches[2] }
    }
    return $map
}

function Assert-True {
    param([bool]$Condition, [string]$Message)
    if (-not $Condition) { Add-Failure $Message }
}

function Assert-Contains {
    param([string]$Text, [string]$Needle, [string]$What)
    if (-not $Text.Contains($Needle)) { Add-Failure "$What`: expected output to contain '$Needle'. Output:`n$Text" }
}

function Assert-NotContains {
    param([string]$Text, [string]$Needle, [string]$What)
    if ($Text.Contains($Needle)) { Add-Failure "$What`: expected output NOT to contain '$Needle'. Output:`n$Text" }
}

# Test names. Categories: krc_ (5), krcm_ (1), kr216_ (2 / 3 on ARM), kr232_ (1),
# krdbg_ (1), other (1). The kept row is krc_kept (120 s on both platforms).
$x64Names = @('krc_alpha', 'krc_beta', 'krc_kept', 'krc_shared', 'krc_armfast', 'krdbg_long', 'kr232_fixture', 'kr216_onlyslow', 'kr216_guest_arm', 'krcm_unit', 'other_row')
$arm64Names = @('krc_alpha', 'krc_beta', 'krc_kept', 'krc_shared', 'krc_armfast', 'krdbg_long', 'kr232_fixture', 'kr216_onlyslow', 'kr216_guest_arm', 'kr216_armonly', 'krcm_unit', 'other_row')

$x64CostLines = @(
    'krc_alpha 1 60.0',        # exactly at the threshold -> labelled
    'krc_beta 1 59.999',       # below the threshold -> not labelled
    'krc_kept 1 120.0',        # kept representative -> never labelled
    'krc_shared 1 90.0',       # slow on both -> extended only
    'krc_armfast 1 10.0',
    'krdbg_long 1 75.0',
    'kr232_fixture 1 61.0',
    'kr216_onlyslow 1 30.0',
    'kr216_guest_arm 1 15.0',
    'krcm_unit 1 12.0',
    'other_row 1 5.0'
)
$arm64CostLines = @(
    'krc_alpha 1 65.0',        # already x64-extended -> not on ARM64 list
    'krc_beta 1 61.0',         # ARM64-only slow -> arm64-extended
    'krc_kept 1 120.0',        # kept -> never labelled
    'krc_shared 1 95.0',       # already x64-extended -> not on ARM64 list
    'krc_armfast 1 59.9',
    'krdbg_long 1 10.0',
    'kr232_fixture 1 10.0',
    'kr216_onlyslow 1 70.0',
    'kr216_guest_arm 1 80.0',
    'kr216_armonly 1 60.0',    # exactly at the threshold -> arm64-extended
    'krcm_unit 1 12.0',
    'other_row 1 5.0'
)

# Old (incomplete) snapshots: x64 labels 2 rows; the ARM64 list still carries
# the two rows that should move to x64 extended. Union is 8 either way, which
# mirrors the real maintenance: the ARM64 quick section stays unchanged while
# the x64 quick section shrinks by the newly labelled rows.
$oldX64List = @('kr232_fixture', 'krdbg_long')
$oldArm64List = @('kr216_armonly', 'kr216_guest_arm', 'kr216_onlyslow', 'krc_alpha', 'krc_beta', 'krc_shared')
$expectedX64List = @('kr232_fixture', 'krc_alpha', 'krc_shared', 'krdbg_long')
$expectedArm64List = @('kr216_armonly', 'kr216_guest_arm', 'kr216_onlyslow', 'krc_beta')

$fullX64 = Get-Counts -Names $x64Names
$fullArm64 = Get-Counts -Names $arm64Names
$oldQuickX64 = Get-Counts -Names $x64Names -Excluded $oldX64List
$expectedQuickX64 = Get-Counts -Names $x64Names -Excluded $expectedX64List
$expectedQuickArm64 = Get-Counts -Names $arm64Names -Excluded ($expectedX64List + $expectedArm64List)
$oldQuickArm64 = Get-Counts -Names $arm64Names -Excluded ($oldX64List + $oldArm64List)

function Reset-Scenario {
    Write-Utf8Lf $policyPath ("{`n  `"thresholdSeconds`": 60,`n  `"keptSlowRepresentatives`": [`"krc_kept`"]`n}`n")
    Write-Utf8Lf $x64Cost (($x64CostLines -join "`n") + "`n")
    Write-Utf8Lf $arm64Cost (($arm64CostLines -join "`n") + "`n")
    Write-Utf8Lf $x64ListPath (($oldX64List -join "`n") + "`n")
    Write-Utf8Lf $arm64ListPath (($oldArm64List -join "`n") + "`n")
    Write-Utf8Lf $rowCountsPath (Format-RowCounts $fullX64 $fullArm64 $oldQuickX64 $oldQuickArm64)
}

try {
    # ---- 1. drift: default mode (= -Check) is read-only and explains the diff.
    Reset-Scenario
    $before = @{}
    foreach ($path in @($x64ListPath, $arm64ListPath, $rowCountsPath)) { $before[$path] = Get-FileHashText $path }
    $check1 = Invoke-Tool -ExtraArguments @()
    Assert-True ($check1.Code -eq 1) "check drift: expected exit 1, got $($check1.Code). Output:`n$($check1.Output)"
    Assert-Contains $check1.Output 'x64-extended list drift: current 2, recomputed 4 (+2 -0)' 'check drift'
    Assert-Contains $check1.Output 'extended-tests:   + krc_alpha' 'check drift'
    Assert-Contains $check1.Output 'extended-tests:   + krc_shared' 'check drift'
    Assert-Contains $check1.Output 'arm64-extended list drift: current 6, recomputed 4 (+0 -2)' 'check drift'
    Assert-Contains $check1.Output 'extended-tests:   - krc_alpha' 'check drift'
    Assert-Contains $check1.Output 'extended-tests:   - krc_shared' 'check drift'
    Assert-Contains $check1.Output '[sanitize-quick] drift:' 'check drift'
    Assert-Contains $check1.Output 'krc_ 5 -> 3' 'check drift'
    Assert-Contains $check1.Output 'total 9 -> 7' 'check drift'
    Assert-Contains $check1.Output '[sanitize-quick-arm64] matches (4 rows)' 'check drift'
    Assert-Contains $check1.Output 'CHECK FAILED' 'check drift'
    foreach ($path in @($x64ListPath, $arm64ListPath, $rowCountsPath)) {
        Assert-True ((Get-FileHashText $path) -eq $before[$path]) "check drift must be read-only; $path changed"
    }

    # ---- 2. -Update rewrites only the lists and the quick sections.
    $rowBefore = Read-Raw $rowCountsPath
    $update = Invoke-Tool -ExtraArguments @('-Update')
    Assert-True ($update.Code -eq 0) "update: expected exit 0, got $($update.Code). Output:`n$($update.Output)"
    Assert-Contains $update.Output 'UPDATE PASS' 'update'
    Assert-Contains $update.Output 'updated scripts/x64-extended-tests.txt' 'update'
    Assert-Contains $update.Output 'updated scripts/arm64-extended-tests.txt' 'update'
    Assert-Contains $update.Output 'updated scripts/row-counts.tsv (quick sections only)' 'update'

    $x64Raw = Read-Raw $x64ListPath
    $arm64Raw = Read-Raw $arm64ListPath
    $expectedX64Raw = ($expectedX64List -join "`n") + "`n"
    $expectedArm64Raw = ($expectedArm64List -join "`n") + "`n"
    Assert-True ($x64Raw -ceq $expectedX64Raw) "update: x64 list is not the expected ordinal-sorted LF list. Got:`n$x64Raw"
    Assert-True ($arm64Raw -ceq $expectedArm64Raw) "update: arm64 list is not the expected ordinal-sorted LF list. Got:`n$arm64Raw"
    Assert-True (-not $x64Raw.Contains("`r")) 'update: x64 list must be LF-only'
    Assert-True (-not $arm64Raw.Contains("`r")) 'update: arm64 list must be LF-only'

    # Semantics on the generated lists.
    Assert-True ($x64Raw.Contains("krc_alpha`n")) 'x64 list must include the exactly-60 s row krc_alpha'
    Assert-True (-not $x64Raw.Contains('krc_beta')) 'x64 list must not include 59.999 s krc_beta'
    Assert-True (-not $x64Raw.Contains('krc_kept')) 'x64 list must not include the kept representative'
    Assert-True (-not $arm64Raw.Contains('krc_alpha')) 'arm64 list must exclude rows already in x64 extended'
    Assert-True (-not $arm64Raw.Contains('krc_shared')) 'arm64 list must exclude rows already in x64 extended'
    Assert-True ($arm64Raw.Contains("krc_beta`n")) 'arm64 list must include ARM64-only slow krc_beta'
    Assert-True ($arm64Raw.Contains("kr216_armonly`n")) 'arm64 list must include the exactly-60 s row kr216_armonly'
    Assert-True (-not $arm64Raw.Contains('krc_kept')) 'arm64 list must not include the kept representative'

    # Quick sections and full sections after -Update.
    $rowAfter = Read-Raw $rowCountsPath
    Assert-True (-not $rowAfter.Contains("`r")) 'update: row-counts.tsv must stay LF-only'
    $quickX64After = Get-TestSection $rowAfter 'sanitize-quick'
    $quickArm64After = Get-TestSection $rowAfter 'sanitize-quick-arm64'
    foreach ($key in @($expectedQuickX64.Keys)) {
        Assert-True ($quickX64After[$key] -eq $expectedQuickX64[$key]) "update: [sanitize-quick] $key is $($quickX64After[$key]), expected $($expectedQuickX64[$key])"
    }
    foreach ($key in @($expectedQuickArm64.Keys)) {
        Assert-True ($quickArm64After[$key] -eq $expectedQuickArm64[$key]) "update: [sanitize-quick-arm64] $key is $($quickArm64After[$key]), expected $($expectedQuickArm64[$key])"
    }
    # Every non-quick line is unchanged and the full sections are byte-identical.
    $stripQuick = {
        param([string]$Text)
        $out = [System.Collections.Generic.List[string]]::new()
        $skip = $false
        foreach ($line in ($Text -split "`n")) {
            if ($line -match '^\[([^\]]+)\]\s*$') { $skip = ($Matches[1] -in @('sanitize-quick', 'sanitize-quick-arm64')) }
            if (-not $skip) { $out.Add($line) }
        }
        return ($out -join "`n").TrimEnd("`n")
    }
    $beforeNonQuick = & $stripQuick $rowBefore
    $afterNonQuick = & $stripQuick $rowAfter
    Assert-True ($beforeNonQuick -ceq $afterNonQuick) 'update: a non-quick line or full section changed in row-counts.tsv'
    foreach ($section in @('default', 'linux', 'sanitize', 'arm64', 'sanitize-arm64')) {
        $wantBlock = Format-Section $section $(if ($section -in @('default', 'linux', 'sanitize')) { $fullX64 } else { $fullArm64 })
        Assert-True ($rowAfter.Contains($wantBlock)) "update: full section [$section] changed"
    }

    # ---- 3. -Check passes after -Update.
    $check2 = Invoke-Tool -ExtraArguments @('-Check')
    Assert-True ($check2.Code -eq 0) "check after update: expected exit 0, got $($check2.Code). Output:`n$($check2.Output)"
    Assert-Contains $check2.Output 'x64-extended list matches (4 names)' 'check after update'
    Assert-Contains $check2.Output 'arm64-extended list matches (4 names)' 'check after update'
    Assert-Contains $check2.Output '[sanitize-quick] matches (7 rows)' 'check after update'
    Assert-Contains $check2.Output '[sanitize-quick-arm64] matches (4 rows)' 'check after update'
    Assert-Contains $check2.Output 'CHECK PASS' 'check after update'

    # ---- 4. Same names, wrong order: format drift, fixed by -Update.
    Write-Utf8Lf $x64ListPath ((($expectedX64List | Sort-Object -Descending) -join "`n") + "`n")
    $checkFormat = Invoke-Tool -ExtraArguments @('-Check')
    Assert-True ($checkFormat.Code -eq 1) "format drift: expected exit 1, got $($checkFormat.Code)"
    Assert-Contains $checkFormat.Output 'not the plain ordinal-sorted LF list' 'format drift'
    Assert-Contains $checkFormat.Output 'CHECK FAILED' 'format drift'
    $fix = Invoke-Tool -ExtraArguments @('-Update')
    Assert-True ($fix.Code -eq 0) "format fix: expected exit 0, got $($fix.Code)"
    Assert-True ((Read-Raw $x64ListPath) -ceq $expectedX64Raw) 'format fix: x64 list was not restored to ordinal order'

    # ---- 5. A slow row whose prefix has no per-directory label owner is refused.
    Write-Utf8Lf $x64CostUnknown ((($x64CostLines + @('weird_row 1 100.0')) -join "`n") + "`n")
    $unknown = Invoke-Tool -ExtraArguments @('-Check') -X64 $x64CostUnknown
    Assert-True ($unknown.Code -ne 0) "unknown prefix: expected non-zero exit, got $($unknown.Code)"
    Assert-Contains $unknown.Output 'no extended-label owner loop' 'unknown prefix'
    Assert-True ((Read-Raw $x64ListPath) -ceq $expectedX64Raw) 'unknown prefix: check must not modify the list'

    # ---- 6. A kept representative missing from both datasets is refused.
    $goodPolicy = Read-Raw $policyPath
    Write-Utf8Lf $policyPath ("{`n  `"thresholdSeconds`": 60,`n  `"keptSlowRepresentatives`": [`"krc_kept`", `"krc_missing`"]`n}`n")
    $missingKeep = Invoke-Tool -ExtraArguments @('-Check')
    Assert-True ($missingKeep.Code -ne 0) "missing keep: expected non-zero exit, got $($missingKeep.Code)"
    Assert-Contains $missingKeep.Output 'not present in either cost dataset' 'missing keep'
    Write-Utf8Lf $policyPath $goodPolicy

    # ---- 7. -Update with no drift is a no-op and still reports success.
    $noop = Invoke-Tool -ExtraArguments @('-Update')
    Assert-True ($noop.Code -eq 0) "no-op update: expected exit 0, got $($noop.Code)"
    Assert-Contains $noop.Output 'UPDATE PASS' 'no-op update'
    Assert-True ((Read-Raw $x64ListPath) -ceq $expectedX64Raw) 'no-op update changed the x64 list'
    Assert-True ((Read-Raw $arm64ListPath) -ceq $expectedArm64Raw) 'no-op update changed the arm64 list'
}
finally {
    if (-not $Keep) { Remove-Item -LiteralPath $scratch -Recurse -Force -ErrorAction SilentlyContinue }
    else { Write-Output "test-update-extended-tests: kept $scratch" }
}

if ($script:failures.Count -gt 0) {
    Write-Output 'test-update-extended-tests: FAIL'
    foreach ($failure in $script:failures) { Write-Output "  $failure" }
    exit 1
}
Write-Output 'test-update-extended-tests: PASS (7 scenarios)'
exit 0
