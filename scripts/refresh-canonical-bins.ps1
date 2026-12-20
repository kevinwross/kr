#!/usr/bin/env pwsh
<#
.SYNOPSIS
    Builds, collects and verifies the canonical bin collections under
    <repo>/bin (Release) and <repo>/bin/debug (Debug), including when one of
    the current executables is locked by a running process.

.DESCRIPTION
    The root `kr_bin` target copies the five shipped executables and the staged
    target sysroot into <repo>/bin (Release) or <repo>/bin/debug (Debug) during
    a normal build. That copy fails with an actionable error only after it has
    already replaced some of the files when a VM, the debugger or the compiler
    is running from the collection: Windows locks a running executable's image,
    so a collection cannot be refreshed while one of its own processes runs.

    This script is the safe form. It configures and builds the requested
    configurations in a build directory it owns (with KR_BIN_COLLECT=OFF, so the
    build itself never writes the collection), stages the complete set beside
    the collection, verifies the built compiler's revision stamp and the
    executables, detects running processes whose image is one of the collection
    executables, and only then swaps the whole set in with a backup/rollback.
    Without -StopRunning a locked collection is reported with the owning
    process name and PID and nothing is replaced; with -StopRunning only those
    processes are stopped.

    A collection is "valid" when it carries a `.revision` stamp naming the git
    revision, the configuration, the compiler version, the platform and the
    SHA-256 of every executable and of the sysroot manifest. -Check re-verifies
    all of that and fails when the stamp names a revision other than the one the
    tree is at, because the canonical collection is the current tree's toolchain
    root; pass -AllowStaleRevision to verify integrity only.

    Exit codes: 0 on success, 1 on any failure. A failure never leaves a
    partially replaced collection: the previous set is restored.

.PARAMETER Configuration
    The configuration(s) to refresh: Debug, Release or both. Default: Debug, the
    inner-loop collection. Debug writes <BinDir>/debug, Release writes <BinDir>.

.PARAMETER Preset
    Configure preset for the build. Default: windows-msvc-<configuration> on
    Windows, linux-gcc-<configuration> elsewhere. Only valid with a single
    -Configuration.

.PARAMETER BuildDir
    Build in this directory instead of build/refresh-canonical/<preset>. With
    -SkipBuild this is the directory the artifacts are collected from. Only
    valid with a single -Configuration.

.PARAMETER SkipBuild
    Do not configure or build; collect from an existing build directory. That is
    -BuildDir when given, otherwise build/refresh-canonical/<preset>.

.PARAMETER Check
    Verify the collections instead of refreshing them; no build, no writes.

.PARAMETER StopRunning
    Stop processes that are running one of the collection's own executables.
    Only those executables are stopped; any other process holding a collection
    file is reported and left alone.

.PARAMETER AllowStaleRevision
    With -Check, accept a collection whose stamp names an older git revision.
    Integrity is still verified.

.PARAMETER Revision
    Expected git revision. Default: HEAD of the repository. A short SHA is
    accepted; it must be a prefix of the built compiler's revision.

.PARAMETER BinDir
    The canonical collection root. Default: <repo>/bin.

.PARAMETER StopTimeoutSeconds
    How long to wait for stopped processes to release their executables.
    Default: 10.

.EXAMPLE
    pwsh -File scripts/refresh-canonical-bins.ps1
    # Refresh the Debug collection from a fresh build.

.EXAMPLE
    pwsh -File scripts/refresh-canonical-bins.ps1 -Configuration Debug,Release -StopRunning
    # Refresh both collections, stopping only the five canonical executables.

.EXAMPLE
    pwsh -File scripts/refresh-canonical-bins.ps1 -Check
    # Verify the Debug collection against HEAD.

.EXAMPLE
    pwsh -File scripts/refresh-canonical-bins.ps1 -Check -Configuration Debug,Release -AllowStaleRevision
    # Verify both collections without requiring them to be HEAD.
#>
[CmdletBinding()]
param(
    [string[]]$Configuration = @('Debug'),
    [string]$Preset = '',
    [string]$BuildDir = '',
    [switch]$SkipBuild,
    [switch]$Check,
    [switch]$StopRunning,
    [switch]$AllowStaleRevision,
    [string]$Revision = '',
    [string]$BinDir = '',
    [ValidateRange(1, 600)]
    [int]$StopTimeoutSeconds = 10
)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$isWindowsHost = $IsWindows -or $env:OS -eq 'Windows_NT'
$exeSuffix = if ($isWindowsHost) { '.exe' } else { '' }
$exeNames = @('krc', 'krld', 'kr32', 'kr216', 'kr232')
$stampName = '.revision'
$stampFormat = '1'
$buildTargets = @(
    'krc', 'krld', 'kr32', 'kr216', 'kr232',
    'krc_stage_sysroot',
    'krc_target_runtime_kr32', 'krc_target_runtime_kr232', 'krc_target_runtime_kr216'
)

# -File passes "Debug,Release" as one string; accept it as the same list the
# documentation shows, then validate explicitly (a ValidateSet would reject the
# comma form before this normalization could run).
$Configuration = @($Configuration |
    ForEach-Object { $_ -split ',' } |
    ForEach-Object { $_.Trim() } |
    Where-Object { $_ -ne '' })

function Get-PlatformTag {
    if ($isWindowsHost) { 'windows-x64' } else { 'linux-x64' }
}

function Get-HeadRevision {
    $head = & git -C $root rev-parse HEAD 2>$null
    if ($LASTEXITCODE -ne 0 -or -not $head) {
        throw "cannot read the git revision of $root; pass -Revision or run from a checkout"
    }
    return $head.Trim()
}

function Get-CollectionDir([string]$config) {
    if ($config -eq 'Debug') { return (Join-Path $BinDir 'debug') }
    return $BinDir
}

function Get-DefaultPreset([string]$config) {
    $suffix = $config.ToLowerInvariant()
    if ($isWindowsHost) { return "windows-msvc-$suffix" }
    return "linux-gcc-$suffix"
}

function Get-DefaultBuildDir([string]$presetName) {
    return (Join-Path $root "build/refresh-canonical/$presetName")
}

function Get-Sha256([string]$path) {
    return (Get-FileHash -Algorithm SHA256 -LiteralPath $path).Hash.ToLowerInvariant()
}

function Get-SysrootManifest([string]$sysrootDir) {
    $files = Get-ChildItem -LiteralPath $sysrootDir -Recurse -File | ForEach-Object {
        [pscustomobject]@{
            Relative = [System.IO.Path]::GetRelativePath($sysrootDir, $_.FullName).Replace('\', '/')
            Hash     = Get-Sha256 $_.FullName
        }
    } | Sort-Object Relative
    $lines = @($files | ForEach-Object { "$($_.Relative)  $($_.Hash)" })
    $text = [string]::Join("`n", $lines) + "`n"
    $bytes = [System.Text.Encoding]::UTF8.GetBytes($text)
    $hash = [System.Convert]::ToHexString(
        [System.Security.Cryptography.SHA256]::HashData($bytes)).ToLowerInvariant()
    return [pscustomobject]@{ Hash = $hash; Count = $files.Count }
}

function Read-Stamp([string]$path) {
    $stamp = [ordered]@{}
    foreach ($line in Get-Content -LiteralPath $path) {
        $trimmed = $line.Trim()
        if ($trimmed -eq '' -or $trimmed.StartsWith('#')) { continue }
        $separator = $trimmed.IndexOf('=')
        if ($separator -lt 1) { throw "malformed revision stamp line in ${path}: '$line'" }
        $stamp[$trimmed.Substring(0, $separator).Trim()] = $trimmed.Substring($separator + 1).Trim()
    }
    return $stamp
}

function Test-FileLocked([string]$path) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { return $false }
    try {
        $stream = [System.IO.File]::Open(
            $path,
            [System.IO.FileMode]::Open,
            [System.IO.FileAccess]::ReadWrite,
            [System.IO.FileShare]::None)
        try { $stream.Dispose() } catch { }
        return $false
    } catch [System.IO.IOException] {
        return $true
    } catch [System.UnauthorizedAccessException] {
        return $true
    }
}

function Get-ProcessesUsingFile([string]$path) {
    $full = [System.IO.Path]::GetFullPath($path)
    $owners = @()
    if ($isWindowsHost) {
        # Win32_Process.ExecutablePath is the running image's path, which is
        # what locks an executable on Windows. CIM answers for processes of
        # this user without elevation; anything else stays "unidentified".
        foreach ($process in @(Get-CimInstance -ClassName Win32_Process -ErrorAction SilentlyContinue)) {
            if (-not $process.ExecutablePath) { continue }
            try { $image = [System.IO.Path]::GetFullPath($process.ExecutablePath) } catch { continue }
            if ([string]::Equals($image, $full, [System.StringComparison]::OrdinalIgnoreCase)) {
                $owners += [pscustomobject]@{ Pid = [int]$process.ProcessId; Name = [string]$process.Name; Path = $full }
            }
        }
        if ($owners.Count -eq 0) {
            # CIM can be unavailable on a hardened host; MainModule answers for
            # this user's processes, which is where a running collection binary
            # comes from.
            foreach ($process in @(Get-Process -ErrorAction SilentlyContinue)) {
                $image = $null
                try { $image = $process.MainModule.FileName } catch { continue }
                if ($image -and [string]::Equals([System.IO.Path]::GetFullPath($image), $full, [System.StringComparison]::OrdinalIgnoreCase)) {
                    $owners += [pscustomobject]@{ Pid = [int]$process.Id; Name = [string]$process.ProcessName; Path = $full }
                }
            }
        }
    } else {
        # On Linux a running executable cannot be opened for writing (ETXTBSY),
        # and /proc/<pid>/exe names the image even after it was renamed.
        foreach ($directory in [System.IO.Directory]::GetDirectories('/proc')) {
            $pidText = [System.IO.Path]::GetFileName($directory)
            if ($pidText -notmatch '^[0-9]+$') { continue }
            $executableLink = Join-Path $directory 'exe'
            $image = $null
            try {
                $target = [System.IO.File]::ResolveLinkTarget($executableLink, $false)
                if ($target) { $image = $target.FullName }
            } catch {
                continue
            }
            if (-not $image) { continue }
            $image = $image -replace ' \(deleted\)$', ''
            if ([string]::Equals($image, $full, [System.StringComparison]::Ordinal)) {
                $name = ''
                try { $name = (Get-Content -LiteralPath (Join-Path $directory 'comm') -Raw).Trim() } catch { }
                $owners += [pscustomobject]@{ Pid = [int]$pidText; Name = $name; Path = $full }
            }
        }
    }
    return @($owners)
}

function Get-LockReport([object[]]$targets) {
    $report = @()
    foreach ($target in $targets) {
        if (-not (Test-Path -LiteralPath $target.Path)) { continue }
        $owners = @(Get-ProcessesUsingFile $target.Path)
        $locked = Test-FileLocked $target.Path
        if ($locked -or $owners.Count -gt 0) {
            $report += [pscustomobject]@{ Path = $target.Path; Locked = $locked; Owners = $owners }
        }
    }
    return @($report)
}

function Format-LockReport([object[]]$report) {
    $lines = foreach ($entry in $report) {
        $who = if ($entry.Owners.Count -gt 0) {
            ($entry.Owners | ForEach-Object { "$($_.Name) (PID $($_.Pid))" }) -join ', '
        } else {
            'a process that does not identify itself'
        }
        "  $($entry.Path) held by $who"
    }
    return ($lines -join "`n")
}

function Assert-CollectionUnlocked([object[]]$targets, [switch]$Preflight) {
    $report = @(Get-LockReport $targets)
    if ($report.Count -eq 0) { return }
    $details = Format-LockReport $report
    if (-not $StopRunning) {
        throw "the canonical collection is in use:`n$details`nclose the process(es) or pass -StopRunning to stop only the canonical executables"
    }
    # A preflight run with -StopRunning only fails when it cannot stop safely;
    # the actual stopping waits until after the build, so the executables are
    # not killed minutes before they are replaced.
    if ($Preflight) { return }
    $canonicalPaths = @($targets | ForEach-Object { $_.Path })
    foreach ($entry in $report) {
        if ($entry.Owners.Count -eq 0) {
            throw "$($entry.Path) is locked by a process that is not one of the canonical executables; close it and retry"
        }
        foreach ($owner in $entry.Owners) {
            if ($canonicalPaths -notcontains $owner.Path) {
                throw "refusing to stop PID $($owner.Pid): it is not a canonical collection executable"
            }
            Write-Host "refresh-canonical: stopping $($owner.Name) (PID $($owner.Pid)) running $($owner.Path)"
            if ($isWindowsHost) {
                Stop-Process -Id $owner.Pid -Force -ErrorAction SilentlyContinue
            } else {
                try { [System.Diagnostics.Process]::GetProcessById($owner.Pid).Kill() } catch { }
            }
        }
    }
    $deadline = [DateTime]::UtcNow.AddSeconds($StopTimeoutSeconds)
    do {
        Start-Sleep -Milliseconds 200
        $still = @(Get-LockReport $targets)
    } while ($still.Count -gt 0 -and [DateTime]::UtcNow -lt $deadline)
    if ($still.Count -gt 0) {
        throw "the canonical executables are still in use after stopping them:`n$(Format-LockReport $still)"
    }
}

function Resolve-BuildExecutable([string]$buildRoot, [string]$config, [string]$name) {
    $base = if ($name -eq 'krc' -or $name -eq 'krld') {
        Join-Path $buildRoot 'krc/host/bin'
    } else {
        Join-Path $buildRoot "vm/$name"
    }
    $candidates = @(
        (Join-Path $base "$config/$name$exeSuffix"),
        (Join-Path $base "$name$exeSuffix")
    )
    foreach ($candidate in $candidates) {
        if (Test-Path -LiteralPath $candidate -PathType Leaf) { return $candidate }
    }
    throw ("cannot find $name$exeSuffix under $base (looked for $($candidates -join ', '));" +
        ' build the tree or pass a -BuildDir that holds the artifacts')
}

function Resolve-BuildSysroot([string]$buildRoot) {
    $cache = Join-Path $buildRoot 'CMakeCache.txt'
    if (Test-Path -LiteralPath $cache) {
        $match = Select-String -LiteralPath $cache -Pattern '^KRC_SYSROOT:PATH=(.*)$' |
            Select-Object -First 1
        if ($match) {
            $fromCache = $match.Matches[0].Groups[1].Value.Trim()
            if (Test-Path -LiteralPath $fromCache) { return $fromCache }
        }
    }
    $fallback = Join-Path $buildRoot 'krc/stage/sysroot'
    if (Test-Path -LiteralPath $fallback) { return $fallback }
    throw "cannot find the staged sysroot under $buildRoot; build the tree first"
}

function Invoke-PresetBuild([string]$presetName, [string]$buildRoot, [string]$config) {
    Push-Location $root
    try {
        Write-Host "refresh-canonical: configuring $presetName in $buildRoot (KR_BIN_COLLECT=OFF)"
        & cmake --preset $presetName -B $buildRoot -DKR_BIN_COLLECT=OFF
        if ($LASTEXITCODE -ne 0) { throw "configure failed for preset $presetName" }
        Write-Host "refresh-canonical: building the canonical targets for $config"
        & cmake --build $buildRoot --config $config --target $buildTargets
        if ($LASTEXITCODE -ne 0) { throw "build failed for preset $presetName ($config)" }
    } finally {
        Pop-Location
    }
}

function Read-StagedToolVersion([string]$krcPath, [string]$config) {
    $output = & $krcPath --version 2>&1 | Out-String
    if ($LASTEXITCODE -ne 0) { throw "the staged compiler $krcPath --version failed: $($output.Trim())" }
    $version = $null
    $revision = $null
    $build = $null
    if ($output -match '(?m)^krc\s+(\S+)\s*$') { $version = $Matches[1] }
    if ($output -match 'revision\s+([0-9a-fA-F]+|unknown)\b') { $revision = $Matches[1] }
    if ($output -match 'build\s+(Debug|Release)\b') { $build = $Matches[1] }
    if (-not $version) { throw "cannot read the version from $krcPath --version`: $($output.Trim())" }
    if (-not $revision) { throw "cannot read the revision from $krcPath --version`: $($output.Trim())" }
    if ($revision -eq 'unknown') {
        throw "the built compiler reports revision 'unknown'; it was built without a git checkout"
    }
    if ($build -and $build -ne $config) {
        throw "the built compiler reports build '$build' but $config was requested; the build directory is stale"
    }
    return [pscustomobject]@{ Version = $version; Revision = $revision }
}

function Test-RevisionMatch([string]$expected, [string]$reported) {
    return ([string]::Equals($expected, $reported, [System.StringComparison]::OrdinalIgnoreCase) -or
        $expected.StartsWith($reported, [System.StringComparison]::OrdinalIgnoreCase) -or
        $reported.StartsWith($expected, [System.StringComparison]::OrdinalIgnoreCase))
}

function Invoke-CollectionSwap([string]$collection, [string]$staging, [string[]]$relativePaths) {
    $backup = Join-Path $collection '.refresh-backup'
    if (Test-Path -LiteralPath $backup) {
        throw ("a previous refresh left $backup in place; inspect it and remove it," +
            ' then run the refresh again')
    }
    New-Item -ItemType Directory -Path $backup -Force | Out-Null
    $keepBackup = $false
    $placed = @()
    try {
        foreach ($relative in $relativePaths) {
            $destination = Join-Path $collection $relative
            if (-not (Test-Path -LiteralPath $destination)) { continue }
            $backupPath = Join-Path $backup $relative
            New-Item -ItemType Directory -Path (Split-Path $backupPath -Parent) -Force | Out-Null
            Move-Item -LiteralPath $destination -Destination $backupPath
        }
        foreach ($relative in $relativePaths) {
            $source = Join-Path $staging $relative
            if (-not (Test-Path -LiteralPath $source)) { throw "the staged set is missing $relative" }
            $destination = Join-Path $collection $relative
            New-Item -ItemType Directory -Path (Split-Path $destination -Parent) -Force | Out-Null
            Move-Item -LiteralPath $source -Destination $destination
            $placed += $relative
        }
    } catch {
        $failure = $_
        foreach ($relative in $placed) {
            $destination = Join-Path $collection $relative
            if (Test-Path -LiteralPath $destination) {
                Remove-Item -LiteralPath $destination -Recurse -Force
            }
        }
        $unrestored = @()
        foreach ($relative in $relativePaths) {
            $backupPath = Join-Path $backup $relative
            if (-not (Test-Path -LiteralPath $backupPath)) { continue }
            $destination = Join-Path $collection $relative
            New-Item -ItemType Directory -Path (Split-Path $destination -Parent) -Force | Out-Null
            Move-Item -LiteralPath $backupPath -Destination $destination -ErrorAction SilentlyContinue
            if (Test-Path -LiteralPath $backupPath) { $unrestored += $relative }
        }
        if ($unrestored.Count -gt 0) {
            $keepBackup = $true
            [Console]::Error.WriteLine(
                "refresh-canonical: the previous set could not be fully restored; it is in $backup ($($unrestored -join ', '))")
        } else {
            Remove-Item -LiteralPath $backup -Recurse -Force -ErrorAction SilentlyContinue
        }
        throw $failure
    } finally {
        if (-not $keepBackup -and (Test-Path -LiteralPath $backup)) {
            Remove-Item -LiteralPath $backup -Recurse -Force
        }
    }
}

function Invoke-Check([string]$config, [string]$expectedRevision) {
    $collection = Get-CollectionDir $config
    if (-not (Test-Path -LiteralPath $collection -PathType Container)) {
        throw "the $config collection $collection does not exist; run a refresh"
    }
    $stampPath = Join-Path $collection $stampName
    if (-not (Test-Path -LiteralPath $stampPath -PathType Leaf)) {
        throw "no revision stamp at $stampPath; run scripts/refresh-canonical-bins.ps1"
    }
    $stamp = Read-Stamp $stampPath
    $required = @('format', 'revision', 'configuration', 'version', 'platform', 'created') +
        $exeNames + @('sysroot', 'sysroot_files')
    foreach ($key in $required) {
        if (-not $stamp.Contains($key)) { throw "the stamp $stampPath is missing '$key'; run a refresh" }
    }
    if ($stamp['format'] -ne $stampFormat) {
        throw "the stamp $stampPath has format $($stamp['format']); this script writes format $stampFormat"
    }
    if ($stamp['configuration'] -ne $config) {
        throw "the stamp $stampPath records configuration '$($stamp['configuration'])' but $collection is the $config collection"
    }
    foreach ($name in $exeNames) {
        $executable = Join-Path $collection "$name$exeSuffix"
        if (-not (Test-Path -LiteralPath $executable -PathType Leaf)) {
            throw "the $config collection is missing $executable"
        }
        $actual = Get-Sha256 $executable
        if ($actual -ne $stamp[$name]) {
            throw "$executable does not match its stamp (expected $($stamp[$name]), found $actual); run a refresh"
        }
    }
    $sysroot = Join-Path $collection 'share/krc/sysroot'
    if (-not (Test-Path -LiteralPath $sysroot -PathType Container)) {
        throw "the $config collection has no staged sysroot at $sysroot"
    }
    $manifest = Get-SysrootManifest $sysroot
    if ($manifest.Hash -ne $stamp['sysroot']) {
        throw "the $config sysroot does not match its stamp (expected $($stamp['sysroot']), found $($manifest.Hash)); run a refresh"
    }
    if ([string]$stamp['sysroot_files'] -ne [string]$manifest.Count) {
        throw "the $config sysroot has $($manifest.Count) files but the stamp records $($stamp['sysroot_files'])"
    }
    if (-not (Test-RevisionMatch $expectedRevision $stamp['revision'])) {
        $message = "the $config collection is revision $($stamp['revision'])" +
            " but this tree is at $expectedRevision; run a refresh"
        if ($AllowStaleRevision) {
            Write-Warning $message
        } else {
            throw $message
        }
    }
    Write-Host ("refresh-canonical: {0} PASS (revision {1}, {2} executables + {3} sysroot files)" -f
        $collection, $stamp['revision'], $exeNames.Count, $manifest.Count)
}

function Invoke-Refresh([string]$config, [string]$expectedRevision) {
    $presetName = if ($Preset) { $Preset } else { Get-DefaultPreset $config }
    $buildRoot = if ($BuildDir) { $BuildDir } else { Get-DefaultBuildDir $presetName }
    $collection = Get-CollectionDir $config
    $targets = @($exeNames | ForEach-Object {
        [pscustomobject]@{ Name = $_; Path = (Join-Path $collection "$_$exeSuffix") }
    })

    # Fail before a long build when the collection is in use and this run is
    # not allowed to stop it; the authoritative check runs again before the swap.
    Assert-CollectionUnlocked $targets -Preflight

    if (-not $SkipBuild) {
        Invoke-PresetBuild $presetName $buildRoot $config
    } elseif (-not (Test-Path -LiteralPath $buildRoot -PathType Container)) {
        throw "-BuildDir $buildRoot does not exist"
    }

    $stagingRoot = Join-Path $root '.tmp/refresh-canonical'
    $staging = Join-Path $stagingRoot ("$config-$PID-" + [guid]::NewGuid().ToString('N').Substring(0, 8))
    $stagedStamp = Join-Path $staging $stampName
    try {
        New-Item -ItemType Directory -Path $staging -Force | Out-Null
        $stagedKrc = $null
        foreach ($name in $exeNames) {
            $source = Resolve-BuildExecutable $buildRoot $config $name
            $destination = Join-Path $staging "$name$exeSuffix"
            Copy-Item -LiteralPath $source -Destination $destination
            if ($name -eq 'krc') { $stagedKrc = $destination }
        }
        $sysrootSource = Resolve-BuildSysroot $buildRoot
        $stagedSysroot = Join-Path $staging 'share/krc/sysroot'
        New-Item -ItemType Directory -Path (Split-Path $stagedSysroot -Parent) -Force | Out-Null
        Copy-Item -LiteralPath $sysrootSource -Destination $stagedSysroot -Recurse
        $stagedTargets = Join-Path $staging 'share/krc/targets'
        Copy-Item -LiteralPath (Join-Path $root 'krc/targets') -Destination $stagedTargets -Recurse

        $tool = Read-StagedToolVersion $stagedKrc $config
        if (-not (Test-RevisionMatch $expectedRevision $tool.Revision)) {
            throw ("the built compiler reports revision $($tool.Revision) but this tree is at $expectedRevision;" +
                ' the build directory is stale - delete it and configure again')
        }

        $manifest = Get-SysrootManifest $stagedSysroot
        $stampLines = @(
            "# kr canonical collection - written by scripts/refresh-canonical-bins.ps1"
            "format=$stampFormat"
            "revision=$expectedRevision"
            "configuration=$config"
            "version=$($tool.Version)"
            "platform=$(Get-PlatformTag)"
            "created=$([DateTimeOffset]::UtcNow.ToString('yyyy-MM-ddTHH:mm:ssZ'))"
        )
        foreach ($name in $exeNames) {
            $stampLines += "$name=$(Get-Sha256 (Join-Path $staging "$name$exeSuffix"))"
        }
        $stampLines += "sysroot=$($manifest.Hash)"
        $stampLines += "sysroot_files=$($manifest.Count)"
        Set-Content -LiteralPath $stagedStamp -Value ($stampLines -join "`n") -NoNewline
        Add-Content -LiteralPath $stagedStamp -Value ''

        # The authoritative in-use check: the build may have taken minutes.
        Assert-CollectionUnlocked $targets

        $relativePaths = @($exeNames | ForEach-Object { "$_$exeSuffix" }) +
            @('share/krc/sysroot', 'share/krc/targets', $stampName)
        Invoke-CollectionSwap $collection $staging $relativePaths

        Write-Host ("refresh-canonical: {0} refreshed to revision {1} ({2}; {3} sysroot files)" -f
            $collection, $expectedRevision, $config, $manifest.Count)
    } finally {
        if (Test-Path -LiteralPath $staging) { Remove-Item -LiteralPath $staging -Recurse -Force }
    }
}

try {
    if ($Configuration.Count -eq 0) { throw 'no configuration requested' }
    foreach ($requested in $Configuration) {
        if ($requested -ne 'Debug' -and $requested -ne 'Release') {
            throw "unknown configuration '$requested'; the canonical collections are Debug and Release"
        }
    }
    if (-not $BinDir) { $BinDir = Join-Path $root 'bin' }
    $BinDir = [System.IO.Path]::GetFullPath($BinDir)

    if (-not $Revision) {
        $Revision = Get-HeadRevision
    } else {
        $Revision = $Revision.Trim()
    }
    if (-not $Revision) { throw 'the expected revision is empty' }

    if ($Check -and $StopRunning) { throw '-Check does not replace anything; -StopRunning is only for a refresh' }

    if ($Preset -and $Configuration.Count -gt 1) {
        throw '-Preset names one configuration; pass a single -Configuration or drop -Preset'
    }
    if ($BuildDir -and $Configuration.Count -gt 1) {
        throw '-BuildDir holds one configuration; pass a single -Configuration or drop -BuildDir'
    }

    if ($Check) {
        foreach ($config in $Configuration) { Invoke-Check $config $Revision }
    } else {
        foreach ($config in $Configuration) { Invoke-Refresh $config $Revision }
    }
    exit 0
} catch {
    [Console]::Error.WriteLine("refresh-canonical: $($_.Exception.Message)")
    exit 1
}
