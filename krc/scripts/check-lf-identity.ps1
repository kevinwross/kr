<#
.SYNOPSIS
    Proves that the staged sysroot is byte-identical from fresh LF checkouts on
    Windows, in WSL, and (optionally) on the BitWhiz ARM64 host.

.DESCRIPTION
    A Windows checkout checks out text with CRLF unless .gitattributes pins the
    path to eol=lf. The staged sysroot copies those files, so a stale checkout
    stages CRLF headers even though the KROs built from them are identical. This
    script builds the guarantee end to end:

      1. Refuse unless the source working tree is clean; the check is only
         meaningful from a revision, not from half-edited files.
      2. Clone the source into a caller-supplied scratch directory with
         core.autocrlf=false, and verify with `git ls-files --eol` that every
         path under sysroot/ and targets/ that carries an eol=lf attribute is
         checked out LF.
      3. Build only the staged-runtime targets (krc_target_runtime_kr32,
         krc_target_runtime_kr16, krc_target_runtime_kr232), write a sorted
         manifest of the staged sysroot (`<sha256>  <relative path>`, LF, no
         absolute paths), and repeat the same steps from a fresh clone in WSL.
      4. Compare Windows and WSL manifests byte for byte. Unless -SkipArm64 is
         given, repeat on BitWhiz over SSH (the checkout at ~/repos/krcompiler,
         fetched to the same revision, built with an existing Linux preset, then
         restored to its branch) and compare that manifest too.

    The script never builds in, or points a clone at, the caller's working tree:
    every clone lives under -WorkDir (Windows) and under a mirrored directory
    under $HOME in WSL. Manifests are kept under <WorkDir>/manifests so a gate
    record can cite them; the clones are removed on success and kept on failure
    for diagnosis. The current tree is never configured or built.

    -AttributesFile applies an uncommitted .gitattributes to both clones before
    they are checked out, then renormalises only the paths whose checkout no
    longer matches the attribute. It exists to test an attribute change before
    it is committed; the default path uses the committed attributes.

.PARAMETER WorkDir
    Scratch directory for the Windows clone and the manifests. Must not be the
    source tree or inside it. Created when missing.

.PARAMETER Source
    Repository to clone. Defaults to the repository this script lives in.

.PARAMETER AttributesFile
    Optional .gitattributes overlaid onto both clones, then renormalised.

.PARAMETER SkipArm64
    Skip the BitWhiz/ARM64 comparison. Windows and WSL are still compared.

.PARAMETER BitWhizHost
    SSH host alias for the ARM64 machine. Defaults to `bitwhiz`.

.PARAMETER WslDistro
    WSL distribution name. Defaults to the registered default distribution.

.EXAMPLE
    pwsh -File scripts/check-lf-identity.ps1 -WorkDir C:\scratch\lf-identity -WhatIf

.EXAMPLE
    pwsh -File scripts/check-lf-identity.ps1 -WorkDir C:\scratch\lf-identity

.EXAMPLE
    # Test an uncommitted attribute change from a clean clone of the revision.
    pwsh -File scripts/check-lf-identity.ps1 -WorkDir C:\scratch\lf-identity `
        -Source C:\scratch\clean-source -AttributesFile .gitattributes

.NOTES
    Exit codes: 0 identical (or a -WhatIf plan), 1 any difference or failed step,
    2 refused before doing anything. Requires git, CMake with the
    windows-msvc-debug preset, and WSL with the linux-gcc-debug preset. The
    BitWhiz leg additionally requires ssh/scp and its checkout. A -WorkDir under
    %TEMP% makes MSBuild print MSB8029 (intermediate directory under the
    Temporary directory); it is an advisory from MSBuild, not a compiler warning,
    and a directory outside %TEMP% avoids it. The ARM64 leg retries a single SSH
    transport failure (ssh exit 255, a Wi-Fi machine) but never retries a failed
    check: a remote command's own non-zero exit is reported as a failure.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$WorkDir,
    [string]$Source = '',
    [string]$AttributesFile = '',
    [switch]$SkipArm64,
    [string]$BitWhizHost = 'bitwhiz',
    [string]$WslDistro = '',
    [switch]$WhatIf
)

$ErrorActionPreference = 'Stop'

$script:ExitDifference = 1
$script:ExitRefusal = 2
$script:ExitFailure = 3

$script:WindowsPreset = 'windows-msvc-debug'
$script:WslPreset = 'linux-gcc-debug'
$script:StagedTargets = @(
    'krc_target_runtime_kr32',
    'krc_target_runtime_kr16',
    'krc_target_runtime_kr232')
$script:BitWhizRepo = 'repos/krcompiler'

# ---------------------------------------------------------------- utilities ---

function Stop-Refusal([string]$Reason) {
    Write-Host "check-lf-identity: REFUSED: $Reason" -ForegroundColor Red
    exit $script:ExitRefusal
}

function Assert-Exit([string]$Label) {
    if ($LASTEXITCODE -ne 0) {
        throw "$Label failed (exit $LASTEXITCODE)"
    }
}

function Require-Tool([string]$Name) {
    if (-not (Get-Command $Name -ErrorAction SilentlyContinue)) {
        throw "required tool '$Name' is not on PATH"
    }
}

function Resolve-PathValue([string]$Value, [string]$Base) {
    $candidate = if ([System.IO.Path]::IsPathRooted($Value)) { $Value } else { Join-Path $Base $Value }
    return [System.IO.Path]::GetFullPath($candidate)
}

function Test-PathInside([string]$Child, [string]$Parent) {
    $childPath = $Child.TrimEnd('\', '/')
    $parentPath = $Parent.TrimEnd('\', '/')
    if ($childPath.Equals($parentPath, [System.StringComparison]::OrdinalIgnoreCase)) { return $true }
    $prefix = $parentPath + [System.IO.Path]::DirectorySeparatorChar
    return $childPath.StartsWith($prefix, [System.StringComparison]::OrdinalIgnoreCase)
}

# A path embedded in a generated bash script is single-quoted, so a quote in the
# path itself must close, escape and reopen the quoting.
function Format-BashSingle([string]$Value) {
    return "'" + $Value.Replace("'", "'\''") + "'"
}

function Find-Cmake {
    $bundled = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
    if (Test-Path -LiteralPath $bundled) { return $bundled }
    $command = Get-Command cmake -ErrorAction SilentlyContinue
    if (-not $command) { throw "cmake was not found on PATH or in the Visual Studio install" }
    return $command.Source
}

# Parses `git ls-files --eol` output and reports the paths whose working-tree
# checkout does not match their eol attribute. `attr/` precedes a tab; the
# worktree and index fields are the two leading whitespace-separated columns.
function Get-EolReport([string]$Clone) {
    $total = 0
    $bad = [System.Collections.Generic.List[string]]::new()
    foreach ($line in @(& git -C $Clone ls-files --eol -- sysroot targets)) {
        if ($line -notmatch '^(i/\S+)\s+(w/\S+)\s+attr/([^\t]*)\t(.+)$') { continue }
        $indexEol = $Matches[1]
        $worktreeEol = $Matches[2]
        $attributes = $Matches[3]
        $path = $Matches[4]
        if ($attributes -match '(?<![^\s])eol=(lf|crlf)(?![^\s])') {
            $expected = $Matches[1]
        } else {
            continue
        }
        $total++
        if ($expected -eq 'lf') {
            if ($indexEol -ne 'i/lf' -or $worktreeEol -ne 'w/lf') { $bad.Add($path) }
        } elseif ($worktreeEol -ne 'w/crlf') {
            $bad.Add($path)
        }
    }
    return [pscustomobject]@{ Total = $total; Bad = $bad }
}

function Assert-StagedInputsLf([string]$Clone, [string]$Label) {
    $report = Get-EolReport $Clone
    if ($report.Total -eq 0) {
        throw "${Label}: no tracked path under sysroot/ or targets/ carries an eol=lf attribute; the .gitattributes rules are missing"
    }
    if ($report.Bad.Count -gt 0) {
        $sample = ($report.Bad | Select-Object -First 5) -join ', '
        throw "${Label}: $($report.Bad.Count) of $($report.Total) eol=lf paths are not checked out LF (first: $sample)"
    }
    Write-Host "check-lf-identity: $Label staged inputs: $($report.Total) eol=lf paths checked out LF"
}

# Overlays an attributes file and re-checks out only the paths whose worktree
# EOL now disagrees with the attribute, so an attribute-only change does not
# rewrite sources that were already correct.
function Repair-EolCheckout([string]$Clone, [string]$Attributes) {
    Copy-Item -LiteralPath $Attributes -Destination (Join-Path $Clone '.gitattributes') -Force
    $report = Get-EolReport $Clone
    if ($report.Bad.Count -gt 0) {
        foreach ($relative in $report.Bad) {
            Remove-Item -LiteralPath (Join-Path $Clone $relative) -Force
        }
        for ($start = 0; $start -lt $report.Bad.Count; $start += 50) {
            $take = [Math]::Min(50, $report.Bad.Count - $start)
            $literal = @($report.Bad.GetRange($start, $take) | ForEach-Object { ":(literal)$_" })
            & git -C $Clone checkout -- @literal
            Assert-Exit "git checkout of renormalised paths"
        }
        $after = Get-EolReport $Clone
        if ($after.Bad.Count -gt 0) {
            throw "renormalisation did not produce LF for $($after.Bad.Count) path(s) (first: $($after.Bad[0]))"
        }
    }
    Write-Host "check-lf-identity: renormalised $($report.Bad.Count) path(s) to the attributes overlay"
}

# The manifest is the comparison unit: one line per staged file,
# `<sha256>  <relative path>`, relative to the stage directory, forward slashes,
# LF endings, sorted ordinally so Windows and Linux produce the same bytes.
function Write-StageManifest([string]$StageDir, [string]$OutFile) {
    $sysroot = Join-Path $StageDir 'sysroot'
    if (-not (Test-Path -LiteralPath $sysroot)) {
        throw "no staged sysroot at '$sysroot'"
    }
    $prefix = $sysroot.TrimEnd('\', '/') + [System.IO.Path]::DirectorySeparatorChar
    $relativePaths = @(
        Get-ChildItem -LiteralPath $sysroot -Recurse -File | ForEach-Object {
            'sysroot/' + $_.FullName.Substring($prefix.Length).Replace('\', '/')
        })
    if ($relativePaths.Count -eq 0) { throw "staged sysroot '$sysroot' is empty" }
    $sorted = [string[]]$relativePaths
    [System.Array]::Sort($sorted, [System.StringComparer]::Ordinal)
    $builder = [System.Text.StringBuilder]::new()
    foreach ($relative in $sorted) {
        if ($relative.StartsWith('/') -or $relative -match '^[A-Za-z]:') {
            throw "manifest path '$relative' is absolute"
        }
        $full = Join-Path $StageDir ($relative.Replace('/', '\'))
        $hash = (Get-FileHash -LiteralPath $full -Algorithm SHA256).Hash.ToLowerInvariant()
        [void]$builder.Append($hash).Append('  ').Append($relative).Append("`n")
    }
    [System.IO.File]::WriteAllText($OutFile, $builder.ToString(), [System.Text.UTF8Encoding]::new($false))
    $kro = @($sorted | Where-Object { $_ -match '^sysroot/kr[^/]+/lib/[^/]+\.kro$' }).Count
    $assembly = @($sorted | Where-Object { $_ -match '^sysroot/kr[^/]+/lib/[^/]+\.s$' }).Count
    $bits = @($sorted | Where-Object { $_ -match '^sysroot/kr[^/]+/include/bits/[^/]+\.h$' }).Count
    if ($kro -eq 0 -or $assembly -eq 0 -or $bits -eq 0) {
        throw "staged sysroot is missing an expected kind of file ($kro .kro, $assembly .s, $bits bits headers)"
    }
    Write-Host "check-lf-identity: manifest '$OutFile': $($sorted.Count) files ($kro .kro, $assembly .s, $bits generated bits headers)"
    return [pscustomobject]@{ Count = $sorted.Count; Kro = $kro; Assembly = $assembly; Bits = $bits }
}

function Read-Manifest([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path)) { throw "manifest '$Path' was not written" }
    $map = [System.Collections.Generic.Dictionary[string, string]]::new([System.StringComparer]::Ordinal)
    foreach ($line in [System.IO.File]::ReadAllLines($Path)) {
        if ($line.Length -eq 0) { continue }
        if ($line -notmatch '^([0-9a-f]{64})  (.+)$') {
            throw "manifest '$Path' has a line that is not '<sha256>  <relative path>': $line"
        }
        $path = $Matches[2]
        if ($path.StartsWith('/') -or $path -match '^[A-Za-z]:') {
            throw "manifest '$Path' contains an absolute path: $path"
        }
        $map[$path] = $Matches[1]
    }
    return $map
}

function Compare-Manifest([object]$Left, [object]$Right, [string]$LeftName, [string]$RightName) {
    $names = [System.Collections.Generic.SortedSet[string]]::new([System.StringComparer]::Ordinal)
    foreach ($key in $Left.Keys) { [void]$names.Add($key) }
    foreach ($key in $Right.Keys) { [void]$names.Add($key) }
    $same = 0
    $differing = [System.Collections.Generic.List[string]]::new()
    $onlyLeft = [System.Collections.Generic.List[string]]::new()
    $onlyRight = [System.Collections.Generic.List[string]]::new()
    foreach ($name in $names) {
        $inLeft = $Left.ContainsKey($name)
        $inRight = $Right.ContainsKey($name)
        if ($inLeft -and $inRight) {
            if ($Left[$name] -eq $Right[$name]) { $same++ } else { $differing.Add($name) }
        } elseif ($inLeft) {
            $onlyLeft.Add($name)
        } else {
            $onlyRight.Add($name)
        }
    }
    Write-Host ("check-lf-identity: {0} vs {1}: {2} artifacts, {3} identical, {4} differing, {5} only-{0}, {6} only-{1}" -f
        $LeftName, $RightName, $names.Count, $same, $differing.Count, $onlyLeft.Count, $onlyRight.Count)
    if ($differing.Count -gt 0) {
        Write-Host "check-lf-identity:   first differing path: $($differing[0])" -ForegroundColor Red
        foreach ($name in $differing | Select-Object -First 10) {
            Write-Host "check-lf-identity:   differs: $name" -ForegroundColor Red
        }
    }
    foreach ($name in $onlyLeft | Select-Object -First 10) {
        Write-Host "check-lf-identity:   only in ${LeftName}: $name" -ForegroundColor Red
    }
    foreach ($name in $onlyRight | Select-Object -First 10) {
        Write-Host "check-lf-identity:   only in ${RightName}: $name" -ForegroundColor Red
    }
    $first = ''
    if ($differing.Count -gt 0) { $first = $differing[0] }
    elseif ($onlyLeft.Count -gt 0) { $first = $onlyLeft[0] }
    elseif ($onlyRight.Count -gt 0) { $first = $onlyRight[0] }
    return [pscustomobject]@{
        Total = $names.Count
        Same = $same
        Differing = $differing.Count
        OnlyLeft = $onlyLeft.Count
        OnlyRight = $onlyRight.Count
        First = $first
    }
}

# ------------------------------------------------------------ WSL execution ---

$script:WslArgs = @()
if ($WslDistro) { $script:WslArgs = @('-d', $WslDistro) }

function Invoke-WslText([string]$Command) {
    $wslArgs = $script:WslArgs
    $output = & wsl.exe @wslArgs --exec sh -c $Command
    if ($LASTEXITCODE -ne 0) { throw "WSL command failed (exit $LASTEXITCODE): $Command" }
    return ($output -join "`n").Trim()
}

function Get-WslPath([string]$WindowsPath) {
    $wslArgs = $script:WslArgs
    $posix = (& wsl.exe @wslArgs --exec wslpath -u $WindowsPath) -join ''
    if ($LASTEXITCODE -ne 0) { throw "wslpath could not translate '$WindowsPath'" }
    return $posix.Trim()
}

function Invoke-WslScript([string]$Text, [string]$Label) {
    $wslArgs = $script:WslArgs
    $scriptFile = Join-Path ([System.IO.Path]::GetTempPath()) ("krc-lf-identity-{0}.sh" -f [guid]::NewGuid().ToString('N'))
    [System.IO.File]::WriteAllText($scriptFile, $Text.Replace("`r`n", "`n"), [System.Text.UTF8Encoding]::new($false))
    try {
        $posixScript = Get-WslPath $scriptFile
        Write-Host "check-lf-identity: $Label (WSL)"
        & wsl.exe @wslArgs --exec bash $posixScript
        if ($LASTEXITCODE -ne 0) { throw "$Label failed in WSL (exit $LASTEXITCODE)" }
    } finally {
        Remove-Item -LiteralPath $scriptFile -Force -ErrorAction SilentlyContinue
    }
}

# ------------------------------------------------------- BitWhiz execution ---

$script:SshOptions = @(
    '-o', 'BatchMode=yes',
    '-o', 'ConnectTimeout=15',
    '-o', 'ServerAliveInterval=60',
    '-o', 'ServerAliveCountMax=20')

# One transport retry. SSH uses exit 255 for a connection failure, not for a
# remote command's exit status, so a failed *check* is never retried: the ARM64
# host is a Wi-Fi machine and a dropped TCP connect is a fact about the network,
# not about the artifacts. Output is written to the host rather than captured so
# the caller receives only the exit code.
function Invoke-RemoteProgram([string]$Program, [string[]]$Arguments) {
    $options = $script:SshOptions
    for ($attempt = 1; $attempt -le 2; $attempt++) {
        $all = @($options) + @($Arguments)
        & $Program @all | Out-Host
        $code = $LASTEXITCODE
        if ($code -ne 255) { return $code }
        if ($attempt -lt 2) {
            Write-Warning "$Program to '$BitWhizHost' failed at the transport (exit 255); retrying once"
            Start-Sleep -Seconds 10
        }
    }
    return 255
}

function Invoke-RemoteScript([string]$Text, [string]$Label) {
    $scriptFile = Join-Path ([System.IO.Path]::GetTempPath()) ("krc-lf-identity-{0}.sh" -f [guid]::NewGuid().ToString('N'))
    [System.IO.File]::WriteAllText($scriptFile, $Text.Replace("`r`n", "`n"), [System.Text.UTF8Encoding]::new($false))
    $remoteScript = "/tmp/krc-lf-identity-{0}.sh" -f [guid]::NewGuid().ToString('N')
    try {
        $copyExit = Invoke-RemoteProgram 'scp' @('-q', $scriptFile, "${BitWhizHost}:$remoteScript")
        if ($copyExit -ne 0) { throw "scp to '$BitWhizHost' failed (exit $copyExit); is the host reachable?" }
        Write-Host "check-lf-identity: $Label (${BitWhizHost} over SSH)"
        $remoteExit = Invoke-RemoteProgram 'ssh' @($BitWhizHost, "sh '$remoteScript'")
        [void](Invoke-RemoteProgram 'ssh' @($BitWhizHost, "rm -f '$remoteScript'"))
        if ($remoteExit -ne 0) { throw "$Label failed on '$BitWhizHost' (exit $remoteExit)" }
    } finally {
        Remove-Item -LiteralPath $scriptFile -Force -ErrorAction SilentlyContinue
    }
}

# ---------------------------------------------------------- generated legs ---

# The WSL and BitWhiz legs are written as shell scripts and pushed to the host,
# so no path is ever re-quoted through an SSH or WSL command line. Placeholders
# are substituted with POSIX single-quoted literals.

$script:WslScriptTemplate = @'
set -eu
SOURCE=@SOURCE@
CLONE=@CLONE@
COMMIT=@COMMIT@
ATTRS=@ATTRS@
MANIFEST=@MANIFEST@
PRESET=@PRESET@
JOBS=@JOBS@
TARGETS="@TARGETS@"

log() { printf 'wsl: %s\n' "$*"; }

# Every tracked path under sysroot/ and targets/ that carries eol=lf must be
# checked out LF in both the index and the worktree.
assert_staged_lf() {
    clone=$1
    values=$(git -C "$clone" ls-files --eol -- sysroot targets | awk -F'\t' '
        {
            split($1, f, /[ ]+/);
            if (f[4] == "eol=lf") {
                total++;
                if (f[1] != "i/lf" || f[2] != "w/lf") { bad++ }
            }
        }
        END { printf "%d %d", total + 0, bad + 0 }
    ')
    set -- $values
    total=$1
    bad=$2
    if [ "$total" -eq 0 ]; then
        printf 'wsl: no eol=lf paths under sysroot/ or targets/\n' >&2
        return 1
    fi
    if [ "$bad" -ne 0 ]; then
        printf 'wsl: %d of %d eol=lf staged inputs are not checked out LF\n' "$bad" "$total" >&2
        return 1
    fi
    log "staged inputs: $total eol=lf paths checked out LF"
}

# Overlay an uncommitted .gitattributes and re-check out only the paths whose
# worktree EOL no longer matches the attribute.
renormalize() {
    clone=$1
    attrs=$2
    cp "$attrs" "$clone/.gitattributes"
    cd "$clone"
    need=$(mktemp)
    lfpaths=$(mktemp)
    : > "$need"
    git ls-files | git check-attr --stdin eol | sed -n 's/: eol: lf$//p' > "$lfpaths"
    while IFS= read -r f; do
        case "$(git ls-files --eol -- ":(literal)$f")" in
            i/lf*w/lf*) ;;
            *) printf '%s\n' "$f" >> "$need" ;;
        esac
    done < "$lfpaths"
    count=$(wc -l < "$need")
    if [ "$count" -gt 0 ]; then
        while IFS= read -r f; do rm -f -- "$f"; done < "$need"
        xargs -d '\n' -n 100 git checkout -- < "$need"
    fi
    rm -f "$need" "$lfpaths"
    log "renormalised $count path(s) to the attributes overlay"
}

manifest() {
    stage=$1
    out=$2
    if [ ! -d "$stage/sysroot" ]; then
        printf 'wsl: no staged sysroot at %s/sysroot\n' "$stage" >&2
        return 1
    fi
    (
        cd "$stage"
        find sysroot -type f | LC_ALL=C sort | while IFS= read -r f; do
            printf '%s  %s\n' "$(sha256sum -- "$f" | cut -d' ' -f1)" "$f"
        done > "$out"
    )
    log "manifest $out: $(wc -l < "$out") files"
}

log "removing the previous clone $CLONE"
rm -rf "$CLONE"
mkdir -p "$(dirname "$CLONE")"
git -c core.autocrlf=false clone -q "$SOURCE" "$CLONE"
git -C "$CLONE" config core.autocrlf false
actual=$(git -C "$CLONE" rev-parse HEAD)
if [ "$actual" != "$COMMIT" ]; then
    printf 'wsl: clone revision %s, expected %s\n' "$actual" "$COMMIT" >&2
    exit 1
fi
log "revision $actual"
if [ -n "$ATTRS" ]; then renormalize "$CLONE" "$ATTRS"; fi
assert_staged_lf "$CLONE"

cd "$CLONE"
ulimit -s unlimited
log "$(cmake --version | head -1)"
if ! cmake --preset "$PRESET" > /tmp/krc-lf-identity-wsl-configure.log 2>&1; then
    cat /tmp/krc-lf-identity-wsl-configure.log >&2
    rm -f /tmp/krc-lf-identity-wsl-configure.log
    exit 1
fi
rm -f /tmp/krc-lf-identity-wsl-configure.log
cmake --build --preset "$PRESET" --target $TARGETS --parallel "$JOBS"
compiler="$CLONE/build/$PRESET/host/bin/Debug/krc"
if [ -x "$compiler" ]; then log "compiler: $("$compiler" --version | head -1)"; fi
manifest "$CLONE/build/$PRESET/stage" "$MANIFEST"
'@

$script:BitWhizScriptTemplate = @'
set -eu
REPO="$HOME"/@REPO@
COMMIT=@COMMIT@
ATTRS=@ATTRS@
MANIFEST=@MANIFEST@
TARGETS="@TARGETS@"

log() { printf 'bitwhiz: %s\n' "$*"; }

assert_staged_lf() {
    clone=$1
    values=$(git -C "$clone" ls-files --eol -- sysroot targets | awk -F'\t' '
        {
            split($1, f, /[ ]+/);
            if (f[4] == "eol=lf") {
                total++;
                if (f[1] != "i/lf" || f[2] != "w/lf") { bad++ }
            }
        }
        END { printf "%d %d", total + 0, bad + 0 }
    ')
    set -- $values
    total=$1
    bad=$2
    if [ "$total" -eq 0 ]; then
        printf 'bitwhiz: no eol=lf paths under sysroot/ or targets/\n' >&2
        return 1
    fi
    if [ "$bad" -ne 0 ]; then
        printf 'bitwhiz: %d of %d eol=lf staged inputs are not checked out LF\n' "$bad" "$total" >&2
        return 1
    fi
    log "staged inputs: $total eol=lf paths checked out LF"
}

renormalize() {
    clone=$1
    attrs=$2
    cp "$attrs" "$clone/.gitattributes"
    cd "$clone"
    need=$(mktemp)
    lfpaths=$(mktemp)
    : > "$need"
    git ls-files | git check-attr --stdin eol | sed -n 's/: eol: lf$//p' > "$lfpaths"
    while IFS= read -r f; do
        case "$(git ls-files --eol -- ":(literal)$f")" in
            i/lf*w/lf*) ;;
            *) printf '%s\n' "$f" >> "$need" ;;
        esac
    done < "$lfpaths"
    count=$(wc -l < "$need")
    if [ "$count" -gt 0 ]; then
        while IFS= read -r f; do rm -f -- "$f"; done < "$need"
        xargs -d '\n' -n 100 git checkout -- < "$need"
    fi
    rm -f "$need" "$lfpaths"
    log "renormalised $count path(s) to the attributes overlay"
}

manifest() {
    stage=$1
    out=$2
    if [ ! -d "$stage/sysroot" ]; then
        printf 'bitwhiz: no staged sysroot at %s/sysroot\n' "$stage" >&2
        return 1
    fi
    (
        cd "$stage"
        find sysroot -type f | LC_ALL=C sort | while IFS= read -r f; do
            printf '%s  %s\n' "$(sha256sum -- "$f" | cut -d' ' -f1)" "$f"
        done > "$out"
    )
    log "manifest $out: $(wc -l < "$out") files"
}

cd "$REPO"
if [ -n "$(git status --porcelain)" ]; then
    printf 'bitwhiz: the checkout at %s is not clean; refusing to replace its branch state\n' "$REPO" >&2
    exit 3
fi
BRANCH=$(git symbolic-ref --short -q HEAD || true)
restore() {
    cd "$REPO"
    if [ -n "$ATTRS" ]; then git checkout -q -- .gitattributes 2>/dev/null || true; fi
    if [ -n "$BRANCH" ]; then git checkout -q "$BRANCH" 2>/dev/null || true; fi
}
trap restore EXIT
log "fetching origin"
git fetch -q origin || { printf 'bitwhiz: git fetch failed\n' >&2; exit 4; }
git -c advice.detachedHead=false checkout -q --detach "$COMMIT"
actual=$(git rev-parse HEAD)
if [ "$actual" != "$COMMIT" ]; then
    printf 'bitwhiz: checkout is %s, expected %s (is the revision pushed?)\n' "$actual" "$COMMIT" >&2
    exit 4
fi
log "revision $actual"
if [ -n "$ATTRS" ]; then renormalize "$REPO" "$ATTRS"; fi
assert_staged_lf "$REPO"

if [ -d build/linux-gcc-debug ]; then
    PRESET=linux-gcc-debug
elif [ -d build/linux-clang-debug ]; then
    PRESET=linux-clang-debug
else
    PRESET=linux-gcc-debug
fi
log "preset $PRESET"
if ! cmake --preset "$PRESET" > /tmp/krc-lf-identity-bitwhiz-configure.log 2>&1; then
    cat /tmp/krc-lf-identity-bitwhiz-configure.log >&2
    rm -f /tmp/krc-lf-identity-bitwhiz-configure.log
    exit 1
fi
rm -f /tmp/krc-lf-identity-bitwhiz-configure.log
cmake --build --preset "$PRESET" --target $TARGETS --parallel 4
compiler="build/$PRESET/host/bin/Debug/krc"
if [ -x "$compiler" ]; then log "compiler: $("$compiler" --version | head -1)"; fi
manifest "build/$PRESET/stage" "$MANIFEST"
'@

# ================================================================= main =====

try {
    Require-Tool 'git'
    Require-Tool 'wsl.exe'

    $sourceValue = if ($Source) { $Source } else { Split-Path -Parent $PSScriptRoot }
    $sourceRoot = (& git -C (Resolve-PathValue $sourceValue (Get-Location).Path) rev-parse --show-toplevel) -join ''
    if ($LASTEXITCODE -ne 0) { Stop-Refusal "the source '$sourceValue' is not inside a git repository" }
    $sourceRoot = [System.IO.Path]::GetFullPath($sourceRoot.Trim())
    if (-not (Test-Path -LiteralPath (Join-Path $sourceRoot '.git'))) {
        Stop-Refusal "the source '$sourceRoot' is not a git working tree"
    }

    $workRoot = Resolve-PathValue $WorkDir (Get-Location).Path
    if ($workRoot -eq [System.IO.Path]::GetPathRoot($workRoot)) {
        Stop-Refusal "the work directory '$workRoot' is a filesystem root"
    }
    if (Test-PathInside $workRoot $sourceRoot) {
        Stop-Refusal "the work directory '$workRoot' is inside the source tree '$sourceRoot'; the clones must never be the working tree"
    }

    # A check from a dirty tree would compare bytes produced from uncommitted
    # state, which is not what the revision's evidence means.
    $status = @(& git -C $sourceRoot status --porcelain)
    if ($LASTEXITCODE -ne 0) { throw "git status failed for '$sourceRoot'" }
    $dirtyReason = ''
    if ($status.Count -gt 0) {
        $sample = ($status | Select-Object -First 5) -join '; '
        $dirtyReason = "the source working tree '$sourceRoot' is not clean ($($status.Count) path(s): $sample)"
    }

    $revision = ((& git -C $sourceRoot rev-parse HEAD) -join '').Trim()
    if ($LASTEXITCODE -ne 0) { throw "git rev-parse failed for '$sourceRoot'" }

    $attributesPath = ''
    if ($AttributesFile) {
        $attributesPath = Resolve-PathValue $AttributesFile (Get-Location).Path
        if (-not (Test-Path -LiteralPath $attributesPath)) { Stop-Refusal "the attributes file '$attributesPath' does not exist" }
    }

    $wslHome = Invoke-WslText 'printf %s "$HOME"'
    if (-not $wslHome) { throw "WSL did not report HOME" }
    $leaf = Split-Path -Leaf ($workRoot.TrimEnd('\', '/'))
    $leaf = ($leaf -replace '[^A-Za-z0-9._-]', '_')
    if (-not $leaf) { $leaf = 'run' }
    $wslClone = "$wslHome/krc-lf-identity/$leaf"
    $winClone = Join-Path $workRoot 'clone-win'
    $manifestsDir = Join-Path $workRoot 'manifests'
    $jobs = [Environment]::ProcessorCount
    # The WSL image's GCC is less stable under wide parallelism than MSVC; the
    # build guide caps the Linux rows at eight jobs for that reason.
    $wslJobs = [Math]::Max(1, [Math]::Min(8, $jobs))

    Write-Host "check-lf-identity: source     $sourceRoot"
    Write-Host "check-lf-identity: revision   $revision"
    Write-Host "check-lf-identity: workdir    $workRoot"
    Write-Host "check-lf-identity: win clone  $winClone"
    Write-Host "check-lf-identity: wsl clone  $wslClone"
    Write-Host "check-lf-identity: manifests  $manifestsDir"
    if ($AttributesFile) {
        Write-Host "check-lf-identity: attributes $attributesPath (overlay applied to the clones; the source tree is not modified)"
    }
    if ($SkipArm64) {
        Write-Host "check-lf-identity: bitwhiz    skipped (-SkipArm64)"
    } else {
        Write-Host "check-lf-identity: bitwhiz    ${BitWhizHost}:~/$script:BitWhizRepo"
    }

    if ($dirtyReason) {
        if ($WhatIf) {
            Write-Host "check-lf-identity: -WhatIf: a real run would refuse: $dirtyReason" -ForegroundColor Yellow
            Write-Host 'check-lf-identity: -WhatIf: nothing was cloned, built, removed or contacted'
            exit 0
        }
        Stop-Refusal $dirtyReason
    }

    if ($WhatIf) {
        Write-Host 'check-lf-identity: -WhatIf: nothing will be cloned, built, removed or contacted'
        Write-Host "  remove (if present): $winClone"
        Write-Host "  clone: $sourceRoot -> $winClone (core.autocrlf=false)"
        Write-Host "  verify: git ls-files --eol for sysroot/ and targets/ eol=lf paths"
        $buildTargets = $script:StagedTargets -join ' '
        Write-Host "  build:  cmake --preset $script:WindowsPreset --target $buildTargets"
        Write-Host "  write:  $manifestsDir\windows.manifest"
        Write-Host "  remove (if present): $wslClone"
        Write-Host "  clone:  $sourceRoot -> $wslClone in WSL $wslHome"
        Write-Host "  build:  cmake --preset $script:WslPreset --target $buildTargets in WSL"
        Write-Host "  write:  $manifestsDir\wsl.manifest"
        if ($SkipArm64) {
            Write-Host '  bitwhiz: skipped (-SkipArm64)'
        } else {
            Write-Host "  fetch/checkout ${BitWhizHost}:~/$script:BitWhizRepo to $revision, build the staged targets, restore its branch"
            Write-Host "  write:  $manifestsDir\bitwhiz.manifest"
        }
        Write-Host '  compare the manifests and exit non-zero on any difference'
        exit 0
    }

    $cmake = Find-Cmake
    if (-not $SkipArm64) {
        Require-Tool 'ssh'
        Require-Tool 'scp'
    }

    New-Item -ItemType Directory -Force -Path $workRoot | Out-Null
    New-Item -ItemType Directory -Force -Path $manifestsDir | Out-Null

    # ---------------------------------------------------------- Windows leg ---
    if (Test-Path -LiteralPath $winClone) {
        Write-Host "check-lf-identity: removing the previous Windows clone '$winClone'"
        Remove-Item -LiteralPath $winClone -Recurse -Force
    }
    Write-Host "check-lf-identity: cloning $sourceRoot -> $winClone"
    & git clone --no-hardlinks -c core.autocrlf=false $sourceRoot $winClone
    Assert-Exit 'git clone (Windows)'
    & git -C $winClone config core.autocrlf false
    Assert-Exit 'git config core.autocrlf (Windows)'
    $cloneRevision = ((& git -C $winClone rev-parse HEAD) -join '').Trim()
    if ($cloneRevision -ne $revision) { throw "the Windows clone is at '$cloneRevision', expected '$revision'" }
    Write-Host "check-lf-identity: Windows clone revision $cloneRevision"
    if ($attributesPath) { Repair-EolCheckout $winClone $attributesPath }
    Assert-StagedInputsLf $winClone 'Windows'

    $targets = $script:StagedTargets
    Push-Location $winClone
    try {
        & $cmake --preset $script:WindowsPreset
        Assert-Exit "cmake --preset $script:WindowsPreset (Windows)"
        & $cmake --build --preset $script:WindowsPreset --target @targets --parallel $jobs
        Assert-Exit "cmake --build (Windows)"
        $krcExe = Join-Path $winClone "build\$script:WindowsPreset\host\bin\Debug\krc.exe"
        if (Test-Path -LiteralPath $krcExe) {
            Write-Host "check-lf-identity: Windows compiler: $(((& $krcExe --version) | Select-Object -First 1))"
        }
        $windowsStage = Join-Path $winClone "build\$script:WindowsPreset\stage"
        $windowsManifest = Join-Path $manifestsDir 'windows.manifest'
        Write-StageManifest $windowsStage $windowsManifest | Out-Null
    } finally {
        Pop-Location
    }

    # -------------------------------------------------------------- WSL leg ---
    $wslTargets = $script:StagedTargets -join ' '
    $wslAttributes = if ($attributesPath) { Format-BashSingle (Get-WslPath $attributesPath) } else { "''" }
    $wslManifestPath = Format-BashSingle (Get-WslPath (Join-Path $manifestsDir 'wsl.manifest'))
    $wslScript = $script:WslScriptTemplate.Replace('@SOURCE@', (Format-BashSingle (Get-WslPath $sourceRoot))).
        Replace('@CLONE@', (Format-BashSingle $wslClone)).
        Replace('@COMMIT@', (Format-BashSingle $revision)).
        Replace('@ATTRS@', $wslAttributes).
        Replace('@MANIFEST@', $wslManifestPath).
        Replace('@PRESET@', (Format-BashSingle $script:WslPreset)).
        Replace('@JOBS@', "$wslJobs").
        Replace('@TARGETS@', $wslTargets)
    Invoke-WslScript $wslScript "fresh clone and staged-runtime build"
    $wslManifest = Join-Path $manifestsDir 'wsl.manifest'
    $wslMap = Read-Manifest $wslManifest

    # ---------------------------------------------------------- BitWhiz leg ---
    $bitWhizMap = $null
    if (-not $SkipArm64) {
        $remoteManifest = '/tmp/krc-lf-identity-bitwhiz.manifest'
        $remoteAttrs = ''
        if ($attributesPath) {
            $remoteAttrs = '/tmp/krc-lf-identity-attrs-{0}' -f [guid]::NewGuid().ToString('N')
            $copyExit = Invoke-RemoteProgram 'scp' @('-q', $attributesPath, "${BitWhizHost}:$remoteAttrs")
            if ($copyExit -ne 0) { throw "scp of the attributes overlay to '$BitWhizHost' failed (exit $copyExit); is the host reachable?" }
        }
        try {
            $bitWhizScript = $script:BitWhizScriptTemplate.Replace('@COMMIT@', (Format-BashSingle $revision)).
                Replace('@REPO@', (Format-BashSingle $script:BitWhizRepo)).
                Replace('@ATTRS@', (Format-BashSingle $remoteAttrs)).
                Replace('@MANIFEST@', (Format-BashSingle $remoteManifest)).
                Replace('@TARGETS@', $wslTargets)
            Invoke-RemoteScript $bitWhizScript "fetch, staged-runtime build and manifest"
        } finally {
            if ($remoteAttrs) {
                [void](Invoke-RemoteProgram 'ssh' @($BitWhizHost, "rm -f '$remoteAttrs'"))
            }
        }
        $bitWhizLocal = Join-Path $manifestsDir 'bitwhiz.manifest'
        $copyExit = Invoke-RemoteProgram 'scp' @('-q', "${BitWhizHost}:$remoteManifest", $bitWhizLocal)
        if ($copyExit -ne 0) { throw "scp of the BitWhiz manifest failed (exit $copyExit)" }
        [void](Invoke-RemoteProgram 'ssh' @($BitWhizHost, "rm -f '$remoteManifest'"))
        $bitWhizMap = Read-Manifest $bitWhizLocal
    }

    # -------------------------------------------------------------- compare ---
    $windowsMap = Read-Manifest $windowsManifest
    Write-Host ''
    Write-Host '== manifest comparison'
    Write-Host ("  {0,-8} {1,5} artifacts  {2}" -f 'windows', $windowsMap.Count, $windowsManifest)
    Write-Host ("  {0,-8} {1,5} artifacts  {2}" -f 'wsl', $wslMap.Count, $wslManifest)
    if ($bitWhizMap) { Write-Host ("  {0,-8} {1,5} artifacts  {2}" -f 'bitwhiz', $bitWhizMap.Count, (Join-Path $manifestsDir 'bitwhiz.manifest')) }
    Write-Host ''

    $differences = 0
    $windowsVsWsl = Compare-Manifest $windowsMap $wslMap 'windows' 'wsl'
    if ($windowsVsWsl.Differing -gt 0 -or $windowsVsWsl.OnlyLeft -gt 0 -or $windowsVsWsl.OnlyRight -gt 0) { $differences++ }
    if ($bitWhizMap) {
        $windowsVsBitWhiz = Compare-Manifest $windowsMap $bitWhizMap 'windows' 'bitwhiz'
        if ($windowsVsBitWhiz.Differing -gt 0 -or $windowsVsBitWhiz.OnlyLeft -gt 0 -or $windowsVsBitWhiz.OnlyRight -gt 0) { $differences++ }
        $wslVsBitWhiz = Compare-Manifest $wslMap $bitWhizMap 'wsl' 'bitwhiz'
        if ($wslVsBitWhiz.Differing -gt 0 -or $wslVsBitWhiz.OnlyLeft -gt 0 -or $wslVsBitWhiz.OnlyRight -gt 0) { $differences++ }
    } else {
        Write-Host 'check-lf-identity: wsl vs bitwhiz: not compared (-SkipArm64)'
    }

    # Manifests are the evidence and stay; the clones are scratch. A failed run
    # keeps them so the difference can be inspected.
    if ($differences -eq 0) {
        Write-Host ''
        Write-Host "check-lf-identity: removing the Windows clone '$winClone'"
        Remove-Item -LiteralPath $winClone -Recurse -Force -ErrorAction SilentlyContinue
        Write-Host "check-lf-identity: removing the WSL clone '$wslClone'"
        $removeScript = "rm -rf $(Format-BashSingle $wslClone)"
        $wslArgs = $script:WslArgs
        & wsl.exe @wslArgs --exec sh -c $removeScript
        if ($LASTEXITCODE -ne 0) { Write-Warning "could not remove the WSL clone '$wslClone'" }
        Write-Host 'check-lf-identity: PASS: the staged sysroot is byte-identical across every compared host'
        exit 0
    }

    Write-Host ''
    Write-Host "check-lf-identity: FAIL: $differences comparison(s) differ; the clones were kept for inspection" -ForegroundColor Red
    exit $script:ExitDifference
} catch {
    Write-Host "check-lf-identity: FAILED: $($_.Exception.Message)" -ForegroundColor Red
    exit $script:ExitFailure
}
