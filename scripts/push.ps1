#!/usr/bin/env pwsh
<#
.SYNOPSIS
    Push this repository only after the gate the batch needs has passed.

.DESCRIPTION
    Root push helper for the merged tree (task-43). It replaces the inherited
    krc/scripts/push.ps1, which names the pre-merge family gate that does not
    exist in this tree.

    The helper classifies the commits the push would publish (plus any
    uncommitted paths) as documentation-only or code:

      * documentation (Markdown, docs/, .agents/, LICENSE) needs no build and
        pushes without a gate;
      * any other path (code, tests, fixtures, scripts, configuration) runs the
        fast batch gate scripts/gate-x64.ps1 -Batch on the clean tree.

    With -Full it runs the full six-row gate scripts/gate-x64.ps1 -IncludeLinux
    instead. After the gate exits 0 the helper requires its summary.txt to record
    gate-x64: PASS with the current HEAD revision and a PASS row count for every
    row the selected gate runs; evidence for another revision or a failed/missing
    summary refuses the push. The gate requires a clean tree, so uncommitted
    non-documentation changes refuse before the gate starts.

    -DryRun prints the classification, the gate command and the push that would
    follow without building, writing or pushing. Nothing here force-pushes, and
    there is no flag to skip the gate for a code batch.

.PARAMETER DryRun
    Print the decision and gate/push commands; run nothing and push nothing.

.PARAMETER Full
    Run scripts/gate-x64.ps1 -IncludeLinux (the full six-row matrix) instead of
    the fast -Batch gate.

.PARAMETER Remote
    Remote used when the branch has no upstream. Defaults to origin.

.PARAMETER Base
    Commit-ish the change set starts from. Defaults to the branch's upstream,
    then refs/remotes/<Remote>/HEAD.

.PARAMETER LogDir
    Directory passed to gate-x64.ps1 -LogDir for its logs and summary.txt.
    Defaults to build/push-gate/<UTC stamp>.

.PARAMETER RepoRoot
    Repository to inspect/push. Defaults to this script's repository.

.EXAMPLE
    pwsh -File scripts/push.ps1 -DryRun

    Prints whether the batch needs the batch gate and what would run.

.EXAMPLE
    pwsh -File scripts/push.ps1

    Runs scripts/gate-x64.ps1 -Batch when the batch needs code evidence and
    pushes only after the gate summary records PASS at HEAD.
#>
param(
    [switch]$DryRun,
    [switch]$Full,
    [string]$Remote = 'origin',
    [string]$Base = '',
    [string]$LogDir = '',
    [string]$RepoRoot = ''
)
$ErrorActionPreference = 'Stop'

if (-not $RepoRoot) { $RepoRoot = Split-Path -Parent $PSScriptRoot }
$RepoRoot = [System.IO.Path]::GetFullPath($RepoRoot)

function Invoke-Git {
    param([string[]]$Arguments)
    $output = & git -C $RepoRoot @Arguments 2>&1
    return [pscustomobject]@{ Code = $LASTEXITCODE; Output = @($output) }
}

function Stop-Push {
    param([string]$Reason)
    Write-Host "push: REFUSED: $Reason" -ForegroundColor Red
    exit 1
}

$inside = Invoke-Git @('rev-parse', '--is-inside-work-tree')
if ($inside.Code -ne 0 -or ($inside.Output -join '').Trim() -ne 'true') {
    Stop-Push "the repository at $RepoRoot is not a git working tree"
}
$mergeHead = Invoke-Git @('rev-parse', '-q', '--verify', 'MERGE_HEAD')
if ($mergeHead.Code -eq 0) {
    Stop-Push 'a merge is in progress; resolve it before pushing'
}

# The change set: the commits the push would publish, from the upstream when the
# branch has one, otherwise from an explicit -Base or the remote's default branch.
$upstream = Invoke-Git @('rev-parse', '--abbrev-ref', '--symbolic-full-name', '@{u}')
$baseRef = ''
$pushArguments = @('push')
if ($upstream.Code -eq 0 -and ($upstream.Output -join '').Trim()) {
    $baseRef = ($upstream.Output -join '').Trim()
    $pushArguments = @('push')
} elseif ($Base) {
    $baseRef = $Base
    $pushArguments = @('push', '-u', $Remote, 'HEAD')
} else {
    $remoteHead = Invoke-Git @('symbolic-ref', '--short', "refs/remotes/$Remote/HEAD")
    if ($remoteHead.Code -ne 0 -or -not ($remoteHead.Output -join '').Trim()) {
        Stop-Push "the branch has no upstream and refs/remotes/$Remote/HEAD is unknown; pass -Base"
    }
    $baseRef = ($remoteHead.Output -join '').Trim()
    $pushArguments = @('push', '-u', $Remote, 'HEAD')
}
$baseCommit = Invoke-Git @('rev-parse', '--verify', "$baseRef^{commit}")
if ($baseCommit.Code -ne 0) {
    Stop-Push "the change set's base '$baseRef' is not a commit; fetch it or pass -Base"
}
$headCommit = Invoke-Git @('rev-parse', '--verify', 'HEAD^{commit}')
if ($headCommit.Code -ne 0) { Stop-Push 'HEAD is not a commit' }
$headSha = ($headCommit.Output -join '').Trim()

$ahead = Invoke-Git @('rev-list', '--count', "$baseRef..HEAD")
$aheadCount = if ($ahead.Code -eq 0 -and ($ahead.Output -join '').Trim() -match '^\d+$') {
    [int](($ahead.Output -join '').Trim())
} else {
    Stop-Push "cannot count the commits after $baseRef"
}

$committed = Invoke-Git @('diff', '--name-only', "$baseRef..HEAD")
if ($committed.Code -ne 0) {
    Stop-Push "cannot list the files in $baseRef..HEAD"
}
$paths = @($committed.Output | Where-Object { $_ -and $_.Trim() } | ForEach-Object { $_.Trim() })

$status = Invoke-Git @('status', '--porcelain')
if ($status.Code -ne 0) { Stop-Push 'cannot read the working tree status' }
$dirtyPaths = @()
foreach ($line in @($status.Output)) {
    if (-not $line -or $line.Length -lt 4) { continue }
    $path = $line.Substring(3).Trim()
    if ($path -match '^.* -> (.*)$') { $path = $matches[1] }
    $dirtyPaths += $path.Trim('"')
}

if ($aheadCount -eq 0) {
    Write-Host "push: nothing to push: HEAD has no commits after $baseRef"
    if ($dirtyPaths.Count -gt 0) {
        Write-Host "push: note: $($dirtyPaths.Count) uncommitted path(s) are not in any commit and would not be pushed" -ForegroundColor Yellow
    }
    exit 0
}
$allPaths = @(@($paths + $dirtyPaths) | Where-Object { $_ } | Sort-Object -Unique)

if ($allPaths.Count -eq 0) {
    Write-Host 'push: nothing to push: the range is empty and the tree is clean'
    exit 0
}

$docsPattern = '(?i)(\.md$|^docs/|^\.agents/|^LICENSE$)'
$nonDocs = @($allPaths | Where-Object { $_ -notmatch $docsPattern })
$documentationOnly = ($nonDocs.Count -eq 0)

Write-Host "push: base $baseRef, HEAD $headSha, $($paths.Count) committed path(s), $($dirtyPaths.Count) uncommitted path(s)"
if ($dirtyPaths.Count -gt 0) {
    Write-Host "push: the working tree has $($dirtyPaths.Count) uncommitted path(s):" -ForegroundColor Yellow
    $dirtyPaths | Select-Object -First 20 | ForEach-Object { Write-Host "        uncommitted: $_" }
    if ($dirtyPaths.Count -gt 20) { Write-Host "        ... and $($dirtyPaths.Count - 20) more" }
}

if ($documentationOnly) {
    Write-Host 'push: documentation only (Markdown, docs/ or .agents/); the build policy exempts it from the gate'
} else {
    Write-Host "push: $(@($nonDocs).Count) path(s) need the gate:"
    $nonDocs | Select-Object -First 20 | ForEach-Object { Write-Host "        $_" }
    if ($nonDocs.Count -gt 20) { Write-Host "        ... and $($nonDocs.Count - 20) more" }

    if ($dirtyPaths.Count -gt 0) {
        Stop-Push "the working tree is dirty; scripts/gate-x64.ps1 requires a clean tree at HEAD before building. Commit or stash the uncommitted paths first."
    }

    $GatePath = Join-Path $RepoRoot 'scripts/gate-x64.ps1'
    if (-not (Test-Path -LiteralPath $GatePath)) {
        Stop-Push "the required gate is missing: $GatePath"
    }
    $mode = if ($Full) { 'full' } else { 'batch' }
    $gateArgs = @('-NoProfile', '-File', $GatePath)
    if ($Full) {
        $gateArgs += '-IncludeLinux'
    } else {
        $gateArgs += '-Batch'
    }
    if (-not $LogDir) {
        $stamp = (Get-Date).ToUniversalTime().ToString('yyyyMMddTHHmmssZ')
        $LogDir = Join-Path $RepoRoot "build/push-gate/$stamp"
    } elseif (-not [System.IO.Path]::IsPathRooted($LogDir)) {
        $LogDir = Join-Path $RepoRoot $LogDir
    }
    $LogDir = [System.IO.Path]::GetFullPath($LogDir)
    $gateArgs += @('-LogDir', $LogDir)

    if ($DryRun) {
        Write-Host "push: -DryRun: would run the $mode gate: pwsh $($gateArgs -join ' ')"
        Write-Host "push: -DryRun: would then run 'git $($pushArguments -join ' ')'"
        Write-Host 'push: -DryRun: the gate and the push were not run'
        exit 0
    }

    Write-Host "push: running the $mode gate: pwsh $($gateArgs -join ' ')"
    & pwsh @gateArgs
    $gateExit = $LASTEXITCODE
    if ($gateExit -ne 0) {
        Stop-Push "the $mode gate exited $gateExit; the batch was not pushed (evidence: $LogDir)"
    }

    # Require the gate's own summary at this HEAD: exit 0 alone is not the
    # evidence contract, and a summary for another revision must never be reused.
    $summaryPath = Join-Path $LogDir 'summary.txt'
    if (-not (Test-Path -LiteralPath $summaryPath)) {
        Stop-Push "the $mode gate exited 0 but left no summary at $summaryPath; a PASS summary at HEAD is required before pushing"
    }
    $summaryLines = @(Get-Content -LiteralPath $summaryPath)
    if ($summaryLines.Count -eq 0 -or $summaryLines[0].Trim() -ne 'gate-x64: PASS') {
        Stop-Push "the gate summary at $summaryPath does not start with 'gate-x64: PASS'; the batch was not pushed"
    }
    $revisionLine = $summaryLines | Where-Object { $_ -match '^revision:\s+([0-9a-fA-F]{40})' } | Select-Object -First 1
    if (-not $revisionLine) {
        Stop-Push "the gate summary at $summaryPath has no full revision line; evidence at HEAD is required"
    }
    $reportedRevision = ([regex]::Match($revisionLine, '^revision:\s+([0-9a-fA-F]{40})')).Groups[1].Value.ToLowerInvariant()
    if ($reportedRevision -ne $headSha.ToLowerInvariant()) {
        Stop-Push "the gate summary at $summaryPath records revision $reportedRevision, not HEAD $headSha; evidence at HEAD is required"
    }
    $requiredRows = if ($Full) {
        @('windows-msvc-debug', 'windows-msvc-release', 'linux-gcc-debug',
          'linux-clang-debug', 'linux-sanitize', 'linux-gcc-release')
    } else {
        @('windows-msvc-debug', 'linux-gcc-debug')
    }
    foreach ($row in $requiredRows) {
        $pattern = '^' + [regex]::Escape($row) + '\s+PASS\s+(\d+)/(\d+)\s*$'
        $rowLine = $summaryLines | Where-Object { $_ -match $pattern } | Select-Object -First 1
        if (-not $rowLine) {
            Stop-Push "the gate summary at $summaryPath does not record a PASS row count for $row at HEAD; the batch was not pushed"
        }
        $rowMatch = [regex]::Match($rowLine, $pattern)
        if ($rowMatch.Groups[1].Value -ne $rowMatch.Groups[2].Value) {
            Stop-Push "the gate summary at $summaryPath reports $row $($rowMatch.Groups[1].Value)/$($rowMatch.Groups[2].Value); a full PASS row count is required"
        }
    }
    Write-Host "push: $mode gate passed with PASS evidence at HEAD $headSha ($summaryPath)"
}

if ($DryRun) {
    Write-Host "push: -DryRun: would run 'git $($pushArguments -join ' ')'"
    Write-Host 'push: -DryRun: nothing was built or pushed'
    exit 0
}

Write-Host "push: git $($pushArguments -join ' ')"
& git -C $RepoRoot @pushArguments
exit $LASTEXITCODE
