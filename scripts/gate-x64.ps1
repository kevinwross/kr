#!/usr/bin/env pwsh
<#
.SYNOPSIS
    The x64 gate: Windows Debug/Release by default, plus Linux gcc-debug/clang-
    debug/sanitize/gcc-release when -IncludeLinux is passed; one suite at a time,
    from clean build trees, with the canonical collections refreshed only after
    every row passes at a clean, unchanged tip.

.DESCRIPTION
    Run from Developer PowerShell for VS 18 on the Windows x64 dev host. The
    ordinary batch gate is `-Batch`: Windows Debug and Linux GCC Debug only, with
    canonical refresh skipped. By default (no switches) the gate runs Windows
    Debug and Release. Pass -IncludeLinux to add the four Linux rows
    (scripts/gate-x64.sh in WSL, which refreshes the ext4 mirror at
    ~/mirrors/kr and builds there). The full six-row matrix is the nightly /
    milestone gate. Every row runs its full suite and its row-count assertion
    from scripts/row-counts.tsv through the existing gate scripts; rows run one
    at a time.

    The gate refuses before deleting or building anything unless the tree is
    clean, HEAD is readable, the host tools and scripts are present and (with
    -IncludeLinux) the Linux half's own plan passes. It deletes the selected
    preset build trees so the evidence is clean builds, not incremental objects.
    Rows run with the collection copy disabled (-SkipCollect / --no-collect); the
    canonical collections under bin/ and bin/debug/ are refreshed from those
    verified build trees at the very end, and only after every selected row passes
    at the same clean revision. The refresh is checked against the revision before
    the gate reports PASS; a failure to refresh fails the gate.

    A failing row stops the run with a summary naming the row and the log; later
    rows do not run and no canonical collection is refreshed. Logs and a
    summary.txt go under build/gate-x64/<UTC stamp>/ (or -LogDir).

    ARM64 is outside this x64 gate: it is run separately by scripts/gate-arm64.ps1
    (see docs/arm64-build-test.md), so no ARM64 step runs and no ARM64 host is
    contacted here.

    -WhatIf is the dry run: it prints every deletion, command, canonical refresh
    and the Linux plan, changes nothing, and exits non-zero when a real run would
    refuse before the first build.

.PARAMETER WhatIf
    Print the plan and the predicted refusals; do not delete, build, test, write
    or refresh anything.

.PARAMETER SkipCanonical
    Run the six rows but do not refresh or check the canonical collections.

.PARAMETER IncludeLinux
    Add the four Linux rows (gcc-debug, clang-debug, sanitize, gcc-release) and
    the Linux canonical refresh. Without it the gate is Windows Debug/Release
    only; the Linux rows remain available for when the full matrix is wanted.

.PARAMETER Batch
    Fast batch gate: Windows Debug plus Linux GCC Debug only, with
    -SkipCanonical implied. Use -IncludeLinux for the full six-row matrix.

.PARAMETER StopRunning
    Pass -StopRunning / --stop-running to the canonical refresh: stop only
    processes running one of the five canonical executables. Without it a locked
    collection is reported and the refresh fails without replacing anything.

.PARAMETER LogDir
    Directory for the gate logs and summary.txt. Default:
    build/gate-x64/<UTC stamp>. It must be on a drive WSL mounts.

.EXAMPLE
    pwsh -File scripts/gate-x64.ps1 -WhatIf

    Prints the six-row plan, the clean-build deletions, the canonical refresh and
    the Linux half's plan without running anything.

.EXAMPLE
    pwsh -File scripts/gate-x64.ps1

    Runs the Windows Debug/Release gate from a clean committed tip and refreshes
    the Windows canonical collections at the end.

.EXAMPLE
    pwsh -File scripts/gate-x64.ps1 -IncludeLinux

    Runs the full six-row x64 gate and refreshes both Windows and Linux canonical
    collections at the end.

.EXAMPLE
    pwsh -File scripts/gate-x64.ps1 -StopRunning

    Also stops processes using the five canonical executables when the final
    refresh needs the collections.
#>
[CmdletBinding()]
param(
    [switch]$WhatIf,
    [switch]$SkipCanonical,
    [switch]$IncludeLinux,
    [switch]$Batch,
    [switch]$StopRunning,
    [string]$LogDir = ''
)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$isWindowsHost = $IsWindows -or $env:OS -eq 'Windows_NT'
if (-not $isWindowsHost) {
throw 'gate-x64: run scripts/gate-x64.sh on a Linux x64 host; scripts/gate-x64.ps1 orchestrates the Windows rows and the WSL Linux rows'
}

if ($Batch -and $IncludeLinux) {
    throw 'gate-x64: -Batch and -IncludeLinux are mutually exclusive; use -Batch for the fast gate or -IncludeLinux for the full matrix'
}
if ($Batch) {
    $IncludeLinux = $true
    $SkipCanonical = $true
}

$script:Root = $root
$script:WindowsPresets = @(if ($Batch) {
    @('windows-msvc-debug')
} else {
    @('windows-msvc-debug', 'windows-msvc-release')
})
$script:LinuxPresets = @(if ($Batch) {
    @('linux-gcc-debug')
} elseif ($IncludeLinux) {
    @('linux-gcc-debug', 'linux-clang-debug', 'linux-sanitize', 'linux-gcc-release')
} else {
    @()
})
$script:AllPresets = $script:WindowsPresets + $script:LinuxPresets
$script:ExpectedRows = @{}
foreach ($preset in $script:AllPresets) { $script:ExpectedRows[$preset] = $null }
$script:RowResults = [ordered]@{}
foreach ($preset in $script:AllPresets) {
    $script:RowResults[$preset] = [pscustomobject]@{
        Name = $preset
        Status = 'not run'
        Count = $null
        Expected = $null
    }
}
$script:State = $null
$script:RunDir = $null
$script:RunDirWsl = $null
$script:PwshExe = $null
$script:WslExe = $null
$script:WslRoot = $null
$script:WslHome = $null
$script:MirrorRoot = $null
$script:Revision = ''
$script:ShortRevision = ''
if (-not $IncludeLinux) {
    $script:CanonicalWindows = if ($SkipCanonical) { 'skipped (-SkipCanonical)' } else { 'not run' }
    $script:CanonicalLinux = 'not run (Windows-only gate; pass -IncludeLinux for the Linux rows)'
} elseif ($SkipCanonical) {
    $script:CanonicalWindows = 'skipped (-SkipCanonical)'
    $script:CanonicalLinux = 'skipped (-SkipCanonical)'
} else {
    $script:CanonicalWindows = 'not run'
    $script:CanonicalLinux = 'not run'
}

function Write-Gate {
    param([string]$Text)
    Write-Host "gate-x64: $Text"
}

function Write-Plan {
    param([string]$Text)
    Write-Host "plan: $Text" -ForegroundColor Cyan
}

function Write-Failure {
    param([string]$Text)
    Write-Host "gate-x64: $Text" -ForegroundColor Red
}

function Format-PathList {
    param([string[]]$Paths, [int]$Limit = 6)
    $preview = @($Paths | Select-Object -First $Limit)
    $text = ($preview -join ', ')
    if ($Paths.Count -gt $preview.Count) { $text += ', ...' }
    return $text
}

# One shell word for the WSL command line: single quotes, and an escaped quote for
# a path that contains one. Every path here is a resolved repository or log path.
function ConvertTo-ShQuote {
    param([string]$Value)
    return "'" + $Value.Replace("'", "'\''") + "'"
}

# The Linux gate builds under /mnt/<drive>/...; a checkout outside a WSL mount has
# no /mnt path for the mirror tool to apply.
function ConvertTo-WslPath {
    param([string]$WindowsPath)
    $full = [System.IO.Path]::GetFullPath($WindowsPath)
    if ($full -notmatch '^([A-Za-z]):\\(.*)$') { return $null }
    $drive = $Matches[1].ToLowerInvariant()
    $rest = $Matches[2].Replace('\', '/')
    return "/mnt/$drive/$rest"
}

function Get-RepoState {
    $headLines = @(& git -C $script:Root rev-parse HEAD 2>$null)
    if ($LASTEXITCODE -ne 0 -or $headLines.Count -eq 0) {
        return [pscustomobject]@{
            Ok = $false
            Error = "git cannot read HEAD in $($script:Root); the gate records a revision and needs a git working tree"
            Head = ''
            Short = ''
            Dirty = @()
        }
    }
    $head = ($headLines -join '').Trim()
    $shortLines = @(& git -C $script:Root rev-parse --short HEAD 2>$null)
    $short = ($shortLines -join '').Trim()
    $statusLines = @(& git -C $script:Root status --porcelain 2>$null)
    if ($LASTEXITCODE -ne 0) {
        return [pscustomobject]@{
            Ok = $false
            Error = "git cannot read the working-tree status in $($script:Root)"
            Head = $head
            Short = $short
            Dirty = @()
        }
    }
    $paths = @()
    foreach ($line in $statusLines) {
        if (-not $line -or $line.Length -lt 4) { continue }
        $path = $line.Substring(3).Trim()
        if ($path -match '^.* -> (.*)$') { $path = $Matches[1] }
        $paths += $path.Trim('"')
    }
    return [pscustomobject]@{
        Ok = $true
        Error = ''
        Head = $head
        Short = $short
        Dirty = @($paths)
    }
}

function Get-TipProblem {
    $state = Get-RepoState
    if (-not $state.Ok) { return $state.Error }
    if ($state.Head -ne $script:Revision) {
        return "HEAD moved from $($script:Revision) to $($state.Head) during the gate"
    }
    if ($state.Dirty.Count -gt 0) {
        return "the working tree changed during the gate ($($state.Dirty.Count) path(s): $(Format-PathList $state.Dirty)); the run is not evidence for a clean tip"
    }
    return ''
}

function Read-RowTable {
    param([string]$Path)
    $sections = @{}
    $current = $null
    foreach ($line in [System.IO.File]::ReadLines($Path)) {
        if ($line -match '^\s*\[([^\]]+)\]\s*$') {
            $current = $Matches[1]
            $sections[$current] = @{}
            continue
        }
        if ($current -and $line -match '^\s*([A-Za-z0-9_]+)\s+(\d+)\s*$') {
            $sections[$current][$Matches[1]] = [int]$Matches[2]
        }
    }
    return $sections
}

function Get-AssertRows {
    param([string]$LogPath, [string]$Preset)
    if (-not (Test-Path -LiteralPath $LogPath -PathType Leaf)) { return $null }
    $pattern = '^assert-rows:\s+' + [regex]::Escape($Preset) +
        '\s+matches scripts/row-counts\.tsv(?:\s+\[[^\]]+\])?\s+\((\d+) rows\)\s*$'
    foreach ($line in [System.IO.File]::ReadLines($LogPath)) {
        if ($line -match $pattern) { return [int]$Matches[1] }
    }
    return $null
}

function Get-LinuxFacts {
    param([string]$LogPath)
    $rows = @{}
    $canonical = $null
    if (-not (Test-Path -LiteralPath $LogPath -PathType Leaf)) {
        return [pscustomobject]@{ Rows = $rows; Canonical = $null }
    }
    foreach ($line in [System.IO.File]::ReadLines($LogPath)) {
        if ($line -match '^gate-x64-row\s+(\S+)\s+(PASS|FAIL)(?:\s+(\d+))?\s*$') {
            $name = $Matches[1]
            $status = $Matches[2]
            $count = $null
            if ($Matches[3]) { $count = [int]$Matches[3] }
            $rows[$name] = [pscustomobject]@{ Status = $status; Count = $count }
        } elseif ($line -match '^gate-x64-canonical linux\s+(PASS|FAIL)\s*$') {
            $canonical = $Matches[1]
        }
    }
    return [pscustomobject]@{ Rows = $rows; Canonical = $canonical }
}

function Invoke-NativeLogged {
    param(
        [string]$FilePath,
        [string[]]$Arguments,
        [string]$LogPath,
        [string]$Label
    )
    Write-Gate "run $Label"
    Write-Gate "  $FilePath $($Arguments -join ' ')"
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $LogPath) | Out-Null
    if (Test-Path -LiteralPath $LogPath) { Remove-Item -LiteralPath $LogPath -Force }
    & $FilePath @Arguments *>&1 | Tee-Object -FilePath $LogPath | ForEach-Object { Write-Host $_ }
    $code = $LASTEXITCODE
    Write-Gate "exit $code (log $LogPath)"
    return $code
}

function Write-PlanOutput {
    Write-Host ''
    $planScope = if ($Batch) { 'batch: Windows Debug + Linux GCC Debug (canonical skipped)' }
                 elseif ($IncludeLinux) { 'Windows + WSL Linux (full matrix)' }
                 else { 'Windows only; pass -IncludeLinux for the four Linux rows' }
    Write-Plan "== x64 gate plan ($planScope; ARM64 handled separately)"
    $head = if ($script:State) { $script:State.Head } else { '' }
    $short = if ($script:State) { $script:State.Short } else { '' }
    Write-Plan "revision: $head ($short)"
    Write-Plan "logs: $($script:RunDir)"
    Write-Plan 'clean build trees (deleted before the rows that use them):'
    foreach ($preset in $script:WindowsPresets) {
        Write-Plan "  delete (if present): $(Join-Path $script:Root "build/$preset")"
    }
    if ($IncludeLinux -and $script:WslRoot) {
        $mirror = if ($script:MirrorRoot) { $script:MirrorRoot } else { '~/mirrors/kr' }
        Write-Plan "  WSL: refresh the ext4 mirror at $mirror and delete the selected Linux build trees (see the Linux plan above)"
    }
    Write-Plan 'Windows rows (one at a time: doctor, configure, build, full suite, row-count assertion):'
    foreach ($preset in $script:WindowsPresets) {
        Write-Plan "  pwsh -NoProfile -File scripts/gate-windows.ps1 -Preset $preset -SkipCollect"
    }
    if ($IncludeLinux) {
        Write-Plan 'Linux rows (one at a time, from the ext4 mirror; detailed in the Linux plan above):'
        foreach ($preset in $script:LinuxPresets) {
            Write-Plan "  in the mirror: bash scripts/gate-linux.sh --preset $preset --no-collect"
        }
    }
    if ($script:SkipCanonical) {
        Write-Plan 'canonical refresh: skipped (-SkipCanonical)'
    } else {
        $rowWord = if ($IncludeLinux) { 'all rows' } else { 'both Windows rows' }
        Write-Plan "canonical refresh (only after $rowWord pass at the same clean revision):"
        $extra = if ($StopRunning) { ' -StopRunning' } else { '' }
        foreach ($pair in @(@('Debug', 'windows-msvc-debug'), @('Release', 'windows-msvc-release'))) {
            $config = $pair[0]
            $preset = $pair[1]
            Write-Plan "  pwsh -NoProfile -File scripts/refresh-canonical-bins.ps1 -Configuration $config -SkipBuild -BuildDir build/$preset -Revision $head$extra"
        }
        Write-Plan "  pwsh -NoProfile -File scripts/refresh-canonical-bins.ps1 -Check -Configuration Debug,Release -Revision $head"
        if ($IncludeLinux) {
            $extraSh = if ($StopRunning) { ' --stop-running' } else { '' }
            foreach ($pair in @(@('Debug', 'linux-gcc-debug'), @('Release', 'linux-gcc-release'))) {
                $config = $pair[0]
                $sub = $pair[1]
                Write-Plan "  in the mirror: bash scripts/refresh-canonical-bins.sh --configuration $config --skip-build --build-dir build/$sub --revision $head$extraSh"
            }
            Write-Plan "  in the mirror: bash scripts/refresh-canonical-bins.sh --check --configuration Debug,Release --revision $head"
        }
    }
    $defaultRows = if ($script:ExpectedRows['windows-msvc-debug']) { $script:ExpectedRows['windows-msvc-debug'] } else { '?' }
    $linuxRows = if ($script:ExpectedRows['linux-gcc-debug']) { $script:ExpectedRows['linux-gcc-debug'] } else { '?' }
    $sanitizeRows = if ($script:ExpectedRows['linux-sanitize']) { $script:ExpectedRows['linux-sanitize'] } else { '?' }
    if ($IncludeLinux) {
        Write-Plan "row-count assertions: Windows $defaultRows rows for [default], Linux x64 $linuxRows rows for [linux], $sanitizeRows rows for [sanitize] in scripts/row-counts.tsv"
    } else {
        Write-Plan "row-count assertions: Windows $defaultRows rows for [default] in scripts/row-counts.tsv (Linux rows and sanitizer are checked when -IncludeLinux runs)"
    }
    Write-Plan 'ARM64: outside this x64 gate (use scripts/gate-arm64.ps1; see docs/arm64-build-test.md)'
}

function Write-Summary {
    param([string]$Outcome, [string]$Reason = '')
    $lines = New-Object System.Collections.Generic.List[string]
    $lines.Add("gate-x64: $Outcome")
    if ($script:State -and $script:State.Head) {
        $lines.Add("revision: $($script:State.Head) ($($script:State.Short))")
    }
    if ($script:RunDir) { $lines.Add("logs: $($script:RunDir)") }
    $lines.Add('')
    $lines.Add(('{0,-26} {1,-9} {2}' -f 'row', 'result', 'rows'))
    foreach ($name in $script:AllPresets) {
        $row = $script:RowResults[$name]
        $count = if ($null -ne $row.Count) { "$($row.Count)/$($row.Expected)" } else { '' }
        $lines.Add(('{0,-26} {1,-9} {2}' -f $name, $row.Status, $count))
    }
    $lines.Add(('{0,-26} {1}' -f 'canonical Windows', $script:CanonicalWindows))
    $lines.Add(('{0,-26} {1}' -f 'canonical Linux (mirror)', $script:CanonicalLinux))
        $lines.Add(('{0,-26} {1}' -f 'ARM64', 'outside x64 gate (see docs/arm64-build-test.md)'))
    if ($Reason) {
        $lines.Add('')
        $lines.Add("reason: $Reason")
    }
    foreach ($line in $lines) { Write-Host $line }
    if ($script:RunDir -and (Test-Path -LiteralPath $script:RunDir -PathType Container)) {
        try {
            Set-Content -LiteralPath (Join-Path $script:RunDir 'summary.txt') -Value ($lines -join "`n") -Encoding utf8
        } catch {
            Write-Warning "gate-x64: could not write summary.txt: $($_.Exception.Message)"
        }
    }
}

function Stop-Gate {
    param([string]$Reason)
    $allRowsPass = @($script:AllPresets | Where-Object { $script:RowResults[$_].Status -ne 'PASS' }).Count -eq 0
    $notRunText = if ($allRowsPass) { 'not run (stopped before refresh)' } else { 'not run (rows incomplete)' }
    if ($script:CanonicalWindows -eq 'not run') { $script:CanonicalWindows = $notRunText }
    if ($script:CanonicalLinux -eq 'not run') { $script:CanonicalLinux = $notRunText }
    Write-Summary -Outcome 'FAIL' -Reason $Reason
    exit 1
}

Push-Location $root
try {
    $problems = New-Object System.Collections.Generic.List[string]

    # ---- preflight (read-only) ------------------------------------------------
    Write-Gate '== preflight'
    $state = [pscustomobject]@{ Ok = $false; Error = ''; Head = ''; Short = ''; Dirty = @() }
    $git = Get-Command git -ErrorAction SilentlyContinue
    if (-not $git) {
        $problems.Add('git is not on PATH; the gate records the revision and requires a clean tree')
    } else {
        $state = Get-RepoState
        if (-not $state.Ok) {
            $problems.Add($state.Error)
        } elseif ($state.Dirty.Count -gt 0) {
            $problems.Add("the working tree is not clean ($($state.Dirty.Count) path(s): $(Format-PathList $state.Dirty)). Commit or stash first: a clean gate is evidence for a committed revision, not for uncommitted work")
        }
    }
    $script:State = $state
    $script:Revision = $state.Head
    $script:ShortRevision = $state.Short

    $pwshCommand = Get-Command pwsh -ErrorAction SilentlyContinue
    if (-not $pwshCommand) {
        $problems.Add('pwsh is not on PATH; scripts/gate-windows.ps1 and the canonical refresh are PowerShell scripts')
    } else {
        $script:PwshExe = $pwshCommand.Source
    }
    foreach ($tool in @('cmake', 'ctest')) {
        if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) {
            $problems.Add("$tool is not on PATH; start Developer PowerShell for VS 18 and run this again")
        }
    }
    $requiredScripts = @(
        'scripts/gate-windows.ps1',
        'scripts/gate-x64.sh',
        'scripts/gate-linux.sh',
        'scripts/kr-mirror.sh',
        'scripts/assert-rows.sh',
        'scripts/refresh-canonical-bins.ps1',
        'scripts/refresh-canonical-bins.sh',
        'scripts/doctor.ps1',
        'scripts/row-counts.tsv'
    )
    foreach ($relative in $requiredScripts) {
        if (-not (Test-Path -LiteralPath (Join-Path $root $relative) -PathType Leaf)) {
            $problems.Add("$relative is missing from $root")
        }
    }

    $tablePath = Join-Path $root 'scripts/row-counts.tsv'
    if (Test-Path -LiteralPath $tablePath -PathType Leaf) {
        $table = Read-RowTable $tablePath
        $defaultTotal = $null
        $linuxTotal = $null
        $sanitizeTotal = $null
        if ($table.ContainsKey('default') -and $table['default'].ContainsKey('total')) {
            $defaultTotal = [int]$table['default']['total']
        }
        if ($table.ContainsKey('linux') -and $table['linux'].ContainsKey('total')) {
            $linuxTotal = [int]$table['linux']['total']
        }
        if ($table.ContainsKey('sanitize') -and $table['sanitize'].ContainsKey('total')) {
            $sanitizeTotal = [int]$table['sanitize']['total']
        }
        if ($null -eq $defaultTotal) {
            $problems.Add('scripts/row-counts.tsv has no [default] total; the row-count assertion cannot run')
        }
        if ($null -eq $linuxTotal) {
            $linuxTotal = $defaultTotal
        }
        if ($null -eq $sanitizeTotal) {
            $problems.Add('scripts/row-counts.tsv has no [sanitize] total; the row-count assertion cannot run')
        }
        foreach ($preset in @('windows-msvc-debug', 'windows-msvc-release')) {
            if ($null -ne $defaultTotal) { $script:ExpectedRows[$preset] = $defaultTotal }
        }
        foreach ($preset in @('linux-gcc-debug', 'linux-clang-debug', 'linux-gcc-release')) {
            if ($null -ne $linuxTotal) { $script:ExpectedRows[$preset] = $linuxTotal }
        }
        if ($null -ne $sanitizeTotal) { $script:ExpectedRows['linux-sanitize'] = $sanitizeTotal }
        foreach ($preset in $script:AllPresets) {
            $script:RowResults[$preset].Expected = $script:ExpectedRows[$preset]
        }
    }

    $doctor = Join-Path $root 'scripts/doctor.ps1'
    if ($script:PwshExe -and (Test-Path -LiteralPath $doctor -PathType Leaf)) {
        Write-Gate '== doctor (Windows)'
        & $script:PwshExe -NoProfile -File $doctor
        if ($LASTEXITCODE -ne 0) {
            $problems.Add('scripts/doctor.ps1 failed; fix the missing tool and re-run')
        }
    }

    if ($IncludeLinux) {
    $wslCommand = Get-Command wsl.exe -ErrorAction SilentlyContinue
    if (-not $wslCommand) {
        $problems.Add('wsl.exe is not on PATH; the Linux x64 rows run in WSL')
    } else {
        $script:WslExe = $wslCommand.Source
        $wslRoot = ConvertTo-WslPath $root
        if (-not $wslRoot) {
            $problems.Add("the repository at $root is not on a drive WSL mounts; the Linux rows need the /mnt/<drive> path of this checkout")
        } else {
            $script:WslRoot = $wslRoot
            $homeLines = @(& $script:WslExe -e bash -c 'printf "%s" "$HOME"' 2>&1)
            $homeCode = $LASTEXITCODE
            $wslHome = ($homeLines -join '').Trim()
            if ($homeCode -ne 0 -or $wslHome -notmatch '^/') {
                $last = @($homeLines | ForEach-Object { "$_".Trim() } | Where-Object { $_ } | Select-Object -Last 1)
                $problems.Add("WSL is not usable ('wsl.exe -e bash -c ...' exited $homeCode): $last")
            } else {
                $script:WslHome = $wslHome
                $script:MirrorRoot = "$wslHome/mirrors/kr"
            }
        }
    }
    }

    $stamp = [DateTime]::UtcNow.ToString('yyyyMMddTHHmmssZ')
    $script:RunDir = if ($LogDir) { [System.IO.Path]::GetFullPath($LogDir) } else { Join-Path $root "build/gate-x64/$stamp" }
    if ($IncludeLinux) {
        $script:RunDirWsl = ConvertTo-WslPath $script:RunDir
        if (-not $script:RunDirWsl) {
            $problems.Add("the log directory $($script:RunDir) is not on a drive WSL mounts; pass -LogDir on a local drive")
        }
    }

    # The Linux half's own plan is read-only and is the Linux preflight: it checks
    # the mirror tool, the Linux host tools, its scripts and the clean tip.
    $runLinuxPlan = $false
    if ($IncludeLinux -and $script:WslExe -and $script:WslRoot -and $script:WslHome -and $script:State.Head) {
        $runLinuxPlan = $true
    }
    if ($runLinuxPlan -and $WhatIf) {
        $planArgs = @('--plan', '--revision', $script:State.Head)
        if ($script:RunDirWsl) { $planArgs += @('--log-dir', $script:RunDirWsl) }
        if ($Batch) { $planArgs += '--batch' }
        if ($SkipCanonical) { $planArgs += '--skip-canonical' }
        if ($StopRunning) { $planArgs += '--stop-running' }
        $planCommand = "cd $(ConvertTo-ShQuote $script:WslRoot) && bash scripts/gate-x64.sh " +
            (($planArgs | ForEach-Object { ConvertTo-ShQuote $_ }) -join ' ')
        $planWslArgs = @('-e', 'bash', '-c', $planCommand)
        Write-Plan "run wsl.exe $($planWslArgs -join ' ')"
        & $script:WslExe @planWslArgs
        $planCode = $LASTEXITCODE
        if ($planCode -ne 0) {
            $problems.Add('the Linux half would refuse preflight; see its plan output above')
        }
    } elseif ($runLinuxPlan -and $problems.Count -eq 0) {
        $runDirReady = $true
        if (-not (Test-Path -LiteralPath $script:RunDir -PathType Container)) {
            try {
                New-Item -ItemType Directory -Path $script:RunDir -Force | Out-Null
            } catch {
                $problems.Add("cannot create the log directory $($script:RunDir): $($_.Exception.Message)")
                $runDirReady = $false
            }
        }
        if ($runDirReady) {
            $planArgs = @('--plan', '--revision', $script:State.Head)
            if ($script:RunDirWsl) { $planArgs += @('--log-dir', $script:RunDirWsl) }
            if ($Batch) { $planArgs += '--batch' }
            if ($SkipCanonical) { $planArgs += '--skip-canonical' }
            if ($StopRunning) { $planArgs += '--stop-running' }
            $planCommand = "cd $(ConvertTo-ShQuote $script:WslRoot) && bash scripts/gate-x64.sh " +
                (($planArgs | ForEach-Object { ConvertTo-ShQuote $_ }) -join ' ')
            $planWslArgs = @('-e', 'bash', '-c', $planCommand)
            $planCode = Invoke-NativeLogged -FilePath $script:WslExe -Arguments $planWslArgs `
                -LogPath (Join-Path $script:RunDir 'linux-plan.log') -Label 'Linux half preflight plan'
            if ($planCode -ne 0) {
                $problems.Add('the Linux half would refuse preflight; see its plan output above')
            }
        }
    }

    if ($WhatIf) {
        Write-PlanOutput
        Write-Host ''
        if ($problems.Count -gt 0) {
            foreach ($problem in $problems) {
                Write-Host "gate-x64: REFUSED: $problem" -ForegroundColor Red
            }
            Write-Host 'gate-x64: plan: a real run would refuse before the first build; nothing was built, deleted, tested or written.' -ForegroundColor Yellow
            exit 1
        }
        Write-Host 'gate-x64: plan: preflight clean; nothing was built, deleted, tested or written.' -ForegroundColor Cyan
        exit 0
    }

    if ($problems.Count -gt 0) {
        foreach ($problem in $problems) {
            Write-Host "gate-x64: REFUSED: $problem" -ForegroundColor Red
        }
        Stop-Gate 'preflight refused; nothing was built, deleted, tested or written'
    }

    Write-Gate "revision $($script:State.Head) ($($script:State.Short))"
    Write-Gate "logs $($script:RunDir)"

    # ---- clean Windows build trees -------------------------------------------
    Write-Host ''
    Write-Gate '== clean Windows build trees'
    $buildRoot = [System.IO.Path]::GetFullPath((Join-Path $root 'build'))
    foreach ($preset in $script:WindowsPresets) {
        $path = [System.IO.Path]::GetFullPath((Join-Path $root "build/$preset"))
        if (-not $path.StartsWith($buildRoot + [System.IO.Path]::DirectorySeparatorChar, [System.StringComparison]::OrdinalIgnoreCase)) {
            Stop-Gate "refusing to delete '$path': it is not under $buildRoot"
        }
        if ((Split-Path $path -Leaf) -ne $preset) {
            Stop-Gate "refusing to delete '$path': the leaf is not '$preset'"
        }
        if (Test-Path -LiteralPath $path) {
            if (-not (Test-Path -LiteralPath $path -PathType Container)) {
                Stop-Gate "refusing to delete '$path': it is not a directory"
            }
            Write-Gate "delete $path"
            try {
                Remove-Item -LiteralPath $path -Recurse -Force
            } catch {
                Stop-Gate "could not delete '$path': $($_.Exception.Message)"
            }
        } else {
            Write-Gate "$path absent (already clean)"
        }
    }

    # ---- Windows rows ---------------------------------------------------------
    $gateWindows = Join-Path $root 'scripts/gate-windows.ps1'
    foreach ($preset in $script:WindowsPresets) {
        Write-Host ''
        Write-Gate "== row $preset"
        $log = Join-Path $script:RunDir "$preset.log"
        $code = Invoke-NativeLogged -FilePath $script:PwshExe `
            -Arguments @('-NoProfile', '-File', $gateWindows, '-Preset', $preset, '-SkipCollect') `
            -LogPath $log -Label "row $preset (Windows)"
        if ($code -ne 0) {
            $script:RowResults[$preset].Status = 'FAIL'
            Write-Failure "row $preset failed (exit $code); last log lines:"
            foreach ($line in @(Get-Content -LiteralPath $log -Tail 25 -ErrorAction SilentlyContinue)) {
                Write-Host "  $line"
            }
            Stop-Gate "$preset failed (exit $code); see $log"
        }
        $rows = Get-AssertRows -LogPath $log -Preset $preset
        if ($null -eq $rows) {
            $script:RowResults[$preset].Status = 'FAIL'
            Stop-Gate "$preset exited 0 but its row-count assertion was not observed in $log"
        }
        $expected = $script:ExpectedRows[$preset]
        if ($null -ne $expected -and $rows -ne $expected) {
            $script:RowResults[$preset].Status = 'FAIL'
            $script:RowResults[$preset].Count = $rows
            Stop-Gate "$preset asserted $rows rows but scripts/row-counts.tsv expects $expected"
        }
        $script:RowResults[$preset].Status = 'PASS'
        $script:RowResults[$preset].Count = $rows
        $script:RowResults[$preset].Expected = $expected
        Write-Gate "row $preset PASS ($rows rows; log $log)"
        $tipProblem = Get-TipProblem
        if ($tipProblem) { Stop-Gate "after ${preset}: $tipProblem" }
    }

    # ---- Linux rows (WSL, ext4 mirror) and the mirror canonical refresh ------
    if ($IncludeLinux) {
    Write-Host ''
    Write-Gate '== Linux x64 rows (WSL, ext4 mirror) and mirror canonical refresh'
    $linuxLog = Join-Path $script:RunDir 'linux.log'
    $linuxArgs = @('--revision', $script:State.Head, '--log-dir', $script:RunDirWsl)
    if ($Batch) { $linuxArgs += '--batch' }
    if ($SkipCanonical) { $linuxArgs += '--skip-canonical' }
    if ($StopRunning) { $linuxArgs += '--stop-running' }
    $linuxCommand = "cd $(ConvertTo-ShQuote $script:WslRoot) && bash scripts/gate-x64.sh " +
        (($linuxArgs | ForEach-Object { ConvertTo-ShQuote $_ }) -join ' ')
    $linuxCode = Invoke-NativeLogged -FilePath $script:WslExe `
        -Arguments @('-e', 'bash', '-c', $linuxCommand) `
        -LogPath $linuxLog -Label 'Linux x64 rows (scripts/gate-x64.sh)'
    $linuxFacts = Get-LinuxFacts -LogPath $linuxLog
    foreach ($preset in $script:LinuxPresets) {
        $fact = $linuxFacts.Rows[$preset]
        if ($null -eq $fact) { continue }
        if ($fact.Status -eq 'PASS') {
            $script:RowResults[$preset].Status = 'PASS'
            $script:RowResults[$preset].Count = $fact.Count
        } else {
            $script:RowResults[$preset].Status = 'FAIL'
            if ($null -ne $fact.Count) { $script:RowResults[$preset].Count = $fact.Count }
        }
    }

    if ($linuxCode -ne 0) {
        if ($linuxFacts.Canonical) { $script:CanonicalLinux = $linuxFacts.Canonical }
        Write-Failure "Linux half failed (exit $linuxCode); last log lines:"
        foreach ($line in @(Get-Content -LiteralPath $linuxLog -Tail 30 -ErrorAction SilentlyContinue)) {
            Write-Host "  $line"
        }
        Stop-Gate "the Linux half failed (exit $linuxCode); see $linuxLog"
    }

    foreach ($preset in $script:LinuxPresets) {
        $fact = $linuxFacts.Rows[$preset]
        $expected = $script:ExpectedRows[$preset]
        if ($null -eq $fact -or $fact.Status -ne 'PASS' -or $null -eq $fact.Count) {
            $script:RowResults[$preset].Status = 'FAIL'
            Stop-Gate "the Linux half exited 0 but did not report a PASS row count for $preset; see $linuxLog"
        }
        if ($null -ne $expected -and $fact.Count -ne $expected) {
            $script:RowResults[$preset].Status = 'FAIL'
            $script:RowResults[$preset].Count = $fact.Count
            Stop-Gate "$preset asserted $($fact.Count) rows but scripts/row-counts.tsv expects $expected"
        }
        $script:RowResults[$preset].Status = 'PASS'
        $script:RowResults[$preset].Count = $fact.Count
        $script:RowResults[$preset].Expected = $expected
    }
    if (-not $SkipCanonical) {
        if ($linuxFacts.Canonical -ne 'PASS') {
            Stop-Gate "the Linux half exited 0 but its mirror canonical refresh/check did not report PASS; see $linuxLog"
        }
        $script:CanonicalLinux = "PASS (mirror bin, bin/debug at $($script:State.Short))"
    }
    $tipProblem = Get-TipProblem
    if ($tipProblem) { Stop-Gate "after the Linux rows: $tipProblem" }
    } else {
        Write-Gate 'Linux rows deferred (Windows-only gate; pass -IncludeLinux to run the four Linux rows)'
    }

    # ---- canonical Windows collections (only after every row is green) ------
    if ($SkipCanonical) {
        Write-Gate 'canonical refresh skipped (-SkipCanonical)'
    } else {
        $tipProblem = Get-TipProblem
        if ($tipProblem) { Stop-Gate "before the canonical refresh: $tipProblem" }
        Write-Host ''
        Write-Gate '== canonical Windows collections'
        $refreshPs1 = Join-Path $root 'scripts/refresh-canonical-bins.ps1'
        foreach ($pair in @(
            [pscustomobject]@{ Config = 'Debug'; Preset = 'windows-msvc-debug' },
            [pscustomobject]@{ Config = 'Release'; Preset = 'windows-msvc-release' }
        )) {
            $log = Join-Path $script:RunDir "canonical-windows-$($pair.Config).log"
            $refreshArgs = @(
                '-NoProfile', '-File', $refreshPs1,
                '-Configuration', $pair.Config,
                '-SkipBuild', '-BuildDir', "build/$($pair.Preset)",
                '-Revision', $script:State.Head
            )
            if ($StopRunning) { $refreshArgs += '-StopRunning' }
            $code = Invoke-NativeLogged -FilePath $script:PwshExe -Arguments $refreshArgs `
                -LogPath $log -Label "canonical Windows $($pair.Config)"
            if ($code -ne 0) {
                $script:CanonicalWindows = 'FAIL'
                Write-Failure "canonical Windows $($pair.Config) refresh failed (exit $code); last log lines:"
                foreach ($line in @(Get-Content -LiteralPath $log -Tail 25 -ErrorAction SilentlyContinue)) {
                    Write-Host "  $line"
                }
                Stop-Gate "canonical Windows $($pair.Config) refresh failed (exit $code); see $log"
            }
        }
        $checkLog = Join-Path $script:RunDir 'canonical-windows-check.log'
        $checkCode = Invoke-NativeLogged -FilePath $script:PwshExe `
            -Arguments @('-NoProfile', '-File', $refreshPs1, '-Check', '-Configuration', 'Debug,Release', '-Revision', $script:State.Head) `
            -LogPath $checkLog -Label 'canonical Windows check'
        if ($checkCode -ne 0) {
            $script:CanonicalWindows = 'FAIL'
            Write-Failure "canonical Windows check failed (exit $checkCode); last log lines:"
            foreach ($line in @(Get-Content -LiteralPath $checkLog -Tail 25 -ErrorAction SilentlyContinue)) {
                Write-Host "  $line"
            }
            Stop-Gate "canonical Windows check failed (exit $checkCode); see $checkLog"
        }
        $script:CanonicalWindows = "PASS (bin, bin/debug at $($script:State.Short))"
        Write-Gate "canonical Windows PASS (bin, bin/debug at $($script:State.Short))"
    }

    $tipProblem = Get-TipProblem
    if ($tipProblem) { Stop-Gate "after the canonical refresh: $tipProblem" }

    Write-Host ''
    Write-Summary -Outcome 'PASS'
    exit 0
}
finally {
    Pop-Location
}
