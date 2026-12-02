<#
.SYNOPSIS
    Push this repository, but only after the gate the batch needs has passed.

.DESCRIPTION
    The pre-push gate in one command, fail-closed. It decides what the push
    contains, runs the family gate when the change needs it, and pushes only if
    that gate passed.

    The decision follows AGENTS.local.md. A batch that changes compiler code, a
    test, a fixture or a gate script needs `../kr232/scripts/check-family.ps1` on
    the tree being published. A batch confined to Markdown, `docs/` or `.agents/`
    is documentation and needs no build, so it pushes without the gate. The
    classification is made from the paths in `upstream..HEAD` plus any
    uncommitted paths, because the gate builds the working tree: a dirty tree is
    gated for everything it contains, and the script says so.

    A push is refused, with one sentence naming the reason, when: the repository
    is unknown; the batch cannot be classified; the family gate is missing; the
    gate fails; or the tree is mid-merge. Nothing here force-pushes.

.PARAMETER DryRun
    Print the decision, the gate that would run and the push that would follow,
    then stop. Nothing is run and nothing is pushed.

.PARAMETER Remote
    The remote to push to when the branch has no upstream. Defaults to `origin`.

.PARAMETER Base
    The commit-ish the change set starts from. Defaults to the branch's upstream,
    then `origin/HEAD`.

.PARAMETER Gate
    The gate script to run instead of the family gate. The default is
    `../kr232/scripts/check-family.ps1`; this exists so a host with a different
    family layout, or a test, can name its gate.

.PARAMETER RepoRoot
    The repository to push. Defaults to this script's repository.

.EXAMPLE
    pwsh -File scripts/push.ps1

    Publishes the current branch once the required gate passes.

.EXAMPLE
    pwsh -File scripts/push.ps1 -DryRun

    Prints what it would do and whether the family gate is required.

.EXAMPLE
    pwsh -File scripts/push.ps1 -Base origin/master

    Uses `origin/master` as the change set's base when the branch has no upstream.
#>
param(
    [switch]$DryRun,
    [string]$Remote = 'origin',
    [string]$Base = '',
    [string]$Gate = '',
    [string]$RepoRoot = ''
)
$ErrorActionPreference = 'Stop'

if (-not $RepoRoot) { $RepoRoot = Split-Path -Parent $PSScriptRoot }
Set-Location $RepoRoot

function Invoke-Git {
    param([string[]]$Arguments)
    $output = & git @Arguments 2>&1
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
    # With an upstream, `git push` publishes the branch to the place it already
    # tracks; an explicit HEAD refspec would instead target a branch of HEAD's name.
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
$paths = @($committed.Output | Where-Object { $_ -and $_.Trim() })

# The gate inspects the working tree, so uncommitted paths are part of what it
# would measure. They cannot be classified away: an uncommitted source edit makes
# this a source batch even when the commits are documentation.
$status = Invoke-Git @('status', '--porcelain')
if ($status.Code -ne 0) { Stop-Push 'cannot read the working tree status' }
$dirtyPaths = @()
foreach ($line in @($status.Output)) {
    if (-not $line -or $line.Length -lt 4) { continue }
    $path = $line.Substring(3)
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
$allPaths = @(@($paths + $dirtyPaths) | Sort-Object -Unique)

if ($allPaths.Count -eq 0) {
    Write-Host 'push: nothing to push: the range is empty and the tree is clean'
    exit 0
}

$docsPattern = '(?i)(\.md$|^docs/|^\.agents/|^LICENSE$)'
$nonDocs = @($allPaths | Where-Object { $_ -notmatch $docsPattern })
$documentationOnly = ($nonDocs.Count -eq 0)

Write-Host "push: base $baseRef, $($paths.Count) committed path(s), $($dirtyPaths.Count) uncommitted path(s)"
if ($dirtyPaths.Count -gt 0) {
    Write-Host 'push: the working tree is dirty; the gate builds the whole tree, not only these commits' -ForegroundColor Yellow
    $dirtyPaths | ForEach-Object { Write-Host "        uncommitted: $_" }
}

if ($documentationOnly) {
    Write-Host 'push: documentation only (Markdown, docs/ or .agents/); the build policy exempts it from the gate'
} else {
    Write-Host "push: $(@($nonDocs).Count) path(s) need the gate:"
    $nonDocs | Select-Object -First 20 | ForEach-Object { Write-Host "        $_" }
    if ($nonDocs.Count -gt 20) { Write-Host "        ... and $($nonDocs.Count - 20) more" }

    if (-not $Gate) {
        $family = Split-Path -Parent $RepoRoot
        $Gate = Join-Path (Join-Path $family 'kr232') 'scripts/check-family.ps1'
    }
    if (-not (Test-Path -LiteralPath $Gate)) {
        Stop-Push "the required gate is missing: $Gate"
    }
    Write-Host "push: gate: $Gate"

    # check-family.ps1 calls bare cmake/ctest, so this has to provide what a
    # Developer PowerShell would. A machine with neither stops before the gate
    # with a sentence naming what is missing.
    if (-not (Get-Command cmake -ErrorAction SilentlyContinue) -or
        -not (Get-Command ctest -ErrorAction SilentlyContinue)) {
        $vsCMake = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin'
        if (Test-Path (Join-Path $vsCMake 'cmake.exe')) {
            $env:Path = "$vsCMake;$env:Path"
        } else {
            Stop-Push 'cmake and ctest are not on PATH and the Visual Studio CMake directory was not found'
        }
    }

    if ($DryRun) {
        Write-Host 'push: -DryRun: the gate and the push were not run'
        exit 0
    }

    Write-Host 'push: running the gate; this is the long step'
    & pwsh -NoProfile -File $Gate
    if ($LASTEXITCODE -ne 0) {
        Stop-Push "the gate exited $LASTEXITCODE; the batch was not pushed"
    }
    Write-Host 'push: gate passed'
}

if ($DryRun) {
    Write-Host "push: -DryRun: would run 'git $($pushArguments -join ' ')'"
    exit 0
}

Write-Host "push: git $($pushArguments -join ' ')"
& git @pushArguments
exit $LASTEXITCODE
