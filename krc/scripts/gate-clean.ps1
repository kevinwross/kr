<#
# Imported pre-merge tooling (T2/M-37): hard-codes the six-checkout family layout
# and /mnt/c/Users/*/repos/krcompiler. Superseded by the root
# scripts/gate-x64.ps1; see krc/scripts/README.md.
.SYNOPSIS
    One clean-snapshot gate: Windows and WSL Linux x64 from a committed tree, with
    the ARM64 BitWhiz step suspended by default and available with -IncludeArm64.

.DESCRIPTION
    The milestone gate in one command. A gate is evidence for a revision, and this
    one deletes the build trees it measures first, so an incremental object cannot
    stand in for a clean build:

      (a) verify the working tree is clean and every prerequisite is present, and
          refuse -- naming the missing thing -- before anything is deleted;
      (b) delete this repository's build/windows-msvc-debug and
          build/windows-msvc-release trees and run scripts/gate-windows.ps1, so
          both Windows configurations configure from scratch;
      (c) delete the six WSL mirrors' build/ trees and run scripts/gate-linux.sh
          --sanitize from the mirror, so all four Linux x64 configurations
          configure from scratch;
      (d) with -IncludeArm64, delete the six BitWhiz build/ trees over SSH and
          run ../kr232/scripts/check-arm64.ps1; the step is skipped by default
          because BitWhiz testing is suspended (2026-12-01);
      (e) print the timestamped block the `## Gate verification` records use and,
          with -Record only, append it to implementation.md, most recent first;
      (f) before any deletion, restore into vm/ the VM copies the compiler's
          executed rows need, and refuse when they cannot be found: a deleted
          build tree with no vm/ copy silently shrinks the suite instead of
          failing a row.

    Step (f) runs before (b) for the reason it exists: the deletion it protects
    against happens in (b), and a copy made after the rows have already left the
    suite preserves nothing.

    The family gate (../kr232/scripts/check-family.ps1) is deliberately not part
    of this run. The per-batch policy runs the family gate before a push (the
    BitWhiz run is suspended as of 2026-12-01); this script adds the clean host
    matrix at a milestone close or once per session. See AGENTS.local.md and
    docs/kr-build-instructions.md.

    A failing gate does not stop the others: the whole picture is more useful
    than the first error, and the exit code says whether anything failed. The
    record is printed (and appended with -Record) either way, with FAIL rows.

    PowerShell's own ShouldProcess is not used: -WhatIf here is the gate's dry
    run, not a per-call switch. It prints every path and command the run would
    use and changes nothing -- no deletion, no build, no test, no SSH, no write.
    Read-only checks do run: git status, path resolution, vm/ discovery, and the
    WSL home and rsync queries.

.PARAMETER WhatIf
    Print the plan, including the record block, and change nothing. A real run
    that would refuse is named as such in the plan; -WhatIf exits 0 because
    nothing was attempted.

.PARAMETER IncludeArm64
    Run (d). BitWhiz ARM64 testing is suspended as of 2026-12-01 because the run
    costs more than it returns while change is rapid; it is reintroduced when the
    pace diminishes. Without this switch the record names Linux ARM64 as
    suspended, not verified.

.PARAMETER SkipArm64
    Deprecated alias kept for existing invocations; ARM64 is already skipped as
    the default. Use -IncludeArm64 to run it.

.PARAMETER Record
    Append the record block to implementation.md beside the existing
    `## Gate verification` records. Without it the block is printed and
    implementation.md is not modified.

.EXAMPLE
    pwsh -File scripts/gate-clean.ps1 -WhatIf

    Prints the resolved deletion paths, the commands and the record block without
    running or writing anything.

.EXAMPLE
    pwsh -File scripts/gate-clean.ps1 -Record

    Runs the full clean gate -- deliberately long -- and appends its block to
    implementation.md.

.EXAMPLE
    pwsh -File scripts/gate-clean.ps1 -Record

    Runs the Windows and WSL Linux clean halves (the suspended ARM64 step is
    skipped) and appends the block to implementation.md.

.EXAMPLE
    pwsh -File scripts/gate-clean.ps1 -IncludeArm64 -Record

    Also runs the suspended BitWhiz ARM64 checks, for the day they are
    reintroduced or for a deliberate one-off ARM64 verification.
#>
[CmdletBinding()]
param(
    [switch]$WhatIf,
    [switch]$IncludeArm64,
    [switch]$SkipArm64,
    [switch]$Record
)

$ErrorActionPreference = 'Stop'

# The ARM64 host and repository list are the ones ../kr232/scripts/check-arm64.ps1
# already uses: that script defaults to this host and pulls these six checkouts.
$Arm64Target = 'bitwhiz'
$FamilyRepos = @('krcompiler', 'kr32', 'kr16', 'kr232', 'kr216', 'krdbg')

function Write-Gate {
    param([string]$Text)
    Write-Host "clean-gate: $Text"
}

function Write-Plan {
    param([string]$Text)
    Write-Host "plan: $Text" -ForegroundColor Cyan
}

# Every deletion and copy goes through this: the dry run says what it would do,
# the real run says what it is about to do. Callers print first, act second.
function Write-Action {
    param([string]$Text)
    if ($script:WhatIf) { Write-Plan "would $Text" } else { Write-Gate $Text }
}

function Stop-CleanGate {
    param([string]$Reason)
    Write-Host "clean-gate: REFUSED: $Reason" -ForegroundColor Red
    Write-Host 'clean-gate: the gate stopped at this step; steps before it may have run.'
    exit 1
}

# A dry run prints refusals it would hit without stopping, so the operator can see
# the whole plan and fix every prerequisite in one pass.
function Add-PredictedRefusal {
    param([string]$Reason)
    Write-Host "clean-gate: -WhatIf: a real run would refuse: $Reason" -ForegroundColor Yellow
    $script:PredictedRefusal = $true
}

# One path, one shell word: single quotes for the remote/WSL shell, and an escaped
# quote for a path that contains one. Every path that reaches a shell was built
# from a repository name or a resolved root, never from parsed user input.
function ConvertTo-ShQuote {
    param([string]$Value)
    return "'" + $Value.Replace("'", "'\''") + "'"
}

# The Linux gate builds under /mnt/<drive>/...; a checkout outside a WSL mount has
# no path the mirror tool can rsync from.
function ConvertTo-WslPath {
    param([string]$WindowsPath)
    $full = [System.IO.Path]::GetFullPath($WindowsPath)
    if ($full -notmatch '^([A-Za-z]):\\(.*)$') { return $null }
    $drive = $Matches[1].ToLowerInvariant()
    $rest = $Matches[2].Replace('\', '/')
    return "/mnt/$drive/$rest"
}

function Get-WorkTreePaths {
    $status = @(& git -C $script:Root status --porcelain 2>$null)
    if ($LASTEXITCODE -ne 0) { return [pscustomobject]@{ Ok = $false; Paths = @() } }
    $paths = @()
    foreach ($line in $status) {
        if (-not $line -or $line.Length -lt 4) { continue }
        $path = $line.Substring(3).Trim()
        if ($path -match '^.* -> (.*)$') { $path = $Matches[1] }
        $paths += $path.Trim('"')
    }
    return [pscustomobject]@{ Ok = $true; Paths = $paths }
}

function Format-PathList {
    param([string[]]$Paths, [int]$Limit = 6)
    $preview = @($Paths | Select-Object -First $Limit)
    $text = ($preview -join ', ')
    if ($Paths.Count -gt $preview.Count) { $text += ', ...' }
    return $text
}

# Resolve a preset tree under build/ and delete it. The path is printed before it
# is removed, and removal refuses unless the resolved path is exactly the tree
# under this checkout's build/ with the expected leaf.
function Remove-BuildTree {
    param([string]$Leaf)
    $buildRoot = [System.IO.Path]::GetFullPath((Join-Path $script:Root 'build'))
    $path = [System.IO.Path]::GetFullPath((Join-Path $buildRoot $Leaf))
    $prefix = $buildRoot.TrimEnd('\', '/') + [System.IO.Path]::DirectorySeparatorChar
    if (-not $path.StartsWith($prefix, [System.StringComparison]::OrdinalIgnoreCase)) {
        Stop-CleanGate "refusing to delete '$path': it is not under '$buildRoot'"
    }
    if ((Split-Path -Leaf $path) -ne $Leaf) {
        Stop-CleanGate "refusing to delete '$path': the resolved leaf is not '$Leaf'"
    }
    if (-not (Test-Path -LiteralPath $path)) {
        Write-Gate "no tree at $path (already clean)"
        return
    }
    if (-not (Test-Path -LiteralPath $path -PathType Container)) {
        Stop-CleanGate "refusing to delete '$path': it is not a directory"
    }
    Write-Action "delete $path"
    if (-not $script:WhatIf) { Remove-Item -LiteralPath $path -Recurse -Force }
}

# Run a native command, stream it to the console and keep the whole log for the
# record's row counts. Returns the exit code, or $null in the dry run.
function Invoke-NativeLogged {
    param(
        [string]$FilePath,
        [string[]]$Arguments,
        [string]$LogPath,
        [string]$Label
    )
    $display = "$FilePath $($Arguments -join ' ')"
    if ($script:WhatIf) {
        Write-Plan "run $display"
        return $null
    }
    Write-Gate "$Label"
    Write-Gate "run $display"
    New-Item -ItemType Directory -Force (Split-Path -Parent $LogPath) | Out-Null
    if (Test-Path -LiteralPath $LogPath) { Remove-Item -LiteralPath $LogPath -Force }
    & $FilePath @Arguments *>&1 | Tee-Object -FilePath $LogPath | ForEach-Object { Write-Host $_ }
    $code = $LASTEXITCODE
    Write-Gate "exit $code (log: $LogPath)"
    return $code
}

# ctest prints one summary per preset; gate-windows.ps1 and gate-linux.sh print
# "== preset <name>" before each. The first "out of N" line after a preset heading
# is that preset's row count.
function Get-CtestCounts {
    param([string]$LogPath, [string[]]$Presets)
    $counts = @{}
    if (-not (Test-Path -LiteralPath $LogPath)) { return $counts }
    $current = ''
    foreach ($line in [System.IO.File]::ReadLines($LogPath)) {
        if ($line -match '^== preset (\S+)$') { $current = $Matches[1]; continue }
        if ($current -and -not $counts.ContainsKey($current) -and $line -match '0 tests failed out of (\d+)') {
            $counts[$current] = [int]$Matches[1]
        }
    }
    return $counts
}

# A gate step that failed names its preset: "   FAIL: <preset> ctest (exit 8)" or
# "   FAIL: windows-msvc-release verify-release (exit 1)". A named skip is not a
# pass either: gate-linux.sh prints "== skipping linux-clang-debug: ..." when the
# compiler is absent.
function Test-RowFailed {
    param([string]$LogPath, [string]$Preset)
    if (-not (Test-Path -LiteralPath $LogPath)) { return $true }
    $pattern = 'FAIL:\s*' + [regex]::Escape($Preset)
    foreach ($line in [System.IO.File]::ReadLines($LogPath)) {
        if ($line -match $pattern) { return $true }
    }
    return $false
}

function Test-RowSkipped {
    param([string]$LogPath, [string]$Preset)
    if (-not (Test-Path -LiteralPath $LogPath)) { return $false }
    $pattern = 'skipping\s+' + [regex]::Escape($Preset) + '\b'
    foreach ($line in [System.IO.File]::ReadLines($LogPath)) {
        if ($line -match $pattern) { return $true }
    }
    return $false
}

function Get-GateRows {
    param(
        [string[]]$Presets,
        [string]$LogPath,
        $ExitCode,
        [string]$NotRunText
    )
    $rows = @()
    if ($null -eq $ExitCode) {
        foreach ($preset in $Presets) {
            $rows += [pscustomobject]@{ Label = $preset; Text = $NotRunText }
        }
        return $rows
    }
    $counts = Get-CtestCounts -LogPath $LogPath -Presets $Presets
    foreach ($preset in $Presets) {
        if (Test-RowFailed -LogPath $LogPath -Preset $preset) {
            $text = 'FAIL'
        } elseif (Test-RowSkipped -LogPath $LogPath -Preset $preset) {
            # A skipped configuration is not a pass: the row names the skip so a
            # reader can see the configuration did not run.
            $text = 'not run (the gate named a skip; see log)'
        } elseif ($counts.ContainsKey($preset)) {
            $text = "PASS $($counts[$preset])/$($counts[$preset])"
        } elseif ($ExitCode -eq 0) {
            # The gate passed but this script could not read the count; a record is
            # better than an invented number.
            $text = 'PASS (count not parsed; see log)'
        } else {
            $text = 'FAIL'
        }
        $rows += [pscustomobject]@{ Label = $preset; Text = $text }
    }
    return $rows
}

# check-arm64.ps1 prints its facts as key=value lines only after it prints PASS, so
# the record can name what was tested without re-reading the ARM64 host.
function Get-Arm64Facts {
    param([string]$LogPath)
    $facts = @{}
    if (-not (Test-Path -LiteralPath $LogPath)) { return $facts }
    foreach ($line in [System.IO.File]::ReadLines($LogPath)) {
        if ($line -match '^ARM64-META (\w+)=(.*)$') { $facts["META.$($Matches[1])"] = $Matches[2] }
        elseif ($line -match '^ARM64-COUNT (\w+)=(\d+)$') { $facts["COUNT.$($Matches[1])"] = $Matches[2] }
        elseif ($line -match '^ARM64-UNIT (.*)$') { $facts['UNIT'] = $Matches[1] }
        elseif ($line -match '^ARM64-KRDBG gate=(\w+) fixtures=(\w+)') {
            $facts['KRDBG.GATE'] = $Matches[1]
            $facts['KRDBG.FIXTURES'] = $Matches[2]
        }
    }
    return $facts
}

function Get-Arm64Rows {
    param($ExitCode, [string]$LogPath)
    $label = 'ARM64 (BitWhiz)'
    if ($script:SkipArm64) {
        return @([pscustomobject]@{ Label = $label; Text = 'not run (BitWhiz ARM64 testing suspended 2026-12-01; -IncludeArm64 to run)' })
    }
    if ($null -eq $ExitCode) {
        return @([pscustomobject]@{ Label = $label; Text = 'not run (-WhatIf)' })
    }
    if ($ExitCode -ne 0) {
        return @([pscustomobject]@{ Label = $label; Text = "FAIL (../kr232/scripts/check-arm64.ps1 exited $ExitCode)" })
    }
    $facts = Get-Arm64Facts -LogPath $LogPath
    $parts = @()
    $krcCount = $facts['COUNT.krcompiler']
    if ($krcCount) { $parts += "krcompiler $krcCount/$krcCount" }
    if ($facts['UNIT'] -match 'assertions:\s*([0-9,]+)') { $parts += "krc_tests $($Matches[1]) assertions" }
    $kr232Count = $facts['COUNT.kr232']
    if ($kr232Count) { $parts += "kr232 $kr232Count/$kr232Count" }
    $kr16Count = $facts['COUNT.kr16']
    if ($kr16Count) { $parts += "kr16 $kr16Count rows" }
    if ($facts['KRDBG.GATE'] -eq 'PASS' -and $facts['KRDBG.FIXTURES'] -eq 'PASS') {
        $parts += 'krdbg gate and fixture drift'
    }
    if ($facts['META.rev']) { $parts += "rev $($facts['META.rev'])" }
    if ($parts.Count -eq 0) {
        return @([pscustomobject]@{ Label = $label; Text = 'PASS (details not parsed; see log)' })
    }
    return @([pscustomobject]@{ Label = $label; Text = "PASS  ($($parts -join '; '))" })
}

# The block format is the one the existing `## Gate verification` records use: a
# timestamped title, the revision, one line per configuration, an explicit list of
# what stayed unverified, and one paragraph of prose.
function New-GateRecord {
    param(
        [string]$Stamp,
        [string]$Title,
        [string]$Revision,
        [object[]]$WindowsRows,
        [object[]]$LinuxRows,
        [object[]]$Arm64Rows,
        [string[]]$NotVerified,
        [string]$Prose
    )
    $lines = [System.Collections.Generic.List[string]]::new()
    $lines.Add("$Stamp — $Title")
    $lines.Add("Revision: $Revision")
    $lines.Add('')
    foreach ($row in @($WindowsRows) + @($LinuxRows) + @($Arm64Rows)) {
        $lines.Add(("{0,-22}{1}" -f $row.Label, $row.Text))
    }
    $lines.Add("not verified: $($NotVerified -join ', ')")
    $lines.Add('')
    $lines.Add($Prose)
    return ($lines -join "`n")
}

# Insert the block directly after the `## Gate verification` heading: the records
# are most recent first, and the script never rewrites the rest of the file.
function Add-GateRecord {
    param([string]$Block)
    $tracker = Join-Path $script:Root 'implementation.md'
    if (-not (Test-Path -LiteralPath $tracker -PathType Leaf)) {
        Stop-CleanGate "implementation.md was not found at $tracker; -Record belongs in the repository that owns the tracker"
    }
    $text = [System.IO.File]::ReadAllText($tracker)
    $newline = if ($text.Contains("`r`n")) { "`r`n" } else { "`n" }
    $heading = '## Gate verification'
    $at = $text.IndexOf($heading, [System.StringComparison]::Ordinal)
    if ($at -lt 0) {
        Stop-CleanGate "implementation.md has no '$heading' heading; add one before recording a gate"
    }
    $lineEnd = $text.IndexOf($newline, $at)
    if ($lineEnd -lt 0) {
        Stop-CleanGate "the '$heading' heading is the file's last line; refusing to guess where the block belongs"
    }
    $afterHeading = $lineEnd + $newline.Length
    $lead = $newline
    if ($text.Substring($afterHeading).StartsWith($newline)) {
        # The heading already has its blank line; keep it and add none.
        $afterHeading += $newline.Length
        $lead = ''
    }
    $blockText = ($Block -split "`n") -join $newline
    $updated = $text.Substring(0, $afterHeading) + $lead + $blockText + $newline + $newline + $text.Substring($afterHeading)
    [System.IO.File]::WriteAllText($tracker, $updated, (New-Object System.Text.UTF8Encoding($false)))
}

# Before any deletion: make sure vm/ holds the copies the executed rows resolve at
# configure time. build/vm/ is the legacy location and the sibling debug builds are
# what the CMakeLists fall back to on Windows; either is a valid source, vm/ is the
# durable one because it survives a gate that deletes build/.
function Restore-VmCopies {
    $vmDir = Join-Path $script:Root 'vm'
    $specs = @(
        [pscustomobject]@{ Name = 'krc_kr32.exe'; Sources = @('build/vm/krc_kr32.exe', '../kr32/build/windows-msvc/Debug/kr32.exe'); Extras = @('SDL2.dll') }
        [pscustomobject]@{ Name = 'krc_kr16.exe'; Sources = @('build/vm/krc_kr16.exe', '../kr16/build/windows-ninja/kr16.exe'); Extras = @() }
        [pscustomobject]@{ Name = 'kr232.exe'; Sources = @('build/vm/kr232.exe', '../kr232/build/windows-msvc/kr232.exe'); Extras = @('kr232-dis.exe') }
        [pscustomobject]@{ Name = 'kr216.exe'; Sources = @('build/vm/kr216.exe', '../kr216/build/windows-msvc-debug/tools/kr216-emu/Debug/kr216.exe'); Extras = @() }
    )
    $missing = @()
    $missingExtras = @()
    foreach ($spec in $specs) {
        $target = Join-Path $vmDir $spec.Name
        $searchDirs = @()
        foreach ($candidate in $spec.Sources) {
            $searchDirs += Split-Path -Parent ([System.IO.Path]::GetFullPath((Join-Path $script:Root $candidate)))
        }
        if (Test-Path -LiteralPath $target -PathType Leaf) {
            Write-Gate "vm/ already holds $($spec.Name)"
        } else {
            $source = ''
            foreach ($candidate in $spec.Sources) {
                $full = [System.IO.Path]::GetFullPath((Join-Path $script:Root $candidate))
                if (Test-Path -LiteralPath $full -PathType Leaf) { $source = $full; break }
            }
            if (-not $source) {
                $missing += $spec.Name
            } else {
                Write-Action "copy $source -> $target"
                if (-not $script:WhatIf) {
                    New-Item -ItemType Directory -Force $vmDir | Out-Null
                    Copy-Item -LiteralPath $source -Destination $target -Force
                }
            }
        }
        # The companion files are restored even when the binary was already in
        # vm/: without kr232-dis.exe the configure treats the emulator as an error
        # rather than registering fewer rows, and without SDL2.dll the kr32
        # executed rows launch and die.
        foreach ($extra in $spec.Extras) {
            $extraTarget = Join-Path $vmDir $extra
            if (Test-Path -LiteralPath $extraTarget -PathType Leaf) { continue }
            $extraSource = ''
            foreach ($dir in $searchDirs) {
                $candidateExtra = Join-Path $dir $extra
                if (Test-Path -LiteralPath $candidateExtra -PathType Leaf) { $extraSource = $candidateExtra; break }
            }
            if (-not $extraSource) {
                $missingExtras += $extra
                continue
            }
            Write-Action "copy $extraSource -> $extraTarget"
            if (-not $script:WhatIf) {
                New-Item -ItemType Directory -Force $vmDir | Out-Null
                Copy-Item -LiteralPath $extraSource -Destination $extraTarget -Force
            }
        }
    }
    if ($missing.Count -gt 0) {
        $reason = "vm/ is missing $($missing -join ', ') and no copy was found under build/vm/ or the sibling debug builds. " +
            "The compiler's executed rows would silently leave the suite, which reads as 'the suite got smaller' rather than as a failure. " +
            "Build the four VM debug trees, or put the binaries in $vmDir named krc_kr32.exe, krc_kr16.exe, kr232.exe and kr216.exe " +
            "(with SDL2.dll beside krc_kr32.exe and kr232-dis.exe beside kr232.exe)."
        if ($script:WhatIf) { Add-PredictedRefusal $reason } else { Stop-CleanGate $reason }
    }
    if ($missing.Count -eq 0 -and $missingExtras.Count -gt 0) {
        # Only meaningful when the binaries themselves are complete; otherwise the
        # refusal above already names the whole set.
        $reason = "vm/ is missing $($missingExtras -join ', ') beside the VM binaries it holds. " +
            "kr232-dis.exe is required by the kr232 round-trip rows, and SDL2.dll is loaded by krc_kr32.exe when it starts; " +
            "copy them from the corresponding sibling build directory into $vmDir."
        if ($script:WhatIf) { Add-PredictedRefusal $reason } else { Stop-CleanGate $reason }
    }
}

function Invoke-CleanGate {
    $script:Root = Split-Path -Parent $PSScriptRoot
    $script:Family = Split-Path -Parent $script:Root
    $script:WhatIf = [bool]$WhatIf
    $script:SkipArm64 = -not $IncludeArm64
    $script:Record = [bool]$Record
    $script:PredictedRefusal = $false
    $script:HeadSha = ''
    $script:WslHome = ''
    $script:WslRoot = ''
    $script:RemoteHome = ''
    $started = Get-Date
    # The record's timestamp is when the gate's builds start, not when the record
    # is written: it identifies which gate this is.
    $script:Stamp = $started.ToString('yyyy-MM-ddTHH:mm:sszzz')
    $script:LogDir = Join-Path $script:Root ('build/gate-clean/' + $started.ToString('yyyyMMdd-HHmmss'))

    if (-not (Test-Path -LiteralPath (Join-Path $script:Root 'CMakeLists.txt'))) {
        Stop-CleanGate "this script is not in the krcompiler checkout: no CMakeLists.txt at $($script:Root)"
    }
    Write-Gate "clean gate for $($script:Root)"
    if ($script:WhatIf) {
        Write-Gate '-WhatIf: printing the plan; nothing will be deleted, built, tested, contacted or written'
    }

    # ---- (a) clean tree and prerequisites -------------------------------------
    Write-Host ''
    Write-Gate '== (a) clean working tree and prerequisites'
    $problems = New-Object System.Collections.Generic.List[string]

    $git = Get-Command git -ErrorAction SilentlyContinue
    if (-not $git) {
        $problems.Add('git is not on PATH; the clean-tree check and the revision record need it')
    } else {
        $headSha = (& git -C $script:Root rev-parse --short HEAD 2>$null | Out-String).Trim()
        if ($LASTEXITCODE -ne 0 -or -not $headSha) {
            $problems.Add("git cannot read HEAD in $($script:Root); the gate records a revision and needs a git working tree")
        } else {
            $script:HeadSha = $headSha
        }
        $dirty = Get-WorkTreePaths
        if (-not $dirty.Ok) {
            $problems.Add("git cannot read the working tree status in $($script:Root)")
        } elseif ($dirty.Paths.Count -gt 0) {
            $problems.Add("the working tree is not clean ($($dirty.Paths.Count) path(s): $(Format-PathList $dirty.Paths)). " +
                "Commit or stash the batch first: a clean gate is evidence for a committed revision, not for uncommitted work")
        }
    }

    if (-not (Get-Command pwsh -ErrorAction SilentlyContinue)) {
        $problems.Add('pwsh is not on PATH; scripts/gate-windows.ps1 and ../kr232/scripts/check-arm64.ps1 are PowerShell scripts')
    }
    $windowsGate = Join-Path $script:Root 'scripts/gate-windows.ps1'
    if (-not (Test-Path -LiteralPath $windowsGate -PathType Leaf)) {
        $problems.Add("the Windows gate is missing: $windowsGate")
    }
    $linuxGate = Join-Path $script:Root 'scripts/gate-linux.sh'
    if (-not (Test-Path -LiteralPath $linuxGate -PathType Leaf)) {
        $problems.Add("the Linux gate is missing: $linuxGate")
    }

    $wsl = Get-Command wsl.exe -ErrorAction SilentlyContinue
    if (-not $wsl) {
        $problems.Add('wsl.exe is not on PATH; the Linux x64 gate runs in WSL')
    } else {
        $wslRoot = ConvertTo-WslPath $script:Root
        if (-not $wslRoot) {
            $problems.Add("the repository at $($script:Root) is not on a drive WSL mounts; the Linux gate needs the /mnt/<drive> path of this checkout")
        } else {
            $script:WslRoot = $wslRoot
            $homeOutput = (& wsl.exe -e bash -c 'printf "%s" "$HOME"' 2>&1 | Out-String)
            $wslHome = $homeOutput.Trim()
            if ($LASTEXITCODE -ne 0 -or $wslHome -notmatch '^/') {
                $problems.Add("WSL is not usable ('wsl.exe -e bash -c ...' exited $LASTEXITCODE): $(($homeOutput -split "`n" | Where-Object { $_.Trim() } | Select-Object -Last 1))")
            } else {
                $script:WslHome = $wslHome
                & wsl.exe -e bash -c "command -v rsync >/dev/null 2>&1 && test -d $(ConvertTo-ShQuote $wslRoot)"
                if ($LASTEXITCODE -ne 0) {
                    $problems.Add("WSL cannot see $wslRoot or has no rsync; the Linux gate mirrors this checkout into $wslHome/mirrors and needs both")
                }
                # gate-linux.sh refreshes the mirror itself, and its mirror tools
                # find the source by exactly one /mnt/c/Users/*/repos/<repo>. Any
                # other count stops that refresh with its own message.
                $sourceCount = (& wsl.exe -e bash -c 'ls -d /mnt/c/Users/*/repos/krcompiler 2>/dev/null | wc -l' 2>&1 | Out-String).Trim()
                if ($sourceCount -ne '1') {
                    $problems.Add("the WSL mirror tool finds this checkout's source by the single path /mnt/c/Users/*/repos/krcompiler and found $sourceCount; move the checkout or refresh the mirror by hand before running this gate")
                }
            }
        }
    }

    if (-not $script:SkipArm64) {
        $haveSsh = [bool](Get-Command ssh -ErrorAction SilentlyContinue)
        if (-not $haveSsh) { $problems.Add('ssh is not on PATH; the ARM64 checks run over SSH') }
        if (-not (Get-Command scp -ErrorAction SilentlyContinue)) { $problems.Add('scp is not on PATH; ../kr232/scripts/check-arm64.ps1 copies its remote script with scp') }
        $arm64Gate = Join-Path $script:Family 'kr232/scripts/check-arm64.ps1'
        if (-not (Test-Path -LiteralPath $arm64Gate -PathType Leaf)) {
            $problems.Add("the ARM64 gate is missing: $arm64Gate (BitWhiz ARM64 testing is suspended; omit -IncludeArm64 to skip it)")
        }
        if (-not $script:WhatIf -and $haveSsh) {
            # echo rather than printf: a PowerShell single-quoted string carries
            # backticks literally, and a backtick inside a remote double quote is
            # command substitution to bash.
            $probe = 'echo "$HOME"; for r in krcompiler kr32 kr16 kr232 kr216 krdbg; do test -d "$HOME/repos/$r" || echo "missing:$r"; done'
            $probeOutput = @(& ssh -o BatchMode=yes -o ConnectTimeout=10 $Arm64Target $probe 2>&1)
            $probeCode = $LASTEXITCODE
            $lines = @($probeOutput | ForEach-Object { "$_".Trim() } | Where-Object { $_ })
            if ($probeCode -ne 0) {
                $problems.Add("the ARM64 host '$Arm64Target' is not reachable over SSH in BatchMode (exit $probeCode): $(($lines | Select-Object -Last 1))")
            } elseif ($lines.Count -eq 0 -or $lines[0] -notmatch '^/') {
                $problems.Add("the SSH probe on '$Arm64Target' returned no home directory: $($lines -join ' ')")
            } else {
                $script:RemoteHome = $lines[0]
                $missingCheckouts = @($lines | Where-Object { $_.StartsWith('missing:') } | ForEach-Object { $_.Substring('missing:'.Length) })
                if ($missingCheckouts.Count -gt 0) {
                    $problems.Add("the ARM64 host '$Arm64Target' is missing checkout(s) under $($script:RemoteHome)/repos: $($missingCheckouts -join ', ')")
                }
            }
        }
    }

    if ($problems.Count -gt 0) {
        foreach ($problem in $problems) {
            if ($script:WhatIf) { Add-PredictedRefusal $problem } else { Write-Host "clean-gate: REFUSED: $problem" -ForegroundColor Red }
        }
        if (-not $script:WhatIf) {
            Write-Host 'clean-gate: nothing was deleted, built, tested or written.' -ForegroundColor Red
            exit 1
        }
    } else {
        Write-Gate "clean tree at $($script:HeadSha)"
    }

    # ---- (f) VM copies the deletion would remove ------------------------------
    Write-Host ''
    Write-Gate '== (f) VM copies the executed rows need (before the build trees are deleted)'
    Restore-VmCopies
    $linuxVmNote = '`vm/` carries no Linux-native VM binaries, so the WSL rows register the unit suite only'
    if (Test-Path -LiteralPath (Join-Path $script:Root 'vm/krc_kr32') -PathType Leaf) { $linuxVmNote = '' }

    # ---- (b) Windows clean builds --------------------------------------------
    Write-Host ''
    Write-Gate '== (b) Windows clean build trees and scripts/gate-windows.ps1'
    foreach ($leaf in @('windows-msvc-debug', 'windows-msvc-release')) { Remove-BuildTree $leaf }
    $windowsLog = Join-Path $script:LogDir 'windows.log'
    $windowsExit = Invoke-NativeLogged -FilePath 'pwsh' `
        -Arguments @('-NoProfile', '-File', $windowsGate) `
        -LogPath $windowsLog -Label 'scripts/gate-windows.ps1 (windows-msvc-debug + windows-msvc-release)'

    # ---- (c) WSL Linux x64 clean builds --------------------------------------
    Write-Host ''
    Write-Gate '== (c) WSL mirror build trees and scripts/gate-linux.sh --sanitize'
    $mirrorBase = if ($script:WslHome) { "$($script:WslHome)/mirrors" } else { '~/mirrors' }
    $mirrorBuilds = @(foreach ($repo in $FamilyRepos) { "$mirrorBase/$repo/build" })
    foreach ($path in $mirrorBuilds) {
        $allowed = '^' + [regex]::Escape($mirrorBase) + '/(krcompiler|kr32|kr16|kr232|kr216|krdbg)/build$'
        if ($script:WslHome -and $path -notmatch $allowed) {
            Stop-CleanGate "refusing to delete '$path': it is not a WSL mirror build tree under $mirrorBase"
        }
    }
    Write-Action "delete (WSL): $($mirrorBuilds -join ', ')"
    $mirrorDeleteCommand = 'rm -rf -- ' + (($mirrorBuilds | ForEach-Object { ConvertTo-ShQuote $_ }) -join ' ')
    if (-not $script:WhatIf) {
        Write-Gate "run wsl.exe -e bash -c $mirrorDeleteCommand"
        & wsl.exe -e bash -c $mirrorDeleteCommand
        if ($LASTEXITCODE -ne 0) { Stop-CleanGate "deleting the WSL mirror build trees failed (exit $LASTEXITCODE): wsl.exe -e bash -c $mirrorDeleteCommand" }
    } else {
        Write-Plan "run wsl.exe -e bash -c $mirrorDeleteCommand"
    }
    # ulimit -s unlimited is the documented workaround for GCC 15's intermittent
    # garbage-collector segfault in this WSL image; the gate script itself caps the
    # job count at eight.
    $linuxScript = "ulimit -s unlimited 2>/dev/null || true; cd $(ConvertTo-ShQuote $script:WslRoot) && bash scripts/gate-linux.sh --sanitize"
    $linuxLog = Join-Path $script:LogDir 'linux.log'
    $linuxExit = Invoke-NativeLogged -FilePath 'wsl.exe' `
        -Arguments @('-e', 'bash', '-c', $linuxScript) `
        -LogPath $linuxLog -Label 'scripts/gate-linux.sh --sanitize (linux-gcc-debug, linux-gcc-release, linux-clang-debug, linux-sanitize)'

    # ---- (d) ARM64 BitWhiz clean builds --------------------------------------
    Write-Host ''
    Write-Gate '== (d) BitWhiz build trees and ../kr232/scripts/check-arm64.ps1'
    $arm64Log = Join-Path $script:LogDir 'arm64.log'
    $arm64Exit = $null
    if ($script:SkipArm64) {
        Write-Gate 'skipped: BitWhiz ARM64 testing is suspended as of 2026-12-01; pass -IncludeArm64 to run it'
    } else {
        $remoteBase = if ($script:RemoteHome) { "$($script:RemoteHome)/repos" } else { '~/repos' }
        $remoteBuilds = @(foreach ($repo in $FamilyRepos) { "$remoteBase/$repo/build" })
        foreach ($path in $remoteBuilds) {
            $allowed = '^' + [regex]::Escape($remoteBase) + '/(krcompiler|kr32|kr16|kr232|kr216|krdbg)/build$'
            if ($script:RemoteHome -and $path -notmatch $allowed) {
                Stop-CleanGate "refusing to delete '$path': it is not a BitWhiz checkout build tree under $remoteBase"
            }
        }
        $sshCommand = 'rm -rf -- ' + (($remoteBuilds | ForEach-Object { ConvertTo-ShQuote $_ }) -join ' ')
        Write-Action "delete (ssh $Arm64Target): $($remoteBuilds -join ', ')"
        if (-not $script:WhatIf) {
            Write-Gate "run ssh -o BatchMode=yes $Arm64Target $sshCommand"
            & ssh -o BatchMode=yes $Arm64Target $sshCommand
            if ($LASTEXITCODE -ne 0) { Stop-CleanGate "deleting the BitWhiz build trees failed (exit $LASTEXITCODE): ssh $Arm64Target $sshCommand" }
        } else {
            Write-Plan "run ssh -o BatchMode=yes $Arm64Target $sshCommand"
            Write-Plan 'the ARM64 host was not contacted: its home, checkout paths and reachability are unverified in a dry run'
        }
        $arm64Gate = Join-Path $script:Family 'kr232/scripts/check-arm64.ps1'
        $arm64Exit = Invoke-NativeLogged -FilePath 'pwsh' `
            -Arguments @('-NoProfile', '-File', $arm64Gate) `
            -LogPath $arm64Log -Label '../kr232/scripts/check-arm64.ps1 (BitWhiz ARM64)'
    }

    # ---- (e) the record block ------------------------------------------------
    Write-Host ''
    Write-Gate '== (e) clean-gate record'
    $windowsRows = Get-GateRows -Presets @('windows-msvc-debug', 'windows-msvc-release') -LogPath $windowsLog -ExitCode $windowsExit -NotRunText 'not run (-WhatIf)'
    $linuxRows = Get-GateRows -Presets @('linux-gcc-debug', 'linux-gcc-release', 'linux-clang-debug', 'linux-sanitize') -LogPath $linuxLog -ExitCode $linuxExit -NotRunText 'not run (-WhatIf)'
    $arm64Rows = Get-Arm64Rows -ExitCode $arm64Exit -LogPath $arm64Log
    # A gate that failed on a check outside the preset loop (the staged-sysroot
    # check, for example) has no FAIL line naming a preset; say so rather than
    # showing every row PASS beside a failed run.
    if ($null -ne $windowsExit -and $windowsExit -ne 0 -and -not @($windowsRows | Where-Object { $_.Text -eq 'FAIL' }).Count) {
        $windowsRows += [pscustomobject]@{ Label = 'windows gate'; Text = "FAIL (scripts/gate-windows.ps1 exited $windowsExit)" }
    }
    if ($null -ne $linuxExit -and $linuxExit -ne 0 -and -not @($linuxRows | Where-Object { $_.Text -eq 'FAIL' }).Count) {
        $linuxRows += [pscustomobject]@{ Label = 'linux gate'; Text = "FAIL (scripts/gate-linux.sh exited $linuxExit)" }
    }

    $notVerified = @()
    if ($script:SkipArm64) { $notVerified += 'Linux ARM64 (BitWhiz ARM64 testing is suspended as of 2026-12-01; -IncludeArm64 runs it)' }
    $notVerified += 'the family gate (`../kr232/scripts/check-family.ps1`), which this script does not run'
    if ($linuxVmNote) { $notVerified += "the Linux executed rows ($linuxVmNote)" }
    $arm64Facts = @{}
    if ($null -ne $arm64Exit) { $arm64Facts = Get-Arm64Facts -LogPath $arm64Log }
    $arm64Rev = $arm64Facts['META.rev']
    if ($arm64Rev -and $script:HeadSha -and $arm64Rev -ne $script:HeadSha) {
        $notVerified += "the local revision $($script:HeadSha) on ARM64 (BitWhiz tested its own pull, $arm64Rev)"
    }

    $title = if ($script:SkipArm64) { 'clean gate (Windows + Linux x64; ARM64 suspended)' } else { 'clean gate (Windows + Linux x64 + ARM64)' }
    if ($script:WhatIf) {
        $revisionText = "$($script:HeadSha) (dry run; a real run needs this revision committed and the tree clean)"
        $prose = 'This block is the dry-run form of the record: no build tree was deleted, no gate ran and nothing was written.'
    } else {
        $revisionText = "$($script:HeadSha) (the committed tree the gate ran from; the working tree was clean when it started)"
        $proseParts = @(
            'This clean gate deleted the Windows, WSL Linux and BitWhiz build trees first, so every configuration configured from scratch:',
            'windows-msvc-debug and windows-msvc-release through scripts/gate-windows.ps1 (including the release archive check),',
            'the four Linux x64 presets through scripts/gate-linux.sh --sanitize in the WSL mirror, and the BitWhiz checks through',
            '../kr232/scripts/check-arm64.ps1.'
        )
        if ($script:SkipArm64) { $proseParts = @(
            'This clean gate deleted the Windows and WSL Linux build trees first, so those configurations configured from scratch:',
            'windows-msvc-debug and windows-msvc-release through scripts/gate-windows.ps1 (including the release archive check),',
            'the four Linux x64 presets through scripts/gate-linux.sh --sanitize in the WSL mirror; the ARM64 BitWhiz checks are suspended (2026-12-01) and were not run.'
        ) }
        if ($arm64Rev -and $script:HeadSha -and $arm64Rev -ne $script:HeadSha) {
            $proseParts += "BitWhiz tested its own fast-forward pull at $arm64Rev, not the local revision $($script:HeadSha)."
        }
        $proseParts += 'The family gate was not part of this run.'
        $prose = ($proseParts -join ' ')
    }
    $block = New-GateRecord -Stamp $script:Stamp -Title $title -Revision $revisionText `
        -WindowsRows $windowsRows -LinuxRows $linuxRows -Arm64Rows $arm64Rows `
        -NotVerified $notVerified -Prose $prose
    Write-Host ''
    Write-Host '--- record block ---------------------------------------------------------'
    Write-Host $block
    Write-Host '--------------------------------------------------------------------------'

    if ($script:Record) {
        $tracker = Join-Path $script:Root 'implementation.md'
        if ($script:WhatIf) {
            Write-Plan "append the block to $tracker under the '## Gate verification' heading"
        } else {
            Add-GateRecord -Block $block
            Write-Gate "appended the record to $tracker"
        }
    } else {
        Write-Gate 'implementation.md was not modified; pass -Record to append the block'
    }
    if (-not $script:SkipArm64 -and -not $script:WhatIf -and $null -ne $arm64Exit -and $arm64Exit -eq 0) {
        Write-Gate 'check-arm64.ps1 wrote its tester-log entry to docs/arm64-test-log.md; commit it with the record'
    }
    if (-not $script:WhatIf) {
        Write-Gate 'record note: add one sentence to the block saying what the batch covers and anything that disturbed the run, then commit it'
    }

    # ---- exit ----------------------------------------------------------------
    $failures = @()
    if ($null -ne $windowsExit -and $windowsExit -ne 0) { $failures += 'windows' }
    if ($null -ne $linuxExit -and $linuxExit -ne 0) { $failures += 'linux' }
    if ($null -ne $arm64Exit -and $arm64Exit -ne 0) { $failures += 'arm64' }
    Write-Host ''
    if ($script:WhatIf) {
        Write-Gate '-WhatIf: nothing was deleted, built, tested or written'
        if ($script:PredictedRefusal) {
            Write-Gate '-WhatIf: the plan contains a prediction that a real run would refuse before the first deletion; fix what it names and re-run'
        }
        exit 0
    }
    if ($failures.Count -gt 0) {
        Write-Gate "FAIL ($($failures -join ', ')); the record above names them"
        exit 1
    }
    Write-Gate 'PASS'
    exit 0
}

# Dot-sourcing the script defines the functions and runs nothing, which is how the
# record formatter is exercised without a build; a normal invocation runs the gate.
if ($MyInvocation.InvocationName -ne '.') {
    Invoke-CleanGate
}
