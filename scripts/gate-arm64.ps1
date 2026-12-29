#!/usr/bin/env pwsh
<#
.SYNOPSIS
    Run the merged tree's ARM64 gate on the Raspberry Pi builders.

.DESCRIPTION
    Runs the Linux presets at one pushed SHA on each selected host through
    scripts/gate-linux.sh and writes per-host logs and a summary under
    build/gate-arm64/<short-sha>/.

    Routine mode (default) uses a persistent `~/repos/kr-arm64-routine`
    worktree on each host so ignored build trees stay incremental across runs,
    and enables ccache when it is installed. It runs:
      * bitwhiz:  linux-sanitize --exclude-label "extended|arm64-extended"
      * bitsplit: linux-gcc-debug, linux-clang-debug
    Routine sanitize is the representative ARM64 smoke set: it excludes the
    x64-measured `extended` rows and the ARM64-measured `arm64-extended` rows
    listed in scripts/arm64-extended-tests.txt, while a small named set of
    representative slow kr232/kr216 rows stays in the run. -Full runs all four
    presets in fresh disposable worktrees with no label exclusion (full
    sanitize), as the nightly/milestone clean ARM64 gate.

    Default (split) mode, Carnation site (the current location):
      * bitwhiz:  sanitizer
      * bitsplit: gcc/clang debug (+ gcc-release only with -Full)

    The Surprise, AZ site has the equivalent pair bitsmack/bitscratch on a
    separate network. Pass -Site surprise to select that pair with the same
    role split: bitsmack runs linux-sanitize and bitscratch runs the other
    three presets. The two sites are not on the same network; a session may
    need to be at Surprise or otherwise have a route to that network.

    -Mode single -SingleHost bitwhiz|bitsplit runs the routine presets
    sequentially on one host; -Mode single -Full runs all four.

    The hosts must be reachable through the SSH aliases `bitwhiz` and
    `bitsplit` (Carnation) or `bitsmack` and `bitscratch` (Surprise), and each
    must already have a `~/repos/kr` checkout with an `origin` remote. The
    checkout's branch/working tree is left alone; every run uses a separate
    worktree. Routine worktrees are reused; -Full creates a clean temporary one.

.PARAMETER Revision
    Commit to test. Default origin/main (fetched locally unless -SkipFetch).
    It must be pushed to origin because each Pi fetches it independently.

.PARAMETER Mode
    split (default) for the two-host arrangement, single for one host.

.PARAMETER Full
    Run the full four-preset clean ARM64 matrix (fresh worktrees, full
    sanitizer including every extended row). Without it the routine fast gate
    reuses persistent worktrees and runs the representative sanitize smoke set
    (excludes extended|arm64-extended) in linux-sanitize.

.PARAMETER Site
    Physical site pair: carnation (default; bitwhiz/bitsplit) or surprise
    (bitsmack/bitscratch). The sites are on separate networks. This selects
    the pair used by -Mode split; -Mode single uses -SingleHost explicitly.

.PARAMETER SingleHost
    Host to use with -Mode single: bitwhiz, bitsplit, bitsmack, or bitscratch.

.PARAMETER EvidenceDir
    Local log directory. Default build/gate-arm64/<short-sha>.

.PARAMETER KeepWorktrees
    Do not remove the remote worktrees. Intended only for debugging a failed
    row; remove them manually afterwards.

.PARAMETER SkipFetch
    Do not fetch origin locally before resolving Revision.

.PARAMETER PlanOnly
    Print the resolved SHA, hosts, presets, worktree names and evidence path;
    do not contact SSH or write anything.

.EXAMPLE
    pwsh -File scripts/gate-arm64.ps1 -PlanOnly -Revision origin/main

.EXAMPLE
    pwsh -File scripts/gate-arm64.ps1 -Revision origin/main

.EXAMPLE
    pwsh -File scripts/gate-arm64.ps1 -Site surprise -Revision origin/main

.EXAMPLE
    pwsh -File scripts/gate-arm64.ps1 -Mode single -SingleHost bitsplit
#>
[CmdletBinding()]
param(
    [string]$Revision = 'origin/main',
    [ValidateSet('split', 'single')]
    [string]$Mode = 'split',
    [ValidateSet('carnation', 'surprise')]
    [string]$Site = 'carnation',
    [ValidateSet('bitwhiz', 'bitsplit', 'bitsmack', 'bitscratch')]
    [string]$SingleHost = 'bitwhiz',
    [string]$EvidenceDir = '',
    [switch]$KeepWorktrees,
    [switch]$SkipFetch,
    [switch]$PlanOnly,
    [switch]$Full
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path

function Stop-Gate([string]$message) {
    Write-Host "gate-arm64: FAIL: $message"
    exit 1
}

if (-not $SkipFetch -and -not $PlanOnly) {
    & git -C $repoRoot fetch --quiet origin
    if ($LASTEXITCODE -ne 0) {
        Stop-Gate "git fetch origin failed; run without -SkipFetch or fetch manually"
    }
}

$shaText = & git -C $repoRoot rev-parse --verify "$Revision^{commit}" 2>$null
$revExit = $LASTEXITCODE
$sha = @($shaText | Select-Object -First 1)[0]
if ($revExit -ne 0 -or [string]::IsNullOrWhiteSpace($sha)) {
    Stop-Gate "cannot resolve revision '$Revision' to a commit"
}
$sha = $sha.Trim()
if ($sha -notmatch '^[0-9a-f]{40}$') {
    Stop-Gate "resolved revision is not a full SHA: $sha"
}
$short = $sha.Substring(0, 7)
$stamp = (Get-Date).ToUniversalTime().ToString('yyyyMMddTHHmmssZ')
$runId = "$stamp-$PID"

if ([string]::IsNullOrWhiteSpace($EvidenceDir)) {
    $EvidenceDir = Join-Path $repoRoot "build/gate-arm64/$short"
} elseif (-not [System.IO.Path]::IsPathRooted($EvidenceDir)) {
    $EvidenceDir = Join-Path $repoRoot $EvidenceDir
}

$allPresets = @('linux-gcc-debug', 'linux-clang-debug', 'linux-gcc-release', 'linux-sanitize')
if ($Mode -eq 'single') {
    $presets = if ($Full) {
        $allPresets
    } else {
        @('linux-gcc-debug', 'linux-clang-debug', 'linux-sanitize')
    }
    $specs = @([pscustomobject]@{
        Host = $SingleHost
        Presets = $presets
    })
} else {
    if ($Site -eq 'surprise') {
        $sanitizeHost = 'bitsmack'
        $otherHost = 'bitscratch'
    } else {
        $sanitizeHost = 'bitwhiz'
        $otherHost = 'bitsplit'
    }
    if ($Full) {
        $specs = @(
            [pscustomobject]@{
                Host = $sanitizeHost
                Presets = @('linux-sanitize')
            },
            [pscustomobject]@{
                Host = $otherHost
                Presets = @('linux-gcc-debug', 'linux-clang-debug', 'linux-gcc-release')
            }
        )
    } else {
        $specs = @(
            [pscustomobject]@{
                Host = $sanitizeHost
                Presets = @('linux-sanitize')
            },
            [pscustomobject]@{
                Host = $otherHost
                Presets = @('linux-gcc-debug', 'linux-clang-debug')
            }
        )
    }
}

$persistent = -not $Full
$quickSanitize = if ($Full) { '0' } else { '1' }
$workName = if ($persistent) { 'kr-arm64-routine' } else { "kr-arm64-gate-$short-$runId" }
$profile = if ($Full) { 'full' } else { 'routine' }
Write-Host "gate-arm64: revision $sha ($short), site $Site, mode $Mode, profile $profile, run $runId"
foreach ($spec in $specs) {
    Write-Host "  $($spec.Host): $($spec.Presets -join ', ')  log=$(Join-Path $EvidenceDir "$($spec.Host).log")  worktree=~/repos/$workName"
}
if (-not $Full) {
    Write-Host '  routine linux-sanitize label filter: --exclude-label "extended|arm64-extended" (ARM64 list: scripts/arm64-extended-tests.txt)'
}
Write-Host "  evidence: $EvidenceDir"
if ($PlanOnly) {
    Write-Host 'gate-arm64: plan only; no SSH contacted, no files written'
    exit 0
}

if ($KeepWorktrees -and $Full) {
    Write-Host 'gate-arm64: -KeepWorktrees set; remote worktrees will remain for inspection'
}

New-Item -ItemType Directory -Force -Path $EvidenceDir | Out-Null

$remoteTemplate = @'
#!/bin/bash
set -u
main="$HOME/repos/kr"
work="$HOME/repos/@@WORKNAME@@"
cleanup_enabled=@@CLEANUP@@
reuse_enabled=@@REUSE@@
quick_sanitize=@@QUICK_SANITIZE@@
created=0
cleanup() {
    rc=$?
    if [ "$cleanup_enabled" = "1" ] && [ "$created" = "1" ] && [ -d "$work" ]; then
        cd "$main" 2>/dev/null || true
        git -C "$main" worktree remove --force "$work" >/dev/null 2>&1 || rm -rf -- "$work"
        git -C "$main" worktree prune >/dev/null 2>&1 || true
    fi
    exit "$rc"
}
trap cleanup EXIT HUP INT TERM

echo "ARM64-GATE host=@@HOST@@ sha=@@SHA@@"
if [ ! -e "$main/.git" ]; then
    echo "gate-arm64: main checkout not found at $main"
    echo "ARM64-HOST-EXIT host=@@HOST@@ code=2"
    exit 2
fi
git -C "$main" worktree prune >/dev/null 2>&1 || true
echo "gate-arm64: fetching origin in $main"
if ! git -C "$main" fetch --quiet origin; then
    echo "gate-arm64: git fetch origin failed in $main"
    echo "ARM64-HOST-EXIT host=@@HOST@@ code=2"
    exit 2
fi
if ! git -C "$main" cat-file -e "@@SHA@@^{commit}" 2>/dev/null; then
    if ! git -C "$main" fetch --quiet origin "@@SHA@@"; then
        echo "gate-arm64: revision @@SHA@@ is not fetchable from origin"
        echo "ARM64-HOST-EXIT host=@@HOST@@ code=2"
        exit 2
    fi
fi
if ! git -C "$main" cat-file -e "@@SHA@@^{commit}" 2>/dev/null; then
    echo "gate-arm64: revision @@SHA@@ is missing from the local object store"
    echo "ARM64-HOST-EXIT host=@@HOST@@ code=2"
    exit 2
fi
if [ -e "$work" ]; then
    if [ "$reuse_enabled" != "1" ] || ! git -C "$work" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
        echo "gate-arm64: worktree path already exists: $work"
        echo "ARM64-HOST-EXIT host=@@HOST@@ code=2"
        exit 2
    fi
    echo "gate-arm64: reusing persistent worktree $work"
    if ! git -C "$work" checkout --quiet --detach --force "@@SHA@@"; then
        echo "gate-arm64: could not update persistent worktree $work"
        echo "ARM64-HOST-EXIT host=@@HOST@@ code=2"
        exit 2
    fi
    git -C "$work" clean -ffdq >/dev/null 2>&1 || true
else
    if ! git -C "$main" worktree add --detach "$work" "@@SHA@@" >/dev/null; then
        echo "gate-arm64: could not create worktree $work"
        echo "ARM64-HOST-EXIT host=@@HOST@@ code=2"
        exit 2
    fi
    created=1
fi
cd "$work" || {
    echo "gate-arm64: could not enter $work"
    echo "ARM64-HOST-EXIT host=@@HOST@@ code=2"
    exit 2
}
echo "gate-arm64: worktree $work"

ccache_arg=""
if command -v ccache >/dev/null 2>&1; then
    export CCACHE_DIR="$HOME/.cache/kr-ccache"
    export CCACHE_BASEDIR="$HOME/repos"
    export CCACHE_NOHASHDIR=1
    mkdir -p "$CCACHE_DIR"
    ccache_arg="--ccache"
    echo "gate-arm64: ccache enabled at $CCACHE_DIR"
else
    echo "gate-arm64: ccache not installed; using the persistent build trees only"
fi

overall=0
for preset in @@PRESETS@@; do
    echo "ARM64-PRESET-START host=@@HOST@@ preset=$preset sha=@@SHA@@"
    start=$(date +%s)
    extra_arg=""
    if [ "$preset" = "linux-sanitize" ] && [ "$quick_sanitize" = "1" ]; then
        extra_arg="--exclude-label extended|arm64-extended"
    fi
    bash scripts/gate-linux.sh --preset "$preset" --no-collect --in-place $extra_arg $ccache_arg
    rc=$?
    end=$(date +%s)
    elapsed=$((end - start))
    if [ "$rc" -eq 0 ]; then
        echo "ARM64-PRESET-RESULT host=@@HOST@@ preset=$preset status=PASS rc=$rc seconds=$elapsed"
    else
        echo "ARM64-PRESET-RESULT host=@@HOST@@ preset=$preset status=FAIL rc=$rc seconds=$elapsed"
        overall=1
    fi
done

if [ "$cleanup_enabled" = "0" ]; then
    if [ "$reuse_enabled" = "1" ]; then
        echo "gate-arm64: keeping persistent worktree $work"
    else
        echo "gate-arm64: keeping worktree $work for inspection"
    fi
else
    echo "gate-arm64: removing worktree $work"
fi
status=PASS
[ "$overall" -ne 0 ] && status=FAIL
echo "ARM64-HOST-RESULT host=@@HOST@@ status=$status"
echo "ARM64-HOST-EXIT host=@@HOST@@ code=$overall"
exit "$overall"
'@

$jobs = @()
foreach ($spec in $specs) {
    $cleanup = if ($persistent -or $KeepWorktrees) { '0' } else { '1' }
    $reuse = if ($persistent) { '1' } else { '0' }
    $remote = ($remoteTemplate.
        Replace('@@WORKNAME@@', $workName).
        Replace('@@CLEANUP@@', $cleanup).
        Replace('@@REUSE@@', $reuse).
        Replace('@@QUICK_SANITIZE@@', $quickSanitize).
        Replace('@@HOST@@', $spec.Host).
        Replace('@@SHA@@', $sha).
        Replace('@@PRESETS@@', ($spec.Presets -join ' '))) -replace "`r`n", "`n" -replace "`r", "`n"
    $log = Join-Path $EvidenceDir "$($spec.Host).log"
    Write-Host "gate-arm64: starting $($spec.Host) ($($spec.Presets -join ', ')); log $log"
    $job = Start-Job -ArgumentList $spec.Host, $remote, $log -ScriptBlock {
        param($hostName, $remoteScript, $logPath)
        $ErrorActionPreference = 'Continue'
        $scriptText = $remoteScript -replace "`r`n", "`n" -replace "`r", "`n"
        $encoded = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($scriptText))
        $encoded | & ssh -o BatchMode=yes -o ConnectTimeout=20 $hostName 'base64 -d | bash' 2>&1 |
            Tee-Object -FilePath $logPath
        $code = $LASTEXITCODE
        "ARM64-ORCHESTRATOR-EXIT host=$hostName code=$code" |
            Tee-Object -FilePath $logPath -Append
    }
    $jobs += [pscustomobject]@{
        Host = $spec.Host
        Presets = $spec.Presets
        Job = $job
        Log = $log
    }
}

try {
    Wait-Job -Job @($jobs | ForEach-Object { $_.Job }) | Out-Null
} finally {
    foreach ($entry in $jobs) {
        $null = Receive-Job -Job $entry.Job -ErrorAction SilentlyContinue
        Remove-Job -Job $entry.Job -Force -ErrorAction SilentlyContinue
    }
}

$summary = New-Object System.Collections.Generic.List[string]
$summary.Add("ARM64 gate summary")
$summary.Add("Revision: $sha")
$summary.Add("Site: $Site")
$summary.Add("Mode: $Mode")
$summary.Add("Profile: $profile")
$summary.Add("Run: $runId")
$summary.Add("Evidence: $EvidenceDir")
$summary.Add("")
$allPassed = $true

foreach ($entry in $jobs) {
    $log = $entry.Log
    $hostExit = $null
    if (Test-Path -LiteralPath $log) {
        $match = Select-String -LiteralPath $log -Pattern "^ARM64-HOST-EXIT host=$($entry.Host) code=(\d+)$" |
            Select-Object -Last 1
        if ($match) {
            $hostExit = [int]$match.Matches[0].Groups[1].Value
        }
    }
    if ($null -eq $hostExit) {
        $allPassed = $false
        $summary.Add("$($entry.Host): NO RESULT (see $log)")
    } else {
        $summary.Add("$($entry.Host): exit=$hostExit")
    }
    foreach ($preset in $entry.Presets) {
        $result = $null
        if (Test-Path -LiteralPath $log) {
            $result = Select-String -LiteralPath $log -Pattern "^ARM64-PRESET-RESULT host=$($entry.Host) preset=$([regex]::Escape($preset)) status=(\w+) rc=(\d+) seconds=(\d+)$" |
                Select-Object -Last 1
        }
        if (-not $result) {
            $allPassed = $false
            $summary.Add("  $preset`: NO RESULT (see $log)")
        } else {
            $status = $result.Matches[0].Groups[1].Value
            $rc = $result.Matches[0].Groups[2].Value
            $seconds = $result.Matches[0].Groups[3].Value
            $summary.Add("  $preset`: $status rc=$rc seconds=$seconds")
            if ($status -ne 'PASS' -or $rc -ne '0') {
                $allPassed = $false
            }
        }
    }
    $summary.Add("  log: $log")
}
if ($persistent) {
    $summary.Add("")
    $summary.Add("Persistent routine worktree: ~/repos/$workName on each host (ignored build trees are retained; next routine run reuses it)")
} elseif ($KeepWorktrees) {
    $summary.Add("")
    $summary.Add("Remote worktree kept: ~/repos/$workName on each host (remove manually after inspection)")
}

$summaryPath = Join-Path $EvidenceDir 'summary.txt'
$summary | Set-Content -LiteralPath $summaryPath -Encoding utf8
$summary | Write-Host
Write-Host "gate-arm64: summary $summaryPath"

if (-not $allPassed) {
    foreach ($entry in $jobs) {
        if ((Test-Path -LiteralPath $entry.Log) -and
            (Select-String -LiteralPath $entry.Log -Pattern '^ARM64-PRESET-RESULT .* status=FAIL ' -Quiet)) {
            Write-Host "gate-arm64: last log lines from $($entry.Host):"
            Get-Content -LiteralPath $entry.Log -Tail 20 | ForEach-Object { Write-Host "  $_" }
        }
    }
    exit 1
}
Write-Host 'gate-arm64: PASS'
exit 0
