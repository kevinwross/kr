#!/usr/bin/env pwsh
<#
.SYNOPSIS
    Focused test for scripts/refresh-canonical-bins.ps1.

.DESCRIPTION
    Builds a fake canonical collection from fake build trees - a tiny C program
    that reports a version/revision and can hold itself alive - and exercises:
      * a refresh writes the collection, the sysroot and the .revision stamp;
      * -Check passes on the fresh collection and fails on a tampered file;
      * -Check fails on a stale revision and passes with -AllowStaleRevision;
      * a collection executable locked by a running process makes a refresh fail
        with the process name and PID, and leaves the previous set byte-identical;
      * -StopRunning stops exactly that process and refreshes the set.

    The fake build tree follows the layout the real presets produce:
    <build>/krc/host/bin/<Configuration>/{krc,krld}.exe and
    <build>/vm/<vm>/<Configuration>/<vm>.exe with the staged sysroot under
    <build>/krc/stage/sysroot.

    Windows only: it compiles the fake executable with cl, so run it from
    Developer PowerShell for VS 18. The test writes under <repo>/.tmp and
    removes that directory on success.

.PARAMETER Keep
    Keep the scratch tree and any running holder process for inspection.
#>
[CmdletBinding()]
param(
    [switch]$Keep
)

$ErrorActionPreference = 'Stop'
$isWindowsHost = $IsWindows -or $env:OS -eq 'Windows_NT'
if (-not $isWindowsHost) {
    throw 'this test is the Windows half; run scripts/tests/test-refresh-canonical-bins.sh on Linux'
}
$repoRoot = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$script = Join-Path $repoRoot 'scripts/refresh-canonical-bins.ps1'
if (-not (Test-Path -LiteralPath $script)) { throw "cannot find $script" }
if (-not (Get-Command cl -ErrorAction SilentlyContinue)) {
    throw 'cl is not on PATH; start Developer PowerShell for VS 18 and run this again'
}

$scratch = Join-Path $repoRoot '.tmp/refresh-canonical-test'
if (Test-Path -LiteralPath $scratch) { Remove-Item -LiteralPath $scratch -Recurse -Force }
New-Item -ItemType Directory -Path $scratch -Force | Out-Null
$holderProcess = $null
$failures = @()

function Assert-That {
    param([bool]$condition, [string]$message)
    if (-not $condition) { throw "ASSERT: $message" }
}

function Test-FileLocked([string]$path) {
    try {
        $stream = [System.IO.File]::Open(
            $path,
            [System.IO.FileMode]::Open,
            [System.IO.FileAccess]::ReadWrite,
            [System.IO.FileShare]::None)
        try { $stream.Dispose() } catch { }
        return $false
    } catch {
        return $true
    }
}

function Invoke-Refresher {
    param([string[]]$arguments)
    $output = & pwsh -NoProfile -File $script @arguments 2>&1 | Out-String
    return [pscustomobject]@{ ExitCode = $LASTEXITCODE; Output = $output }
}

function Get-FileHashes([string]$collection) {
    $names = @('krc', 'krld', 'kr32', 'kr216', 'kr232')
    $hashes = @{}
    foreach ($name in $names) {
        $hashes[$name] = (Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $collection "$name.exe")).Hash
    }
    return $hashes
}

function New-FakeBuildTree {
    param([string]$buildRoot, [string]$fakeExe)
    $krcBin = Join-Path $buildRoot 'krc/host/bin/Debug'
    $sysroot = Join-Path $buildRoot 'krc/stage/sysroot'
    New-Item -ItemType Directory -Path $krcBin -Force | Out-Null
    New-Item -ItemType Directory -Path $sysroot -Force | Out-Null
    foreach ($name in @('krc', 'krld')) {
        Copy-Item -LiteralPath $fakeExe -Destination (Join-Path $krcBin "$name.exe")
    }
    foreach ($vm in @('kr32', 'kr216', 'kr232')) {
        $vmBin = Join-Path $buildRoot "vm/$vm/Debug"
        New-Item -ItemType Directory -Path $vmBin -Force | Out-Null
        Copy-Item -LiteralPath $fakeExe -Destination (Join-Path $vmBin "$vm.exe")
    }
    # A couple of staged sysroot files make the manifest non-empty and let the
    # stamp distinguish an old tree from a new one.
    New-Item -ItemType Directory -Path (Join-Path $sysroot 'include') -Force | Out-Null
    New-Item -ItemType Directory -Path (Join-Path $sysroot 'kr32/lib') -Force | Out-Null
    Set-Content -LiteralPath (Join-Path $sysroot 'include/stdio.h') -Value '// fake sysroot A' -NoNewline
    Set-Content -LiteralPath (Join-Path $sysroot 'kr32/lib/libkrcrt.kro') -Value 'fake runtime A' -NoNewline
}

# ---- the fake executable -----------------------------------------------------
$fakeSource = Join-Path $scratch 'fake.c'
@'
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#define HOLD() Sleep(60000)
#else
#include <unistd.h>
#define HOLD() sleep(60)
#endif

int main(int argc, char **argv) {
    const char *revision = getenv("FAKE_REV");
    const char *configuration = getenv("FAKE_CONFIG");
    if (argc > 1 && strcmp(argv[1], "--hold") == 0) {
        HOLD();
        return 0;
    }
    printf("krc 0.2.0\n");
    printf("build %s, revision %s, fake\n",
           configuration ? configuration : "Debug",
           revision ? revision : "aaaaaaa");
    return 0;
}
'@ | Set-Content -LiteralPath $fakeSource -NoNewline
$fakeExe = Join-Path $scratch 'fake.exe'
Push-Location $scratch
try {
    & cl /nologo /W3 /Fe:"$fakeExe" $fakeSource | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'cl failed to build the fake executable' }
} finally {
    Pop-Location
}
Assert-That (Test-Path -LiteralPath $fakeExe) 'the fake executable was not built'

$buildA = Join-Path $scratch 'build-a'
$buildB = Join-Path $scratch 'build-b'
New-FakeBuildTree -buildRoot $buildA -fakeExe $fakeExe
New-FakeBuildTree -buildRoot $buildB -fakeExe $fakeExe
Set-Content -LiteralPath (Join-Path $buildB 'krc/stage/sysroot/include/stdio.h') -Value '// fake sysroot B' -NoNewline
Set-Content -LiteralPath (Join-Path $buildB 'krc/stage/sysroot/kr32/lib/libkrcrt.kro') -Value 'fake runtime B' -NoNewline

$binDir = Join-Path $scratch 'bin'
$collection = Join-Path $binDir 'debug'
$revisionA = 'aaaaaaa'
$revisionB = 'bbbbbbb'

try {
    # 1. -Check on a collection that does not exist yet.
    $result = Invoke-Refresher @('-Check', '-Revision', $revisionA, '-BinDir', $binDir)
    Assert-That ($result.ExitCode -ne 0) '-Check on a missing collection must fail'
    Assert-That ($result.Output -match 'does not exist') "the missing-collection message is not actionable: $($result.Output)"

    # 2. Refresh the Debug collection from the fake build tree.
    $env:FAKE_REV = $revisionA
    $env:FAKE_CONFIG = 'Debug'
    $result = Invoke-Refresher @(
        '-Configuration', 'Debug', '-SkipBuild', '-BuildDir', $buildA,
        '-Revision', $revisionA, '-BinDir', $binDir)
    Assert-That ($result.ExitCode -eq 0) "the first refresh failed: $($result.Output)"
    foreach ($name in @('krc', 'krld', 'kr32', 'kr216', 'kr232')) {
        Assert-That (Test-Path -LiteralPath (Join-Path $collection "$name.exe")) "the refresh did not write $name.exe"
    }
    $stampPath = Join-Path $collection '.revision'
    Assert-That (Test-Path -LiteralPath $stampPath) 'the refresh did not write the .revision stamp'
    $stamp = Get-Content -LiteralPath $stampPath -Raw
    Assert-That ($stamp -match "(?m)^revision=$revisionA$") 'the stamp does not record the built revision'
    Assert-That ($stamp -match '(?m)^configuration=Debug$') 'the stamp does not record the configuration'
    Assert-That (Test-Path -LiteralPath (Join-Path $collection 'share/krc/sysroot/include/stdio.h')) 'the refresh did not stage the sysroot'
    Assert-That ((Get-Content -LiteralPath (Join-Path $collection 'share/krc/sysroot/include/stdio.h') -Raw) -match 'fake sysroot A') 'the staged sysroot is not the built one'

    # 3. -Check on the fresh collection.
    $result = Invoke-Refresher @('-Check', '-Revision', $revisionA, '-BinDir', $binDir)
    Assert-That ($result.ExitCode -eq 0) "-Check on the fresh collection failed: $($result.Output)"
    Assert-That ($result.Output -match 'PASS') "-Check did not report PASS: $($result.Output)"

    # 4. -Check catches a changed executable.
    Add-Content -LiteralPath (Join-Path $collection 'kr216.exe') -Value ' '
    $result = Invoke-Refresher @('-Check', '-Revision', $revisionA, '-BinDir', $binDir)
    Assert-That ($result.ExitCode -ne 0) '-Check must fail on a tampered executable'
    Assert-That ($result.Output -match 'does not match its stamp') "the tamper message is not actionable: $($result.Output)"

    # 5. -Check catches a stale revision unless -AllowStaleRevision is given.
    $env:FAKE_REV = $revisionA
    $result = Invoke-Refresher @(
        '-Configuration', 'Debug', '-SkipBuild', '-BuildDir', $buildA,
        '-Revision', $revisionA, '-BinDir', $binDir)
    Assert-That ($result.ExitCode -eq 0) "the restoring refresh failed: $($result.Output)"
    $result = Invoke-Refresher @('-Check', '-Revision', $revisionB, '-BinDir', $binDir)
    Assert-That ($result.ExitCode -ne 0) '-Check must fail when the stamp names a different revision'
    Assert-That ($result.Output -match 'run a refresh') "the stale-revision message is not actionable: $($result.Output)"
    $result = Invoke-Refresher @('-Check', '-Revision', $revisionB, '-AllowStaleRevision', '-BinDir', $binDir)
    Assert-That ($result.ExitCode -eq 0) "-Check -AllowStaleRevision failed: $($result.Output)"
    Assert-That ($result.Output -match 'WARNING') "-Check -AllowStaleRevision did not warn: $($result.Output)"

    # 6. A running collection executable blocks a refresh, names its PID, and
    #    leaves the previous set byte-identical.
    $heldPath = Join-Path $collection 'kr32.exe'
    $holderProcess = Start-Process -FilePath $heldPath -ArgumentList '--hold' -PassThru
    $deadline = [DateTime]::UtcNow.AddSeconds(10)
    while (-not (Test-FileLocked $heldPath) -and [DateTime]::UtcNow -lt $deadline) {
        Start-Sleep -Milliseconds 100
    }
    Assert-That (Test-FileLocked $heldPath) 'the fake holder did not lock its own executable'
    $before = Get-FileHashes $collection
    $env:FAKE_REV = $revisionB
    $result = Invoke-Refresher @(
        '-Configuration', 'Debug', '-SkipBuild', '-BuildDir', $buildB,
        '-Revision', $revisionB, '-BinDir', $binDir)
    Assert-That ($result.ExitCode -ne 0) 'a refresh must fail while a collection executable runs'
    Assert-That ($result.Output -match 'canonical collection is in use') "the in-use message is not actionable: $($result.Output)"
    Assert-That ($result.Output -match "PID $($holderProcess.Id)") "the in-use message does not name the owning PID: $($result.Output)"
    $after = Get-FileHashes $collection
    foreach ($name in $before.Keys) {
        Assert-That ($before[$name] -eq $after[$name]) "the failed refresh replaced $name.exe (partial replacement)"
    }

    # 7. -StopRunning stops only the canonical executable and refreshes the set.
    $result = Invoke-Refresher @(
        '-Configuration', 'Debug', '-SkipBuild', '-BuildDir', $buildB,
        '-Revision', $revisionB, '-BinDir', $binDir, '-StopRunning')
    Assert-That ($result.ExitCode -eq 0) "the -StopRunning refresh failed: $($result.Output)"
    Start-Sleep -Milliseconds 200
    Assert-That ($null -eq (Get-Process -Id $holderProcess.Id -ErrorAction SilentlyContinue)) '-StopRunning did not stop the holder'
    $holderProcess = $null
    $stamp = Get-Content -LiteralPath $stampPath -Raw
    Assert-That ($stamp -match "(?m)^revision=$revisionB$") 'the refresh after stopping did not record the new revision'
    Assert-That ((Get-Content -LiteralPath (Join-Path $collection 'share/krc/sysroot/include/stdio.h') -Raw) -match 'fake sysroot B') 'the refreshed sysroot is not the new one'
    $result = Invoke-Refresher @('-Check', '-Revision', $revisionB, '-BinDir', $binDir)
    Assert-That ($result.ExitCode -eq 0) "-Check after -StopRunning failed: $($result.Output)"

    # 8. -Check reports a missing stamp rather than passing silently.
    Rename-Item -LiteralPath $stampPath -NewName '.revision.missing'
    $result = Invoke-Refresher @('-Check', '-Revision', $revisionB, '-BinDir', $binDir)
    Assert-That ($result.ExitCode -ne 0) '-Check must fail when the stamp is missing'
    Assert-That ($result.Output -match 'no revision stamp') "the missing-stamp message is not actionable: $($result.Output)"
} catch {
    $failures += $_.Exception.Message
} finally {
    if ($holderProcess -and -not $Keep) {
        Stop-Process -Id $holderProcess.Id -Force -ErrorAction SilentlyContinue
    }
    if (-not $Keep) { Remove-Item -LiteralPath $scratch -Recurse -Force -ErrorAction SilentlyContinue }
}

if ($failures.Count -gt 0) {
    foreach ($failure in $failures) { [Console]::Error.WriteLine("test-refresh-canonical-bins: FAIL - $failure") }
    exit 1
}
Write-Host 'test-refresh-canonical-bins: PASS (8 scenarios)'
exit 0
