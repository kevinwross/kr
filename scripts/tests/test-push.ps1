#!/usr/bin/env pwsh
<#
.SYNOPSIS
    Focused decision/dry-run tests for scripts/push.ps1.

.DESCRIPTION
    Builds disposable git repositories under <repo>/.tmp/push-test and checks:
      * documentation-only commits are exempt from the gate;
      * code commits select scripts/gate-x64.ps1 -Batch (and -IncludeLinux with
        -Full) and never push in -DryRun;
      * a dirty tree with code changes refuses before the gate;
      * nothing-to-push, missing-gate, missing-upstream and merge-in-progress
        refusals name their reason;
      * a failing gate refuses the push, and a gate that exits 0 without PASS
        evidence at HEAD refuses too.

    Nothing is pushed: every positive path uses -DryRun, and the gate-failure
    paths stop before the push command.
#>
param(
    [switch]$Keep
)
$ErrorActionPreference = 'Stop'

$repoRoot = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$script = Join-Path $repoRoot 'scripts/push.ps1'
if (-not (Test-Path -LiteralPath $script)) { throw "cannot find $script" }

$scratch = Join-Path $repoRoot '.tmp/push-test'
if (Test-Path -LiteralPath $scratch) { Remove-Item -LiteralPath $scratch -Recurse -Force }
New-Item -ItemType Directory -Path $scratch -Force | Out-Null

function Assert-That {
    param([bool]$Condition, [string]$Message)
    if (-not $Condition) { throw "ASSERT: $Message" }
}

function Invoke-Git {
    param([string]$Directory, [string[]]$Arguments)
    $output = & git -C $Directory @Arguments 2>&1
    if ($LASTEXITCODE -ne 0) {
        throw "git $($Arguments -join ' ') failed in $Directory`: $($output -join ' ')"
    }
    return @($output)
}

function Invoke-PushHelper {
    param([string[]]$Arguments)
    $output = & pwsh -NoProfile -File $script @Arguments 2>&1 | Out-String
    return [pscustomobject]@{ ExitCode = $LASTEXITCODE; Output = $output }
}

function Set-RepoFile {
    param([string]$Directory, [string]$Relative, [string]$Content)
    $path = Join-Path $Directory $Relative
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $path) | Out-Null
    Set-Content -LiteralPath $path -Value $Content -Encoding utf8
}

function Add-RepoCommit {
    param([string]$Directory, [string]$Message)
    Invoke-Git $Directory @('add', '-A') | Out-Null
    Invoke-Git $Directory @('commit', '-q', '-m', $Message) | Out-Null
    return @(Invoke-Git $Directory @('rev-parse', 'HEAD'))[0].Trim()
}

function New-TestRepo {
    param([string]$Name, [string]$GateBody = '', [switch]$NoGate)
    $dir = Join-Path $scratch $Name
    New-Item -ItemType Directory -Path $dir -Force | Out-Null
    Invoke-Git $dir @('init', '-q') | Out-Null
    Invoke-Git $dir @('config', 'user.email', 'push-test@example.invalid') | Out-Null
    Invoke-Git $dir @('config', 'user.name', 'push test') | Out-Null
    Invoke-Git $dir @('config', 'commit.gpgsign', 'false') | Out-Null
    if (-not $NoGate) {
        if (-not $GateBody) {
            $GateBody = "param([switch]`$Batch, [switch]`$IncludeLinux, [string]`$LogDir)`nexit 1`n"
        }
        Set-RepoFile $dir 'scripts/gate-x64.ps1' $GateBody
    }
    Set-RepoFile $dir 'README.md' "# base`n"
    $base = Add-RepoCommit $dir 'base'
    return [pscustomobject]@{ Dir = $dir; Base = $base }
}

$failures = @()
try {
    # --- documentation only: no build gate, no push in -DryRun -----------------
    $docs = New-TestRepo 'docs-only'
    Set-RepoFile $docs.Dir 'docs/notes.md' "# notes`n"
    Add-Content -LiteralPath (Join-Path $docs.Dir 'README.md') -Value "more`n"
    $docsHead = Add-RepoCommit $docs.Dir 'docs only'
    $result = Invoke-PushHelper @('-RepoRoot', $docs.Dir, '-Base', $docs.Base, '-DryRun')
    Assert-That ($result.ExitCode -eq 0) "docs-only -DryRun exits 0 (got $($result.ExitCode)): $($result.Output)"
    Assert-That ($result.Output -match 'documentation only') 'docs-only decision names documentation only'
    Assert-That ($result.Output -notmatch 'gate-x64\.ps1') 'docs-only decision does not select a gate'
    Assert-That ($result.Output -match "would run 'git push -u origin HEAD'") 'docs-only -DryRun prints the push command'
    Assert-That ($result.Output -match 'nothing was built or pushed') 'docs-only -DryRun states nothing ran'

    # --- code: fast batch gate by default, full six-row gate with -Full --------
    $code = New-TestRepo 'code'
    Set-RepoFile $code.Dir 'src/app.c' "int main(void) { return 0; }`n"
    $codeHead = Add-RepoCommit $code.Dir 'code'
    $batch = Invoke-PushHelper @('-RepoRoot', $code.Dir, '-Base', $code.Base, '-DryRun')
    Assert-That ($batch.ExitCode -eq 0) "code -DryRun exits 0: $($batch.Output)"
    Assert-That ($batch.Output -match 'gate-x64\.ps1') 'code decision names root gate-x64.ps1'
    Assert-That ($batch.Output -match '-Batch') 'code decision selects the fast -Batch gate'
    Assert-That ($batch.Output -match '-LogDir') 'code decision passes a gate log directory'
    Assert-That ($batch.Output -match 'would then run') 'code -DryRun prints the following push'
    $full = Invoke-PushHelper @('-RepoRoot', $code.Dir, '-Base', $code.Base, '-Full', '-DryRun')
    Assert-That ($full.ExitCode -eq 0) "code -Full -DryRun exits 0: $($full.Output)"
    Assert-That ($full.Output -match '-IncludeLinux') 'full decision selects the six-row gate'
    Assert-That ($full.Output -notmatch '-Batch') 'full decision does not also pass -Batch'
    Assert-That ($full.Output -match 'full gate') 'full decision names the full gate'

    # --- a dirty code tree refuses before the gate -----------------------------
    Set-Content -LiteralPath (Join-Path $code.Dir 'src/app.c') -Value "int main(void) { return 1; }`n" -Encoding utf8
    $dirty = Invoke-PushHelper @('-RepoRoot', $code.Dir, '-Base', $code.Base, '-DryRun')
    Assert-That ($dirty.ExitCode -eq 1) "dirty code -DryRun exits 1: $($dirty.Output)"
    Assert-That ($dirty.Output -match 'working tree is dirty') 'dirty code refusal names the working tree'
    Assert-That ($dirty.Output -match 'requires a clean tree') 'dirty code refusal explains the clean-tree gate requirement'
    Invoke-Git $code.Dir @('checkout', '--', 'src/app.c') | Out-Null

    # --- nothing to push --------------------------------------------------------
    $nothing = Invoke-PushHelper @('-RepoRoot', $code.Dir, '-Base', $codeHead, '-DryRun')
    Assert-That ($nothing.ExitCode -eq 0) "nothing-to-push exits 0: $($nothing.Output)"
    Assert-That ($nothing.Output -match 'nothing to push') 'nothing-to-push is reported'

    # --- missing gate is a refusal, not a silent direct push --------------------
    $noGate = New-TestRepo 'no-gate' -NoGate
    Set-RepoFile $noGate.Dir 'src/app.c' "int main(void) { return 0; }`n"
    Add-RepoCommit $noGate.Dir 'code without gate' | Out-Null
    $missingGate = Invoke-PushHelper @('-RepoRoot', $noGate.Dir, '-Base', $noGate.Base, '-DryRun')
    Assert-That ($missingGate.ExitCode -eq 1) "missing gate exits 1: $($missingGate.Output)"
    Assert-That ($missingGate.Output -match 'gate is missing') 'missing gate refusal names the gate'

    # --- no upstream and no base -------------------------------------------------
    $noUpstream = Invoke-PushHelper @('-RepoRoot', $code.Dir, '-DryRun')
    Assert-That ($noUpstream.ExitCode -eq 1) "no upstream without -Base exits 1: $($noUpstream.Output)"
    Assert-That ($noUpstream.Output -match 'no upstream') 'no-upstream refusal names the missing upstream'
    Assert-That ($noUpstream.Output -match 'pass -Base') 'no-upstream refusal says to pass -Base'

    # --- merge in progress ------------------------------------------------------
    $mergeHead = Join-Path $code.Dir '.git/MERGE_HEAD'
    Set-Content -LiteralPath $mergeHead -Value $codeHead -Encoding ascii
    $merge = Invoke-PushHelper @('-RepoRoot', $code.Dir, '-Base', $code.Base, '-DryRun')
    Assert-That ($merge.ExitCode -eq 1) "merge-in-progress exits 1: $($merge.Output)"
    Assert-That ($merge.Output -match 'merge is in progress') 'merge refusal names the merge'
    Remove-Item -LiteralPath $mergeHead -Force

    # --- failing gate refuses the push ------------------------------------------
    $failing = New-TestRepo 'gate-fail' "param([switch]`$Batch, [switch]`$IncludeLinux, [string]`$LogDir)`nexit 1`n"
    Set-RepoFile $failing.Dir 'src/app.c' "int main(void) { return 0; }`n"
    Add-RepoCommit $failing.Dir 'code' | Out-Null
    $failed = Invoke-PushHelper @('-RepoRoot', $failing.Dir, '-Base', $failing.Base, '-LogDir', (Join-Path $scratch 'gate-fail-logs'))
    Assert-That ($failed.ExitCode -eq 1) "failing gate exits 1: $($failed.Output)"
    Assert-That ($failed.Output -match 'gate exited 1') 'failing gate refusal quotes the exit code'
    Assert-That ($failed.Output -match 'was not pushed') 'failing gate refusal says nothing was pushed'
    Assert-That ($failed.Output -notmatch 'push: git ') 'failing gate never reaches the push command'

    # --- gate exit 0 without PASS evidence at HEAD refuses the push -------------
    $badSummaryGate = @'
param([switch]$Batch, [switch]$IncludeLinux, [string]$LogDir)
New-Item -ItemType Directory -Force -Path $LogDir | Out-Null
$lines = @(
    'gate-x64: PASS',
    'revision: 0000000000000000000000000000000000000000 (0000000)',
    '',
    'windows-msvc-debug PASS 1/1',
    'linux-gcc-debug PASS 1/1'
)
Set-Content -LiteralPath (Join-Path $LogDir 'summary.txt') -Value ($lines -join "`n") -Encoding utf8
exit 0
'@
    $stale = New-TestRepo 'stale-summary' $badSummaryGate
    Set-RepoFile $stale.Dir 'src/app.c' "int main(void) { return 0; }`n"
    Add-RepoCommit $stale.Dir 'code' | Out-Null
    $evidence = Invoke-PushHelper @('-RepoRoot', $stale.Dir, '-Base', $stale.Base, '-LogDir', (Join-Path $scratch 'stale-summary-logs'))
    Assert-That ($evidence.ExitCode -eq 1) "stale gate summary exits 1: $($evidence.Output)"
    Assert-That ($evidence.Output -match 'records revision') 'stale summary refusal names the mismatched revision'
    Assert-That ($evidence.Output -match 'evidence at HEAD') 'stale summary refusal requires evidence at HEAD'
    Assert-That ($evidence.Output -notmatch 'push: git ') 'stale summary never reaches the push command'

    Write-Host 'push tests: PASS (docs-only, batch/full decision, dry-run, dirty tree, nothing-to-push, missing gate, no upstream, merge, failed gate, stale evidence)'
} catch {
    Write-Host "push tests: FAIL: $($_.Exception.Message)" -ForegroundColor Red
    $failures += $_.Exception.Message
}

if ($failures.Count -eq 0 -and -not $Keep) {
    Remove-Item -LiteralPath $scratch -Recurse -Force -ErrorAction SilentlyContinue
}
if ($failures.Count -gt 0) { exit 1 }
exit 0
